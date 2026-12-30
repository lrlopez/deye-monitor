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

#ifdef RGB_REFRESH_BENCH
static DRAM_ATTR volatile uint32_t s_last_cc = 0, s_max_gap_cc = 0, s_frames = 0, s_underflows = 0;
#endif

// Misma secuencia que lcd_rgb_panel_start_transmission() de esp_lcd (IDF 4.4.7)
static void IRAM_ATTR rgb_vsync_isr(void *)
{
    const uint32_t st = LCD_CAM.lc_dma_int_st.val & 0x03;
    LCD_CAM.lc_dma_int_clr.val = st;
    if (!(st & 0x01)) return;                 // bit 0: fin de VSYNC

    auto &out = GDMA.channel[s_dma_ch].out;
#ifdef RGB_REFRESH_BENCH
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
    APP_LOGI("RGB", "refresco del panel %s (DMA %d)", iram ? "en IRAM" : "SIN IRAM", s_dma_ch);
    return iram;
}

#ifdef RGB_REFRESH_BENCH
#include <LittleFS.h>

static constexpr const char *kBenchFile = "/rgbbench.tmp";

static void bench_phase(bool write, uint8_t *buf, size_t len)
{
    s_max_gap_cc = 0; s_frames = 0; s_underflows = 0;
    const uint32_t t0 = millis();
    uint32_t ops = 0;
    while (millis() - t0 < 10000) {
        if (write) {
            File f = LittleFS.open(kBenchFile, "w");
            if (f) { for (int i = 0; i < 4; i++) f.write(buf, len); f.close(); ops++; }
            vTaskDelay(pdMS_TO_TICKS(500));
        } else {
            File f = LittleFS.open(kBenchFile, "r");
            if (f) { while (f.read(buf, len) == len) {} f.close(); ops++; }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    const uint32_t ms = millis() - t0;
    APP_LOGI("RGBBENCH", "  %s: ops=%u fotogramas=%u (%.1f/s) pausa max=%.2f ms underflow=%u",
             write ? "escritura" : "lectura  ", (unsigned)ops, (unsigned)s_frames, s_frames * 1000.0f / ms,
             s_max_gap_cc / (getCpuFrequencyMhz() * 1000.0f), (unsigned)s_underflows);
}

static void bench_task(void *)
{
    static uint8_t *buf = (uint8_t *)heap_caps_malloc(4096, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf) memset(buf, 0xA5, 4096);
    vTaskDelay(pdMS_TO_TICKS(15000));
    for (int cycle = 0; buf && cycle < 6; cycle++) {
        const bool iram = cycle & 1;
        install_isr(iram ? (ESP_INTR_FLAG_LEVEL2 | ESP_INTR_FLAG_IRAM) : ESP_INTR_FLAG_LOWMED);
        APP_LOGI("RGBBENCH", "interrupcion %s", iram ? "EN IRAM (arreglo)" : "COMO LA ORIGINAL");
        s_last_cc = 0;
        bench_phase(true, buf, 4096);
        bench_phase(false, buf, 4096);
    }
    LittleFS.remove(kBenchFile);
    install_isr(ESP_INTR_FLAG_LEVEL2 | ESP_INTR_FLAG_IRAM);
    APP_LOGI("RGBBENCH", "fin: fichero temporal borrado, interrupcion en IRAM");
    vTaskDelete(nullptr);
}

void rgb_refresh_bench_start()
{
    // En el núcleo 1, donde estaba la interrupción original (se asigna en el núcleo que la pide)
    xTaskCreatePinnedToCore(bench_task, "rgbbench", 6144, nullptr, 1, nullptr, 1);
}
#endif

#else   // IDF 5.x: el controlador de esp_lcd es otro y esta sustitución no vale

bool rgb_refresh_begin(Arduino_ESP32RGBPanel *) { return false; }
#ifdef RGB_REFRESH_BENCH
void rgb_refresh_bench_start() {}
#endif

#endif
#endif
