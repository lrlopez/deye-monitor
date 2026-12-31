#include "rgb_refresh.h"

#if defined(BOARD_ESP32_SUNTON_4827S043)

#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <esp_idf_version.h>
#include "safe_serial.h"

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 0, 0)

#include <esp_intr_alloc.h>
#include <esp_rom_sys.h>
#include <soc/gdma_channel.h>
#include <soc/gdma_struct.h>
#include <soc/lcd_cam_struct.h>
#include <soc/periph_defs.h>
#include <soc/soc_caps.h>

// Arduino_ESP32RGBPanel no da acceso a su panel de esp_lcd. La instanciación explícita de una
// plantilla puede nombrar un miembro privado, sin modificar la librería.
namespace {
template <esp_lcd_panel_handle_t Arduino_ESP32RGBPanel::*M>
struct PanelAccess {
    friend esp_lcd_panel_handle_t panel_handle_of(Arduino_ESP32RGBPanel &p) { return p.*M; }
};
esp_lcd_panel_handle_t panel_handle_of(Arduino_ESP32RGBPanel &p);
template struct PanelAccess<&Arduino_ESP32RGBPanel::_panel_handle>;
}

// Todo lo que toca la interrupción debe estar en RAM interna: con la caché desactivada, leer una
// constante o llamar a una función que viva en flash reinicia la placa.
static DRAM_ATTR int      s_dma_ch    = -1;   // canal GDMA asignado al LCD
static DRAM_ATTR uint32_t s_desc_addr = 0;    // 20 bits bajos del primer descriptor
static intr_handle_t      s_intr      = nullptr;

// Memoria FIFO del canal DMA del panel. Con los 128 B de fábrica, el LCD se queda sin datos (imagen desplazada
// durante un fotograma) cuando la flash, que comparte bus con la PSRAM, escribe seguido: 1 de cada 4 fotogramas
// al restaurar una copia. Con 256 B o más no se perdió ninguno (medido en placa, 2026-12-30).
// Registro sin documentar en el manual del chip: tamaño = 16 + 8·n bytes.
static constexpr int kFifoFabrica = 14;       // 128 B
static constexpr int kFifoPanel   = 62;       // 512 B
static DRAM_ATTR volatile int s_fifo_pend = -1;   // tamaño que hay que aplicar en el próximo VSYNC (-1: ninguno)

#if defined(RGB_REFRESH_BENCH) || defined(RGB_REFRESH_DIAG)
#define RGB_MEDIR 1
static DRAM_ATTR volatile uint32_t s_incompletos = 0;
static DRAM_ATTR volatile uint32_t s_last_cc = 0, s_max_gap_cc = 0, s_frames = 0, s_underflows = 0;
#endif

// Misma secuencia que lcd_rgb_panel_start_transmission() de esp_lcd (IDF 4.4.7)
static void IRAM_ATTR rgb_vsync_isr(void *)
{
    const uint32_t st = LCD_CAM.lc_dma_int_st.val & 0x03;
    LCD_CAM.lc_dma_int_clr.val = st;
    if (!(st & 0x01)) return;                 // bit 0: fin de VSYNC

    auto &out = GDMA.channel[s_dma_ch].out;
#ifdef RGB_MEDIR
    // Si el DMA no ha entregado el fotograma entero cuando acaba, el LCD se quedó sin datos (imagen desplazada)
    if (s_last_cc && !out.int_raw.out_eof) s_incompletos = s_incompletos + 1;
    out.int_clr.out_eof = 1;
    const uint32_t cc = xthal_get_ccount();
    if (s_last_cc && cc - s_last_cc > s_max_gap_cc) s_max_gap_cc = cc - s_last_cc;
    s_last_cc = cc;
    s_frames = s_frames + 1;
    if (out.int_raw.outfifo_udf_l1 || out.int_raw.outfifo_udf_l3) {
        s_underflows = s_underflows + 1;
        out.int_clr.outfifo_udf_l1 = 1;
        out.int_clr.outfifo_udf_l3 = 1;
    }
#endif
    const int fifo = s_fifo_pend;
    if (fifo >= 0) {                          // con el canal parado entre dos fotogramas
        // La memoria que gana el panel sale de los pares 3 y 4, que rgb_refresh_begin() ha visto libres
        const int otros = fifo > kFifoFabrica ? 0 : kFifoFabrica;
        for (int i = 3; i <= 4; i++) {
            GDMA.sram_size[i].in.in_size   = otros;
            GDMA.sram_size[i].out.out_size = otros;
        }
        GDMA.sram_size[s_dma_ch].out.out_size = fifo;
        out.pri.tx_pri = 9;                   // por delante de los demás canales
        s_fifo_pend = -1;
    }
    out.conf0.out_rst = 1;
    out.conf0.out_rst = 0;
    LCD_CAM.lcd_user.lcd_start   = 0;
    LCD_CAM.lcd_user.lcd_update  = 1;
    LCD_CAM.lcd_misc.lcd_afifo_reset = 1;
    out.link.addr  = s_desc_addr;
    out.link.start = 1;
    esp_rom_delay_us(1);                      // en ROM: que el DMA llene la FIFO antes de arrancar
    LCD_CAM.lcd_user.lcd_update  = 1;
    LCD_CAM.lcd_user.lcd_start   = 1;
}

static bool install_isr(int flags)
{
    if (s_intr) { esp_intr_free(s_intr); s_intr = nullptr; }
    return esp_intr_alloc(ETS_LCD_CAM_INTR_SOURCE, flags, rgb_vsync_isr, nullptr, &s_intr) == ESP_OK;
}

// Sin periférico conectado, el selector vale 0x3F. El SDK reparte los pares en orden ascendente, así que los
// últimos solo se ocuparían con cuatro usos simultáneos del DMA (hoy: el panel y el cifrado).
static bool par_libre(int i)
{
    return GDMA.channel[i].out.peri_sel.sel == 0x3F && GDMA.channel[i].in.peri_sel.sel == 0x3F;
}

bool rgb_refresh_begin(Arduino_ESP32RGBPanel *panel)
{
    esp_lcd_panel_handle_t handle = panel ? panel_handle_of(*panel) : nullptr;
    if (!handle) return false;
    // Los campos hasta `intr` coinciden en esta declaración (la de GFX) y en la de IDF 4.4.7
    esp_rgb_panel_t *rgb = __containerof(handle, esp_rgb_panel_t, base);

    for (int i = 0; i < SOC_GDMA_PAIRS_PER_GROUP; i++) {
        if (GDMA.channel[i].out.peri_sel.sel == SOC_GDMA_TRIG_PERIPH_LCD0) { s_dma_ch = i; break; }
    }
    if (s_dma_ch < 0) {
        APP_LOGE("RGB", "canal DMA del panel no encontrado: se mantiene el refresco original");
        return false;
    }
    s_desc_addr = GDMA.channel[s_dma_ch].out.link.addr;

    esp_intr_free(rgb->intr);
    rgb->intr = nullptr;
    // Nivel 2 para que no la retrasen las interrupciones normales (nivel 1)
    bool iram = install_isr(ESP_INTR_FLAG_LEVEL2 | ESP_INTR_FLAG_IRAM) ||
                install_isr(ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_IRAM);
    if (!iram) install_isr(ESP_INTR_FLAG_LOWMED);   // la original ya no existe: al menos, igual que ella
    const bool fifo = iram && s_dma_ch < 3 && par_libre(3) && par_libre(4);
    if (fifo) s_fifo_pend = kFifoPanel;
#ifdef RGB_MEDIR
    GDMA.channel[s_dma_ch].out.conf0.out_eof_mode = 1;   // fin = datos entregados al LCD, no solo leídos
    GDMA.channel[s_dma_ch].out.int_ena.out_eof = 0;      // que nadie más borre el aviso
#endif
    APP_LOGI("RGB", "refresco del panel %s (DMA %d), FIFO %s", iram ? "en IRAM" : "SIN IRAM", s_dma_ch,
             fifo ? "ampliada" : "SIN AMPLIAR");
    return iram;
}

#ifdef RGB_REFRESH_BENCH
#include <LittleFS.h>

static constexpr const char *kBenchFile = "/rgbbench.tmp";

static void bench_phase(const char *nombre, uint8_t *buf, uint32_t dur_ms)
{
    vTaskDelay(pdMS_TO_TICKS(100));
    s_max_gap_cc = 0; s_frames = 0; s_underflows = 0; s_incompletos = 0;
    const uint32_t t0 = millis();
    uint32_t total = 0;
    while (millis() - t0 < dur_ms) {
        File f = LittleFS.open(kBenchFile, "w");
        if (!f) break;
        for (uint32_t n = 0; n < 1500000 && millis() - t0 < dur_ms; n += 1436) {
            if (f.write(buf, 1436) != 1436) break;
            total += 1436;
            if ((total / 1436) % 8 == 0) vTaskDelay(1);
        }
        f.close();
    }
    const uint32_t ms = millis() - t0;
    APP_LOGI("RGBBENCH", "%s: %u KiB, fotogramas=%u (%.1f/s) incompletos=%u underflow=%u pausa max=%.2f ms",
             nombre, (unsigned)(total / 1024), (unsigned)s_frames, s_frames * 1000.0f / ms,
             (unsigned)s_incompletos, (unsigned)s_underflows, s_max_gap_cc / (getCpuFrequencyMhz() * 1000.0f));
}

static void bench_task(void *)
{
    uint8_t *buf = (uint8_t *)heap_caps_malloc(1436, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf) memset(buf, 0xA5, 1436);
    vTaskDelay(pdMS_TO_TICKS(20000));
    for (int ronda = 0; buf && ronda < 2; ronda++) {
        install_isr(ESP_INTR_FLAG_LOWMED);
        s_last_cc = 0; s_fifo_pend = kFifoFabrica;
        bench_phase("original           ", buf, 6000);
        install_isr(ESP_INTR_FLAG_LEVEL2 | ESP_INTR_FLAG_IRAM);
        s_last_cc = 0;
        bench_phase("IRAM               ", buf, 6000);
        s_fifo_pend = kFifoPanel;
        bench_phase("IRAM y FIFO de 512 B", buf, 6000);
    }
    LittleFS.remove(kBenchFile);
    APP_LOGI("RGBBENCH", "fin: fichero temporal borrado");
    heap_caps_free(buf);
    vTaskDelete(nullptr);
}

void rgb_refresh_bench_start()
{
    // En el núcleo 1, donde estaba la interrupción original (se asigna en el núcleo que la pide)
    xTaskCreatePinnedToCore(bench_task, "rgbbench", 6144, nullptr, 1, nullptr, 1);
}
#endif

#ifdef RGB_REFRESH_DIAG
static void diag_task(void *)
{
    uint32_t tot_f = 0, tot_i = 0, tot_u = 0, n = 0;
    float peor = 0;
    for (;;) {
        s_max_gap_cc = 0; s_frames = 0; s_underflows = 0; s_incompletos = 0;
        vTaskDelay(pdMS_TO_TICKS(1000));
        const uint32_t f = s_frames, inc = s_incompletos, u = s_underflows;
        const float gap = s_max_gap_cc / (getCpuFrequencyMhz() * 1000.0f);
        tot_f += f; tot_i += inc; tot_u += u; if (gap > peor) peor = gap;
        if (inc || u || gap > 18.5f)
            APP_LOGW("RGBDIAG", "fotogramas=%u incompletos=%u underflow=%u pausa max=%.2f ms",
                     (unsigned)f, (unsigned)inc, (unsigned)u, gap);
        if (++n % 30 == 0)
            APP_LOGI("RGBDIAG", "total: fotogramas=%u incompletos=%u underflow=%u peor pausa=%.2f ms",
                     (unsigned)tot_f, (unsigned)tot_i, (unsigned)tot_u, peor);
    }
}
void rgb_refresh_diag_start() { xTaskCreatePinnedToCore(diag_task, "rgbdiag", 4096, nullptr, 3, nullptr, 1); }
#endif

#else   // IDF 5.x: el controlador de esp_lcd es otro y esta sustitución no vale

bool rgb_refresh_begin(Arduino_ESP32RGBPanel *) { return false; }
#ifdef RGB_REFRESH_BENCH
void rgb_refresh_bench_start() {}
#endif
#ifdef RGB_REFRESH_DIAG
void rgb_refresh_diag_start() {}
#endif

#endif
#endif
