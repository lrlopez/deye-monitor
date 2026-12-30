// Descarga por trozos (HTTP Range): qué pedir a continuación y si la respuesta es la pedida.
// Lógica pura, sin Arduino: con pruebas en test/test_native.
#pragma once
#include <stdint.h>
#include <stdio.h>

struct FwRange        { uint32_t first, last; };           // ambos incluidos, como en HTTP
struct FwContentRange { uint32_t first, last, total; };

// Siguiente trozo tras `done` bytes ya escritos de `size`. false: no queda nada por pedir.
inline bool fw_next_range(uint32_t done, uint32_t size, uint32_t chunk, FwRange& out) {
    if (chunk == 0 || done >= size) return false;
    const uint32_t left = size - done;
    out.first = done;
    out.last  = done + (left < chunk ? left : chunk) - 1;
    return true;
}

// Valor de la cabecera Range
inline void fw_range_header(const FwRange& r, char* buf, size_t n) {
    snprintf(buf, n, "bytes=%lu-%lu", (unsigned long)r.first, (unsigned long)r.last);
}

// Número decimal sin signo de 32 bits; avanza `p`. false si no hay cifras o no cabe.
inline bool fw_range_num(const char*& p, uint32_t& out) {
    if (*p < '0' || *p > '9') return false;
    uint64_t v = 0;
    for (; *p >= '0' && *p <= '9'; ++p) {
        v = v * 10 + (uint64_t)(*p - '0');
        if (v > 0xFFFFFFFFULL) return false;
    }
    out = (uint32_t)v;
    return true;
}

// «bytes 0-16383/2873936». Se rechaza todo lo que no diga las tres cifras («*» incluido).
inline bool fw_parse_content_range(const char* s, FwContentRange& out) {
    if (!s) return false;
    const char* unit = "bytes";
    while (*s == ' ') ++s;
    for (; *unit; ++unit, ++s)
        if ((*s | 0x20) != *unit) return false;
    if (*s != ' ') return false;
    while (*s == ' ') ++s;
    FwContentRange r;
    if (!fw_range_num(s, r.first) || *s++ != '-') return false;
    if (!fw_range_num(s, r.last)  || *s++ != '/') return false;
    if (!fw_range_num(s, r.total)) return false;
    while (*s == ' ') ++s;
    if (*s || r.last < r.first || r.last >= r.total) return false;
    out = r;
    return true;
}

// ¿Es la respuesta al trozo pedido? El servidor puede mandar menos (se sigue por donde quede), pero no
// empezar en otro sitio, pasarse ni ser de un fichero de otro tamaño. `len`: Content-Length (-1: no lo dice).
inline bool fw_range_accept(const FwRange& req, const FwContentRange& got, uint32_t size, int32_t len) {
    if (got.first != req.first || got.last > req.last || got.total != size) return false;
    return len < 0 || (uint32_t)len == got.last - got.first + 1;
}
