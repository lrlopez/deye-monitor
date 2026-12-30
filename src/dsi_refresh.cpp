#include "dsi_refresh.h"

#if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C)

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_intr_alloc.h>
#include <esp_memory_utils.h>
#include <soc/interrupts.h>
#include "safe_serial.h"

extern "C" {
esp_err_t __real_esp_intr_alloc_intrstatus(int source, int flags, uint32_t reg, uint32_t mask,
                                           intr_handler_t handler, void *arg, intr_handle_t *ret);
void *__real_heap_caps_calloc(size_t n, size_t size, uint32_t caps);
// Rutina de esp_lcd que relanza cada fotograma (solo se usa su dirección)
void mipi_dsi_dma_trans_done_cb(void);
}

static bool        s_protected = false;
static const char *s_motivo    = "el SDK no ha registrado la interrupción";
static const void *s_canal = nullptr, *s_grupo = nullptr;

// Tarea que está iniciando el panel (solo se cambia el destino de SUS reservas) y reservas movidas.
static DRAM_ATTR volatile TaskHandle_t s_iniciando = nullptr;
static DRAM_ATTR volatile uint32_t     s_movidas = 0, s_fuera = 0;

// El SDK reserva el canal, el grupo y las listas del DMA con MALLOC_CAP_DEFAULT, que aquí acaba en PSRAM:
// ilegible con la caché desactivada. Mientras se inicia el panel, esas reservas pequeñas van a RAM interna.
extern "C" void *IRAM_ATTR __wrap_heap_caps_calloc(size_t n, size_t size, uint32_t caps)
{
    if (s_iniciando && caps == MALLOC_CAP_DEFAULT && n * size <= 256 && xTaskGetCurrentTaskHandle() == s_iniciando) {
        void *p = __real_heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (p) { s_movidas = s_movidas + 1; return p; }
        s_fuera = s_fuera + 1;
    }
    return __real_heap_caps_calloc(n, size, caps);
}

// ¿Está en RAM interna todo lo que usa la interrupción? Si no, deja el motivo en s_motivo.
static bool todo_en_ram_interna(intr_handler_t handler, const void *canal)
{
    s_canal = canal;
    if (!esp_ptr_in_iram((const void *)handler) || !esp_ptr_in_iram((const void *)mipi_dsi_dma_trans_done_cb)) {
        s_motivo = "la rutina está en flash"; return false;
    }
    if (!esp_ptr_internal(canal)) { s_motivo = "el canal del DMA está en PSRAM"; return false; }
    s_grupo = *(void *const *)((const char *)canal + 16);     // dw_gdma_channel_t::group (IDF 5.5)
    if (!esp_ptr_internal(s_grupo)) { s_motivo = "el grupo del DMA está en PSRAM"; return false; }
    // Las listas se reservan después de registrar la interrupción: que quede sitio de sobra para ellas
    if (!s_iniciando || s_fuera || heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 8192) {
        s_motivo = "no hay RAM interna para las listas del DMA"; return false;
    }
    return true;
}

#ifdef DSI_REFRESH_BENCH
#include <esp_cpu.h>
static struct { int flags; uint32_t reg, mask; intr_handler_t handler; void *arg; intr_handle_t intr; } s_orig;
static DRAM_ATTR volatile uint32_t s_last_cc = 0, s_max_gap_cc = 0, s_frames = 0;

static void IRAM_ATTR bench_isr(void *)
{
    const uint32_t cc = esp_cpu_get_cycle_count();
    if (s_last_cc && cc - s_last_cc > s_max_gap_cc) s_max_gap_cc = cc - s_last_cc;
    s_last_cc = cc;
    s_frames = s_frames + 1;
    s_orig.handler(s_orig.arg);
}
#endif

extern "C" esp_err_t __wrap_esp_intr_alloc_intrstatus(int source, int flags, uint32_t reg, uint32_t mask,
                                                      intr_handler_t handler, void *arg, intr_handle_t *ret)
{
    // Con la caché desactivada, código o datos fuera de la RAM interna reiniciarían la placa: solo se
    // protege si todo lo que usa la interrupción está en ella.
    if (source == ETS_DW_GDMA_INTR_SOURCE && !(flags & ESP_INTR_FLAG_IRAM) && todo_en_ram_interna(handler, arg)) {
        const esp_err_t err = __real_esp_intr_alloc_intrstatus(source, flags | ESP_INTR_FLAG_IRAM, reg, mask,
                                                               handler, arg, ret);
        if (err == ESP_OK) {
            s_protected = true;
#ifdef DSI_REFRESH_BENCH
            s_orig = { flags, reg, mask, handler, arg, ret ? *ret : nullptr };
#endif
            return err;
        }
        s_motivo = "el SDK ha rechazado la interrupción protegida";
    }
    return __real_esp_intr_alloc_intrstatus(source, flags, reg, mask, handler, arg, ret);
}

void dsi_refresh_prepare() { s_iniciando = xTaskGetCurrentTaskHandle(); }

void dsi_refresh_log()
{
    s_iniciando = nullptr;
    if (s_protected) APP_LOGI("DSI", "refresco del panel protegido durante los accesos a flash");
    else             APP_LOGW("DSI", "refresco del panel SIN proteger (%s): puede parpadear al escribir en flash", s_motivo);
    APP_LOGI("DSI", "canal=%p grupo=%p, reservas en RAM interna: %u, fuera: %u", s_canal, s_grupo,
             (unsigned)s_movidas, (unsigned)s_fuera);
}

#ifdef DSI_REFRESH_BENCH
#include <LittleFS.h>
#include "app_state.h"

static constexpr const char *kBenchFile = "/dsibench.tmp";

static void bench_phase(bool write, uint8_t *buf, size_t len)
{
    s_last_cc = 0; s_max_gap_cc = 0; s_frames = 0;
    const uint32_t t0 = millis();
    uint32_t ops = 0;
    while (millis() - t0 < 10000) {
        {
            FlashGuard g;     // como el histórico: no coincidir con el volcado de LVGL
            File f = LittleFS.open(kBenchFile, write ? "w" : "r");
            if (f && write) { for (int i = 0; i < 4; i++) f.write(buf, len); }
            else if (f)     { while (f.read(buf, len) == len) {} }
            if (f) { f.close(); ops++; }
        }
        vTaskDelay(pdMS_TO_TICKS(write ? 500 : 20));
    }
    const uint32_t ms = millis() - t0;
    APP_LOGI("DSIBENCH", "  %s: ops=%u fotogramas=%u (%.1f/s) pausa max=%.2f ms", write ? "escritura" : "lectura  ",
             (unsigned)ops, (unsigned)s_frames, s_frames * 1000.0f / ms,
             s_max_gap_cc / (getCpuFrequencyMhz() * 1000.0f));
}

static void bench_task(void *)
{
    uint8_t *buf = (uint8_t *)heap_caps_malloc(4096, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf) memset(buf, 0xA5, 4096);
    if (!s_protected || !buf) APP_LOGE("DSIBENCH", "PRUEBA NO EJECUTADA: %s", s_protected ? "sin memoria" : s_motivo);
    else vTaskDelay(pdMS_TO_TICKS(15000));
    for (int cycle = 0; s_protected && buf && cycle < 7; cycle++) {
        const bool iram = cycle & 1 || cycle == 6;       // el último tramo deja el refresco protegido
        esp_intr_free(s_orig.intr);
        const esp_err_t err = __real_esp_intr_alloc_intrstatus(
            ETS_DW_GDMA_INTR_SOURCE, s_orig.flags | (iram ? ESP_INTR_FLAG_IRAM : 0),
            s_orig.reg, s_orig.mask, bench_isr, nullptr, &s_orig.intr);
        if (err != ESP_OK) { APP_LOGE("DSIBENCH", "no se pudo registrar la interrupcion: %d", (int)err); break; }
        if (cycle == 6) break;
        APP_LOGI("DSIBENCH", "interrupcion %s", iram ? "PROTEGIDA (arreglo)" : "COMO LA ORIGINAL");
        bench_phase(true, buf, 4096);
        bench_phase(false, buf, 4096);
    }
    LittleFS.remove(kBenchFile);
    APP_LOGI("DSIBENCH", "fin: fichero temporal borrado");
    heap_caps_free(buf);
    vTaskDelete(nullptr);
}

void dsi_refresh_bench_start()
{
    // En el núcleo 1, donde el SDK registró la interrupción original
    xTaskCreatePinnedToCore(bench_task, "dsibench", 6144, nullptr, 1, nullptr, 1);
}
#endif

#endif
