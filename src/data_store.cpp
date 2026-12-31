#include "data_store.h"
#include "time_utils.h"
#include "safe_serial.h"
#include <time.h>

// Log detallado de cada push()/readDay() — desactivado por defecto porque
// readDay() se dispara en cada navegación de Stats/Chart y cada printf toma
// el mutex de DBGSERIAL. Definir DATASTORE_VERBOSE_LOG=1 en build_flags para
// reactivarlo al depurar sin tener que reintroducir los printf.
#ifndef DATASTORE_VERBOSE_LOG
#define DATASTORE_VERBOSE_LOG 0
#endif
#if DATASTORE_VERBOSE_LOG
#define DBG_VERBOSE(...) DBGSERIAL.printf(__VA_ARGS__)
#else
#define DBG_VERBOSE(...) do {} while (0)
#endif

const char* DataStore::META_FILE = "/meta2.bin";
const char* DataStore::IDX_FILE  = "/day_idx.bin";

DataStore& DataStore::instance() {
    static DataStore d; return d;
}

// ── Lectura y escritura de bloques completos ─────────────────────────────
// La API de File pide uint8_t*. La conversión se hace solo aquí, desde void*, para que un error de tipos
// en cualquier otra parte lo detecten el compilador o cppcheck.
static bool read_exact(File& f, void* data, size_t n) {
    return f.read(static_cast<uint8_t*>(data), n) == n;
}
static bool write_exact(File& f, const void* data, size_t n) {
    return f.write(static_cast<const uint8_t*>(data), n) == n;
}

// ── Meta ──────────────────────────────────────────────────────────────────
struct Meta2 {
    uint32_t magic, version;
    uint32_t raw_head,  raw_count,  raw_cap;
    uint32_t hrly_head, hrly_count, hrly_cap;
    uint32_t day_head,  day_count,  day_cap;
};

DataStore::MetaLoad DataStore::loadMeta() {
    if (!LittleFS.exists(META_FILE)) return MetaLoad::MISSING;
    File f = LittleFS.open(META_FILE, "r");
    if (!f) return MetaLoad::IO_ERROR;
    Meta2 m{};
    const bool size_ok = f.size() == sizeof(m);
    const bool read_ok = size_ok && read_exact(f, &m, sizeof(m));
    f.close();
    if (!size_ok) return MetaLoad::INVALID;
    if (!read_ok) return MetaLoad::IO_ERROR;
    auto sane = [](uint32_t head, uint32_t count, uint32_t cap) { return cap > 0 && head < cap && count <= cap; };
    if (m.magic != MAGIC || m.version != VERSION ||
        !sane(m.raw_head,  m.raw_count,  m.raw_cap)  ||
        !sane(m.hrly_head, m.hrly_count, m.hrly_cap) ||
        !sane(m.day_head,  m.day_count,  m.day_cap)) return MetaLoad::INVALID;
    _raw.head  = m.raw_head;  _raw.count  = m.raw_count;  _raw.capacity  = m.raw_cap;
    _hrly.head = m.hrly_head; _hrly.count = m.hrly_count; _hrly.capacity = m.hrly_cap;
    _day.head  = m.day_head;  _day.count  = m.day_count;  _day.capacity  = m.day_cap;
    return MetaLoad::OK;
}

bool DataStore::saveMeta() {
    File f = LittleFS.open(META_FILE, "w");
    if (!f) return false;
    Meta2 m{MAGIC, VERSION,
            _raw.head,  _raw.count,  _raw.capacity,
            _hrly.head, _hrly.count, _hrly.capacity,
            _day.head,  _day.count,  _day.capacity};
    bool ok = write_exact(f, &m, sizeof(m));
    f.close();
    return ok;
}

void DataStore::flush() {
    if (!_ready) return;   // begin() falló: guardar ahora pisaría una meta buena con ceros
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) return;
    if (saveMeta()) _pushes_since_meta_save = 0;
    xSemaphoreGive(_mutex);
}

// La meta solo se guarda cada META_SAVE_INTERVAL registros de 5 min: lo escrito después de la última
// (hasta ~1 h) sigue en los ficheros. Requiere los ficheros abiertos y las copias de epochs cargadas.
uint32_t DataStore::recoverTails() {
    static constexpr uint32_t MIN_EPOCH = 1577836800UL;   // 2020-01-01
    auto ok_epoch = [](uint32_t ep) { return ep > MIN_EPOCH && ep != 0xFFFFFFFFUL ? ep : 0; };
    const uint32_t raw = ring_recover_tail(_raw, _raw.capacity, [&](uint32_t phys) -> uint32_t {
        if ((uint32_t)_f_raw.size() < (phys + 1) * sizeof(Record5Min)) return 0;
        Record5Min r{};
        return (readRaw(phys, r) && (r.flags & 0x01)) ? ok_epoch(r.timestamp) : 0;
    });
    const uint32_t hrly = ring_recover_tail(_hrly, _hrly.capacity,
                                            [&](uint32_t phys) { return ok_epoch(_hrly_eps[phys]); });
    const uint32_t day  = ring_recover_tail(_day, _day.capacity,
                                            [&](uint32_t phys) { return ok_epoch(_day_eps[phys]); });
    if (raw || hrly || day) {
        DBGSERIAL.printf("[Store] Recuperados tras un reinicio inesperado: raw=%lu hrly=%lu day=%lu\n",
                         (unsigned long)raw, (unsigned long)hrly, (unsigned long)day);
        if (!saveMeta()) DBGSERIAL.println("[Store] saveMeta FALLO");
    }
    return raw;
}

// ── Lectura/escritura genérica ────────────────────────────────────────────
uint32_t DataStore::physIdx(const CircBuf& cb, uint32_t logical) const {
    return cb.phys(logical);
}

bool DataStore::writeFile(File& f, uint32_t phys, const void* data, size_t sz) {
    if (!f.seek(phys * sz)) return false;
    if (!write_exact(f, data, sz)) return false;
    f.flush();
    return true;
}

bool DataStore::readFile(File& f, uint32_t phys, void* data, size_t sz) {
    if (!f.seek(phys * sz)) return false;
    return read_exact(f, data, sz);
}

// ── Inicialización ────────────────────────────────────────────────────────
// ── begin(): abrir ficheros y construir índice ────────────────────────────
bool DataStore::begin() {
    _mutex = xSemaphoreCreateMutex();

    // LittleFS debe estar montado por el llamador antes de invocar begin().
    // main.cpp lo monta en setup() antes de llamar a Store.begin().

    // Alojar índice de días en PSRAM
    _day_idx = (DayIdx*)heap_caps_malloc(
               DAY_IDX_MAX * sizeof(DayIdx),
               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!_day_idx) {
        DBGSERIAL.println("[Store] Sin PSRAM para índice de días"); return false;
    }
    memset(_day_idx, 0, DAY_IDX_MAX * sizeof(DayIdx));

    // Cargar meta; si no existe (primer arranque) o es de otro formato, borrar los
    // ficheros binarios para empezar desde cero. Sin esto, los .bin quedan con datos
    // de un formato anterior y las escrituras nuevas desde posición 0 dejan basura al
    // final del anillo. Un fallo de lectura NO borra nada: se reintenta y, si persiste,
    // se arranca sin histórico y queda intacto para el próximo arranque.
    MetaLoad meta = loadMeta();
    for (int i = 0; i < 3 && meta != MetaLoad::OK; i++) {
        delay(50);
        meta = loadMeta();
    }
    if (meta == MetaLoad::IO_ERROR) {
        DBGSERIAL.println("[Store] No se puede leer la meta — histórico desactivado, no se borra nada");
        return false;
    }
    if (meta != MetaLoad::OK) {
        DBGSERIAL.println("[Store] Meta inválida o ausente — reinicializando flash");
        LittleFS.remove(_raw.path);
        LittleFS.remove(_hrly.path);
        LittleFS.remove(_day.path);
        LittleFS.remove(META_FILE);
        LittleFS.remove(IDX_FILE);
        // head y count ya son 0 por la inicialización de CircBuf
    }

    // ── Crear ficheros si no existen y abrir raw con handle permanente ───
    // NO pre-alocamos con seek+write(0): eso consume casi todos los bloques
    // LittleFS (7.5 MiB en 8 MiB de partición = 94%), dejando sin margen para
    // los COW de metadatos que necesita flush(). Los ficheros crecen on-demand.
    auto ensure_file = [](const char* path) {
        if (!LittleFS.exists(path)) {
            File tmp = LittleFS.open(path, "w");
            if (tmp) tmp.close();
        }
        File f = LittleFS.open(path, "r+");
        bool ok = (bool)f;
        if (f) f.close();
        return ok;
    };

    if (!ensure_file("/raw.bin")  ||
        !ensure_file("/hrly.bin") ||
        !ensure_file("/day.bin")) {
        DBGSERIAL.println("[Store] Error creando ficheros");
        return false;
    }
    _f_raw  = LittleFS.open("/raw.bin",  "r+");
    _f_hrly = LittleFS.open("/hrly.bin", "r+");
    _f_day  = LittleFS.open("/day.bin",  "r+");
    if (!_f_raw || !_f_hrly || !_f_day) {
        DBGSERIAL.println("[Store] Error abriendo ficheros de datos");
        return false;
    }

    // Copias en RAM de los epochs de hourly/daily (DEYE-04)
    _hrly_eps = (uint32_t*)heap_caps_malloc(_hrly.capacity * sizeof(uint32_t),
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    _day_eps  = (uint32_t*)heap_caps_malloc(_day.capacity * sizeof(uint32_t),
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!_hrly_eps || !_day_eps) {
        DBGSERIAL.println("[Store] Sin PSRAM para índices de epochs"); return false;
    }
    _load_epochs(_f_hrly, _hrly_eps, _hrly.capacity, sizeof(HourlyRecord));
    _load_epochs(_f_day,  _day_eps,  _day.capacity,  sizeof(DailyRecord));
    const uint32_t recovered = recoverTails();

    DBGSERIAL.printf("[Store] Ficheros abiertos. raw=%lu hrly=%lu day=%lu registros. "
                  "LittleFS libre=%u KiB\n",
                  (unsigned long)_raw.count,
                  (unsigned long)_hrly.count,
                  (unsigned long)_day.count,
                  (unsigned)(LittleFS.totalBytes() - LittleFS.usedBytes()) / 1024);

    // Cargar o reconstruir índice de días
    if (_raw.count > 0) {
        if (_day_idx_load_file()) {
            DBGSERIAL.printf("[Store] Índice cargado: %lu entradas\n",
                            (unsigned long)_day_idx_count);
            // Días que empiezan en los registros recuperados (normalmente ya están: el índice se
            // guarda al empezar cada día). _day_idx_insert() ignora los que ya existen.
            for (uint32_t li = _raw.count - recovered; li < _raw.count; li++) {
                Record5Min r{};
                if (readRaw(physIdx(_raw, li), r))
                    _day_idx_insert(local_midnight_of(r.timestamp), physIdx(_raw, li));
            }
        } else {
            DBGSERIAL.println("[Store] Índice no cacheado — reconstruyendo desde raw...");
            _day_idx_load();
            _day_idx_save();
        }
    }

    _ready = true;
    return true;
}

// Lee el primer campo uint32 (el epoch) de cada registro del fichero a `eps`,
// en bloques para no hacer un seek por registro. Las posiciones que no existen
// en el fichero (aún no escritas) quedan a 0.
bool DataStore::_load_epochs(File& f, uint32_t* eps, uint32_t capacity, size_t rec_size) {
    memset(eps, 0, capacity * sizeof(uint32_t));
    const uint32_t CHUNK = 64;                       // registros por lectura
    uint8_t buf[CHUNK * 32];                         // rec_size <= 32 (static_assert abajo)
    static_assert(sizeof(HourlyRecord) <= 32 && sizeof(DailyRecord) <= 32, "rec_size > 32");
    uint32_t in_file = (uint32_t)(f.size() / rec_size);
    if (in_file > capacity) in_file = capacity;
    if (!f.seek(0)) return false;
    for (uint32_t i = 0; i < in_file; i += CHUNK) {
        uint32_t n = (in_file - i < CHUNK) ? (in_file - i) : CHUNK;
        if (f.read(buf, n * rec_size) != n * rec_size) return false;
        for (uint32_t k = 0; k < n; k++)
            memcpy(&eps[i + k], buf + k * rec_size, sizeof(uint32_t));
    }
    return true;
}

// ── Acceso directo con file handle abierto ────────────────────────────────
bool DataStore::writeRaw(uint32_t phys, const Record5Min& r) {
    if (!_f_raw.seek((uint32_t)phys * sizeof(Record5Min))) return false;
    if (!write_exact(_f_raw, &r, sizeof(r))) return false;
    _f_raw.flush();   // forzar commit a flash; sin esto el write-buffer de LittleFS
                      // pierde los datos si el ESP se reinicia antes de llenar el bloque
    return true;
}
bool DataStore::readRaw(uint32_t phys, Record5Min& r) {
    return _f_raw.seek((uint32_t)phys * sizeof(Record5Min)) &&
           read_exact(_f_raw, &r, sizeof(r)) &&
           r.timestamp > 1577836800UL;  // >= 2020-01-01; filtra arranques pre-NTP (~1970)
}

// ── Índice de días: persistencia ─────────────────────────────────────────
bool DataStore::_day_idx_save() {
    File f = LittleFS.open(IDX_FILE, "w");
    if (!f) return false;
    uint32_t hdr[2] = { IDX_MAGIC, _day_idx_count };
    bool ok = write_exact(f, hdr, sizeof(hdr));
    if (ok && _day_idx_count > 0)
        ok = write_exact(f, _day_idx, _day_idx_count * sizeof(DayIdx));
    f.close();
    return ok;
}

bool DataStore::_day_idx_load_file() {
    File f = LittleFS.open(IDX_FILE, "r");
    if (!f) return false;
    uint32_t hdr[2] = {};
    bool ok = read_exact(f, hdr, sizeof(hdr));
    uint32_t count = hdr[1];
    if (!ok || hdr[0] != IDX_MAGIC || count > DAY_IDX_MAX || count > _raw.count) {
        f.close(); return false;
    }
    if (count > 0) {
        size_t expected = count * sizeof(DayIdx);
        ok = read_exact(f, _day_idx, expected);
        for (uint32_t i = 0; i < count && ok; i++) {
            if (_day_idx[i].phys_start >= _raw.capacity) ok = false;
            // La búsqueda binaria exige orden estrictamente ascendente
            if (i > 0 && _day_idx[i].day_epoch <= _day_idx[i - 1].day_epoch) ok = false;
        }
    }
    f.close();
    if (!ok) { _day_idx_count = 0; return false; }
    _day_idx_count = count;
    return true;
}

// ── Índice de días: reconstrucción desde raw ──────────────────────────────
void DataStore::_day_idx_load() {
    // Escanear el buffer raw para encontrar el inicio de cada día
    // Solo se ejecuta una vez en begin()
    _day_idx_count = 0;
    uint32_t prev_dep = 0;

    for (uint32_t li = 0; li < _raw.count; li++) {
        Record5Min r{};
        if (!readRaw(physIdx(_raw, li), r)) continue;

        // Calcular medianoche del registro
        time_t t = (time_t)r.timestamp;
        struct tm tm_r; localtime_r(&t, &tm_r);
        tm_r.tm_hour = 0; tm_r.tm_min = 0; tm_r.tm_sec = 0; tm_r.tm_isdst = -1;
        uint32_t dep = (uint32_t)mktime(&tm_r);

        if (dep != prev_dep) {
            // dayidx_append exige epochs crecientes (necesario para la búsqueda binaria)
            if (dayidx_append(_day_idx, _day_idx_count, DAY_IDX_MAX, dep, physIdx(_raw, li)))
                prev_dep = dep;
        }
    }
    DBGSERIAL.printf("[Store] Índice de días: %lu entradas (raw_count=%lu head=%lu cap=%lu)\n",
                  (unsigned long)_day_idx_count,
                  (unsigned long)_raw.count,
                  (unsigned long)_raw.head,
                  (unsigned long)_raw.capacity);
    for (uint32_t i = 0; i < _day_idx_count && i < 5; i++)
        DBGSERIAL.printf("[Store]   [%lu] dep=%lu li=%lu\n",
                       (unsigned long)i,
                       (unsigned long)_day_idx[i].day_epoch,
                       (unsigned long)_day_idx[i].phys_start);
    if (_day_idx_count > 5)
        DBGSERIAL.printf("[Store]   ... último: dep=%lu li=%lu\n",
                       (unsigned long)_day_idx[_day_idx_count-1].day_epoch,
                       (unsigned long)_day_idx[_day_idx_count-1].phys_start);

    // Diagnóstico: si el índice está vacío pero hay registros, leer los primeros
    // bytes del fichero directamente para ver qué contiene
    if (_day_idx_count == 0 && _raw.count > 0) {
        uint8_t raw16[16] = {};
        bool seekOk = _f_raw.seek(0);
        size_t nRead = _f_raw.read(raw16, 16);
        DBGSERIAL.printf("[Store] DIAG raw.bin[0]: seek=%d read=%u "
                       "bytes=[%02X %02X %02X %02X | %02X %02X | %02X %02X | "
                       "%02X %02X | %02X %02X | %02X %02X | %02X %02X]\n",
                       (int)seekOk, (unsigned)nRead,
                       raw16[0],raw16[1],raw16[2],raw16[3],
                       raw16[4],raw16[5], raw16[6],raw16[7],
                       raw16[8],raw16[9], raw16[10],raw16[11],
                       raw16[12],raw16[13], raw16[14],raw16[15]);
        DBGSERIAL.printf("[Store] DIAG sizeof(Record5Min)=%u "
                       "raw.bin size=%u\n",
                       (unsigned)sizeof(Record5Min),
                       (unsigned)_f_raw.size());
    }
}

void DataStore::_day_idx_insert(uint32_t dep, uint32_t phys_start) {
    if (dayidx_append(_day_idx, _day_idx_count, DAY_IDX_MAX, dep, phys_start))
        _day_idx_save();   // ocurre una vez al día — coste amortizado es despreciable
}

int DataStore::_day_idx_find(uint32_t dep) const {
    return dayidx_find(_day_idx, _day_idx_count, dep);
}

// ── push(): meta guardada cada 12 pushes ──────────────────────────────────
bool DataStore::push(const Record5Min& r) {
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
        DBGSERIAL.println("[Store] push: mutex timeout");
        return false;
    }

    // Detectar inicio de nuevo día para actualizar índice
    time_t t = (time_t)r.timestamp;
    struct tm tm_r; localtime_r(&t, &tm_r);
    tm_r.tm_hour = 0; tm_r.tm_min = 0; tm_r.tm_sec = 0; tm_r.tm_isdst = -1;
    uint32_t dep = (uint32_t)mktime(&tm_r);

    uint32_t phys = _raw.nextWritePhys();

    if (!writeRaw(phys, r)) {
        DBGSERIAL.printf("[Store] push FALLO escritura ts=%lu phys=%lu\n",
                       (unsigned long)r.timestamp, (unsigned long)phys);
        xSemaphoreGive(_mutex);
        return false;
    }

    // Solo actualizar estado si la escritura tuvo éxito
    _raw.commitPush();

    // ¿Es el primer registro de este día? Guardar posición física (inmutable),
    // no lógica — la posición lógica cambia con cada avance de head.
    if (_day_idx_count == 0 ||
        _day_idx[_day_idx_count-1].day_epoch != dep) {
        _day_idx_insert(dep, phys);
    }

    DBG_VERBOSE("[Store] push ts=%lu phys=%lu count=%lu\n",
                   (unsigned long)r.timestamp, (unsigned long)phys,
                   (unsigned long)_raw.count);

    if (++_pushes_since_meta_save >= META_SAVE_INTERVAL) {
        if (!saveMeta()) DBGSERIAL.println("[Store] saveMeta FALLO");
        _pushes_since_meta_save = 0;
    }

    xSemaphoreGive(_mutex);
    return true;
}

// ── readDay(): O(1) con índice + scan secuencial ──────────────────────────
uint32_t DataStore::readDay(uint32_t dep, Record5Min* out, uint32_t max) {
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) return 0;

    uint32_t next_dep = next_local_midnight(dep);
    uint32_t found    = 0;

    int idx_entry = _day_idx_find(dep);

    if (idx_entry < 0 && _day_idx_count > 0) {
        DBGSERIAL.printf("[Store] readDay dep=%lu NO ENCONTRADO. idx_count=%lu "
                       "first=%lu last=%lu\n",
                       (unsigned long)dep,
                       (unsigned long)_day_idx_count,
                       (unsigned long)_day_idx[0].day_epoch,
                       (unsigned long)_day_idx[_day_idx_count-1].day_epoch);
    }

    if (idx_entry < 0) {
        xSemaphoreGive(_mutex);
        return 0;
    }

    // Convertir posición física (inmutable) a índice lógico actual.
    // La posición física no varía nunca; el índice lógico cambia con cada
    // avance de head al envolver el anillo, de ahí que se recalcule aquí.
    uint32_t phys_s   = _day_idx[idx_entry].phys_start;
    uint32_t start_li = _raw.logicalOf(phys_s);

    DBG_VERBOSE("[Store] readDay dep=%lu idx=%d phys=%lu start_li=%lu raw_count=%lu\n",
                   (unsigned long)dep, idx_entry,
                   (unsigned long)phys_s,
                   (unsigned long)start_li,
                   (unsigned long)_raw.count);

    for (uint32_t li = start_li; li < _raw.count && found < max; li++) {
        Record5Min r{};
        if (!readRaw(physIdx(_raw, li), r)) continue;
        if (r.timestamp >= next_dep) break;
        if (r.timestamp >= dep) out[found++] = r;
    }

    DBG_VERBOSE("[Store] readDay encontrados=%lu\n", (unsigned long)found);
    xSemaphoreGive(_mutex);
    return found;
}

// ── Hourly push ───────────────────────────────────────────────────────────
bool DataStore::pushHourly(const HourlyRecord& r) {
    if (!_hrly_eps) return false;   // begin() falló antes de reservar el índice
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(500)) != pdTRUE) {
        DBGSERIAL.println("[Store] pushHourly: mutex timeout — registro horario perdido");
        return false;
    }

    // Como en push(): el anillo solo avanza si la escritura ha ido bien
    uint32_t phys = _hrly.nextWritePhys();
    bool ok = writeFile(_f_hrly, phys, &r, sizeof(r));
    if (ok) {
        _hrly.commitPush();
        _hrly_eps[phys] = r.hour_epoch;
        saveMeta();
    }
    xSemaphoreGive(_mutex);
    if (!ok) { DBGSERIAL.println("[Store] pushHourly FALLO escritura"); return false; }

    DBGSERIAL.printf("[Hourly] %08lu guardado: pv=%dW grid=%dW bat=%dW load=%dW soc=%d%% n=%d\n",
                  (unsigned long)r.hour_epoch,
                  r.avg_pv_w, r.avg_grid_w, r.avg_batt_w, r.avg_load_w,
                  r.soc_end, r.sample_count);
    return ok;
}

// ── Daily push ────────────────────────────────────────────────────────────
bool DataStore::pushDaily(const DailyRecord& r) {
    if (!_day_eps) return false;    // begin() falló antes de reservar el índice
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(500)) != pdTRUE) {
        DBGSERIAL.println("[Store] pushDaily: mutex timeout — registro diario perdido");
        return false;
    }

    // Buscar si ya existe un registro para ese día (actualizar en lugar de duplicar).
    // La búsqueda se hace sobre la copia en RAM de los epochs (DEYE-04), desde el
    // más reciente hacia atrás: no se lee flash bajo el mutex.
    int existing = ring_find_exact_from_end(_day, _day_eps, r.day_epoch);
    if (existing >= 0) {
        // Actualización in situ: head/count no cambian, la meta sigue válida
        // (DEYE-03: evita reescribir /meta2.bin en cada actualización horaria)
        const bool upd = writeFile(_f_day, physIdx(_day, (uint32_t)existing), &r, sizeof(r));
        currentDaily = r;
        xSemaphoreGive(_mutex);
        if (!upd) DBGSERIAL.println("[Store] pushDaily FALLO escritura");
        return upd;
    }

    uint32_t phys = _day.nextWritePhys();
    bool ok = writeFile(_f_day, phys, &r, sizeof(r));
    if (ok) {
        _day.commitPush();
        _day_eps[phys] = r.day_epoch;
        saveMeta();
    }
    currentDaily = r;
    xSemaphoreGive(_mutex);
    if (!ok) { DBGSERIAL.println("[Store] pushDaily FALLO escritura"); return false; }

    DBGSERIAL.printf("[Daily] %08lu guardado: pv=%.1f exp=%.1f imp=%.1f load=%.1f kWh\n",
                  (unsigned long)r.day_epoch,
                  r.pv_10wh/10.0f, r.export_10wh/10.0f,
                  r.import_10wh/10.0f, r.load_10wh/10.0f);
    return ok;
}

uint32_t DataStore::getLastRawDayEpoch() const {
    if (_day_idx_count == 0) return 0;
    return _day_idx[_day_idx_count - 1].day_epoch;
}

bool DataStore::getLastRecord(Record5Min& out) {
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(500)) != pdTRUE) return false;
    bool ok = (_raw.count > 0) &&
              readRaw(physIdx(_raw, _raw.count - 1), out);
    xSemaphoreGive(_mutex);
    return ok;
}

// ── Hourly read ───────────────────────────────────────────────────────────
uint32_t DataStore::lowerBoundHrly(uint32_t ts) {
    // Búsqueda binaria sobre la copia en RAM (DEYE-04): cero lecturas de flash
    if (!_hrly_eps) return 0;   // begin() falló antes de reservar el índice
    return ring_lower_bound(_hrly, _hrly_eps, ts);
}

uint8_t DataStore::readHourly(uint32_t dep, HourlyRecord out[24]) {
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) return 0;

    // Inicializar todas las horas como inválidas
    for (int h = 0; h < 24; h++) {
        out[h] = {};
        out[h].hour_epoch = dep + (uint32_t)h * 3600;
    }

    uint32_t next  = next_local_midnight(dep);
    uint32_t start = lowerBoundHrly(dep);
    uint8_t  found = 0;

    for (uint32_t i = start; i < _hrly.count; i++) {
        HourlyRecord r{};
        if (!readFile(_f_hrly, physIdx(_hrly, i), &r, sizeof(r))) continue;
        if (r.hour_epoch >= next) break;
        if (!(r.flags & 0x01)) continue;
        // Calcular índice de hora
        uint32_t h = (r.hour_epoch - dep) / 3600;
        if (h < 24) { out[h] = r; found++; }
    }

    xSemaphoreGive(_mutex);
    return found;
}

bool DataStore::getLastHourly(uint32_t dep, HourlyRecord& out) {
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) return false;
    uint32_t next = next_local_midnight(dep);
    bool found = false;
    uint32_t start = lowerBoundHrly(dep);
    for (uint32_t i = start; i < _hrly.count; i++) {
        HourlyRecord r{};
        if (!readFile(_f_hrly, physIdx(_hrly, i), &r, sizeof(r))) continue;
        if (r.hour_epoch >= next) break;
        if (r.flags & 0x01) { out = r; found = true; }
    }
    xSemaphoreGive(_mutex);
    return found;
}

// ── Daily read ────────────────────────────────────────────────────────────
bool DataStore::readDaily(uint32_t dep, DailyRecord& out) {
    if (!_day_eps) return false;
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(500)) != pdTRUE) return false;
    bool found = false;
    int i = ring_find_exact_from_end(_day, _day_eps, dep);   // sin leer flash (DEYE-04)
    if (i >= 0) {
        DailyRecord r{};
        if (readFile(_f_day, physIdx(_day, (uint32_t)i), &r, sizeof(r)) &&
            r.day_epoch == dep && (r.flags & 0x01)) {
            out = r; found = true;
        }
    }
    xSemaphoreGive(_mutex);
    return found;
}

uint32_t DataStore::readAllDaily(DailyRecord* out, uint32_t max) {
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(2000)) != pdTRUE) return 0;
    uint32_t n = (_day.count < max) ? _day.count : max;
    for (uint32_t i = 0; i < n; i++)
        readFile(_f_day, physIdx(_day, i), &out[i], sizeof(out[i]));
    xSemaphoreGive(_mutex);
    return n;
}

DailyRecord DataStore::getCurrentDaily() {
    return currentDaily;
}
