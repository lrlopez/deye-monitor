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

// ── Descarga ──────────────────────────────────────────────────────────────
enum class FwRangeFail : uint8_t {
    NONE,
    RED,          // sin respuesta o conexión cortada (code < 0, o a mitad del cuerpo)
    HTTP,         // el servidor contesta otra cosa que 206
    RESPUESTA,    // 206, pero no del trozo pedido
    DESTINO       // el sumidero ha rechazado los datos (el motivo lo sabe él)
};

struct FwRangeResult {
    FwRangeFail fail;     // NONE: está el fichero entero
    int         code;     // última respuesta (<0: error de HTTPClient)
};

// Pide el siguiente trozo en la cabecera Range de la próxima petición
template <class Http>
inline void fw_range_request(Http& http, uint32_t done, uint32_t size, uint32_t chunk) {
    FwRange r;
    if (!fw_next_range(done, size, chunk, r)) return;
    char v[40];
    fw_range_header(r, v, sizeof(v));
    http.addHeader("Range", v);
}

// Descarga lo que falte de `size` bytes en `sink`, trozo a trozo y sobre la misma conexión. `http` es un puntero
// (inteligente) a HTTPClient, con el primer trozo ya pedido y `code` su respuesta; debe recoger «Content-Range».
//   abrir(done)        conecta de nuevo, pide el trozo que empieza en `done` y devuelve la respuesta
//   avisar(fallos, r)  antes de cada reanudación: registro y espera
// Se rinde tras `max_fallos` reanudaciones seguidas sin recibir nada nuevo. Si el servidor no sirve trozos desde el
// principio (HTTP o RESPUESTA sin nada escrito) vuelve enseguida: se puede pedir el fichero entero.
template <class HttpPtr, class Sink, class Abrir, class Avisar>
FwRangeResult fw_range_download(HttpPtr& http, int code, uint32_t size, uint32_t chunk, int max_fallos,
                                Sink& sink, Abrir abrir, Avisar avisar) {
    FwRangeResult res = {FwRangeFail::NONE, code};
    FwRange req;
    int fallos = 0;
    while (fw_next_range(sink.written(), size, chunk, req)) {
        const uint32_t antes = sink.written();
        FwContentRange cr;
        res.code = code;
        if (code < 0)         res.fail = FwRangeFail::RED;
        else if (code != 206) res.fail = FwRangeFail::HTTP;
        else if (!fw_parse_content_range(http->header("Content-Range").c_str(), cr) ||
                 !fw_range_accept(req, cr, size, http->getSize())) res.fail = FwRangeFail::RESPUESTA;
        else {
            const int w = http->writeToStream(&sink);
            if (sink.failed()) { res.fail = FwRangeFail::DESTINO; return res; }
            const bool avanza = sink.written() > antes;
            if (avanza) fallos = 0;
            if (w >= 0 && avanza) {
                res.fail = FwRangeFail::NONE;
                if (sink.written() >= size) break;
                // Misma conexión; si el servidor la ha cerrado, HTTPClient la abre de nuevo
                fw_range_request(*http, sink.written(), size, chunk);
                code = http->GET();
                continue;
            }
            res.fail = FwRangeFail::RED;
        }
        if (sink.written() == 0 && res.fail != FwRangeFail::RED) return res;
        if (++fallos > max_fallos) return res;
        avisar(fallos, res);
        code = abrir(sink.written());
    }
    return res;
}
