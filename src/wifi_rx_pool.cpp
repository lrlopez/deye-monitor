#include "wifi_rx_pool.h"

#if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C)

#include <Arduino.h>
#include <esp_heap_caps.h>
extern "C" {
#include <esp_hosted_os_abstraction.h>
}
#include "safe_serial.h"

// El C6 tiene 20 + 2 búferes de envío de 1536 B (CONFIG_ESP_SDIO_TX_Q_SIZE + 2): no puede acumular más
// en una ráfaga. Es múltiplo de 512, el bloque al que redondea el controlador.
static constexpr size_t RX_SLOT_BYTES = 22 * 1536;
// Las reservas pequeñas (paquetes sueltos de 1536 B, registros) siguen en el montón
static constexpr size_t RX_MIN_BYTES  = 2048;
static constexpr int    RX_SLOTS      = 2;

static uint8_t* s_slot[RX_SLOTS] = {};
static bool     s_used[RX_SLOTS] = {};
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t s_max_req = 0, s_fuera = 0;

static void* (*s_malloc_orig)(size_t, size_t) = nullptr;
static void  (*s_free_orig)(void*) = nullptr;

static void* rx_malloc(size_t size, size_t align)
{
    if (size <= RX_MIN_BYTES) return s_malloc_orig(size, align);
    void* p = nullptr;
    portENTER_CRITICAL(&s_mux);
    if (size > s_max_req) s_max_req = size;
    if (size <= RX_SLOT_BYTES && align <= 64) {
        for (int i = 0; i < RX_SLOTS && !p; i++)
            if (!s_used[i]) { s_used[i] = true; p = s_slot[i]; }
    }
    if (!p) s_fuera = s_fuera + 1;
    portEXIT_CRITICAL(&s_mux);
    return p ? p : s_malloc_orig(size, align);
}

static void rx_free(void* ptr)
{
    for (int i = 0; ptr && i < RX_SLOTS; i++) {
        if (ptr != s_slot[i]) continue;
        portENTER_CRITICAL(&s_mux);
        s_used[i] = false;
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    s_free_orig(ptr);
}

void wifi_rx_pool_begin()
{
    if (s_malloc_orig) return;
    for (int i = 0; i < RX_SLOTS; i++) {
        s_slot[i] = (uint8_t*)heap_caps_aligned_alloc(64, RX_SLOT_BYTES,
                                                      MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
        if (s_slot[i]) continue;
        while (i-- > 0) { heap_caps_free(s_slot[i]); s_slot[i] = nullptr; }
        APP_LOGW("WiFiRx", "sin RAM interna para los búferes fijos: se usa el montón");
        return;
    }
    s_malloc_orig = g_hosted_osi_funcs._h_malloc_align;
    s_free_orig   = g_hosted_osi_funcs._h_free_align;
    // Primero la liberación: así ningún búfer fijo puede acabar en el free() original
    g_hosted_osi_funcs._h_free_align   = rx_free;
    g_hosted_osi_funcs._h_malloc_align = rx_malloc;
    APP_LOGI("WiFiRx", "2 búferes fijos de %u B para la recepción", (unsigned)RX_SLOT_BYTES);
}

void wifi_rx_pool_log()
{
    APP_LOGI("WiFiRx", "mayor ráfaga pedida: %u B; fuera de los búferes fijos: %u; mínimo de RAM interna %u B",
             (unsigned)s_max_req, (unsigned)s_fuera, (unsigned)ESP.getMinFreeHeap());
}

#endif
