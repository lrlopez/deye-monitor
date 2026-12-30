#include "tls_psram.h"

#if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C)

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>
#include "safe_serial.h"

static void* tls_calloc(size_t n, size_t size)
{
    void* p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void tls_psram_begin()
{
    // heap_caps_free() vale para las dos memorias: no importa si ya había algo reservado
    if (mbedtls_platform_set_calloc_free(tls_calloc, heap_caps_free) == 0)
        APP_LOGI("TLS", "memoria de las conexiones seguras en PSRAM");
    else
        APP_LOGW("TLS", "memoria de las conexiones seguras en RAM interna");
}

#endif
