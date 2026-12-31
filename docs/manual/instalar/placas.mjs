// Qué placa es, a partir de lo que se lee por USB. Sin DOM ni puerto serie: se prueba con
// `node --test tools/instalar/placas.test.mjs`.

export const PLACAS = {
  sunton_4827s043: { nombre: "Sunton 4827S043", detalle: "4,3 pulgadas, 480 × 272" },
  guition_jc1060p470: { nombre: "Guition JC1060P470, placa original", detalle: "7 pulgadas, 1024 × 600" },
  guition_jc1060p470_r3: { nombre: "Guition JC1060P470, revisión 3", detalle: "7 pulgadas, 1024 × 600, panel «V2»" },
  guition_jc4880p443c: { nombre: "Guition JC4880P443C", detalle: "4,3 pulgadas, 480 × 800 (se usa en horizontal)" },
};

// chip: nombre que da esptool-js. revision: mayor × 100 + menor (301 = v3.1).
// Devuelve { entornos: [...], leerMarca }. Con un solo entorno, el chip basta.
export function candidatas(chip, revision) {
  if (chip === "ESP32-S3") return { entornos: ["sunton_4827s043"], leerMarca: false };
  if (chip === "ESP32-P4" && revision >= 300) return { entornos: ["guition_jc1060p470_r3"], leerMarca: false };
  if (chip === "ESP32-P4") return { entornos: ["guition_jc1060p470", "guition_jc4880p443c"], leerMarca: true };
  return { entornos: [], leerMarca: false };
}

// Cada firmware lleva «DEYE_FW_ENV:<entorno>\0» (src/fw_env_marker.h). El prefijo aparece también
// suelto, seguido de \0: esa copia no cuenta. Devuelve el entorno o null.
const PREFIJO = "DEYE_FW_ENV:";
export function buscarMarca(bytes) {
  const p = [...PREFIJO].map((c) => c.charCodeAt(0));
  for (let i = bytes.indexOf(p[0]); i >= 0; i = bytes.indexOf(p[0], i + 1)) {
    if (!p.every((c, k) => bytes[i + k] === c)) continue;
    let s = "", j = i + p.length;
    while (j < bytes.length && bytes[j] !== 0 && s.length < 40) s += String.fromCharCode(bytes[j++]);
    if (bytes[j] === 0 && /^[a-z0-9_]+$/.test(s)) return s;
  }
  return null;
}

// Ranura activa según otadata (dos sectores de 4 KiB): gana la secuencia válida más alta.
// Con otadata vacía arranca app0.
export const RANURAS = [0x10000, 0x400000];
export function ranuraActiva(otadata) {
  const v = new DataView(otadata.buffer, otadata.byteOffset, otadata.byteLength);
  let mejor = 0;
  for (const base of [0, 0x1000]) {
    const sec = v.getUint32(base, true), estado = v.getUint32(base + 24, true);
    const valida = sec !== 0xffffffff && sec > 0 && v.getUint32(base + 28, true) === crc32(otadata.subarray(base, base + 4));
    if (valida && estado !== 3 && estado !== 4) mejor = Math.max(mejor, sec);   // 3 y 4: descartada
  }
  return mejor ? RANURAS[(mejor - 1) % 2] : RANURAS[0];
}

// CRC de otadata: el de esp_rom_crc32_le(UINT32_MAX, …)
export function crc32(bytes) {
  let c = 0;
  for (const b of bytes) {
    c ^= b;
    for (let k = 0; k < 8; k++) c = c & 1 ? (c >>> 1) ^ 0xedb88320 : c >>> 1;
  }
  return (c ^ 0xffffffff) >>> 0;
}

// Trozos en los que buscar la marca, empezando por donde suele estar (0x90000–0xF0000 en las Guition).
// Se solapan para no partirla.
export function trozos(inicio, tam = 0x2f0000, paso = 0x10000, solape = 0x40) {
  const t = [];
  for (let o = 0; o < tam; o += paso) t.push({ dir: inicio + o, tam: Math.min(paso + solape, tam - o + solape) });
  const cerca = (x) => (x.dir - inicio >= 0x90000 && x.dir - inicio < 0xf0000 ? 0 : 1);
  return t.sort((a, b) => cerca(a) - cerca(b) || a.dir - b.dir);
}

// ── Instalación ─────────────────────────────────────────────────────────
export const OTADATA = 0xe000, APP0 = 0x10000;

// La tabla de particiones (0x8000) es la de partitions.csv. Sin esto no se puede actualizar conservando
// los datos: la placa lleva otro programa, o ninguno.
export function tablaDeye(b) {
  const v = new DataView(b.buffer, b.byteOffset, b.byteLength), hay = {};
  for (let p = 0; p + 32 <= b.length && v.getUint16(p, true) === 0x50aa; p += 32) {
    const nombre = String.fromCharCode(...b.subarray(p + 12, p + 28)).split("\0")[0];
    hay[nombre] = [v.getUint32(p + 4, true), v.getUint32(p + 8, true)].join();
  }
  const esperada = { nvs: [0x9000, 0x5000], otadata: [OTADATA, 0x2000], app0: [APP0, 0x3f0000], app1: [0x400000, 0x3f0000], spiffs: [0x7f0000, 0x800000] };
  return Object.entries(esperada).every(([n, x]) => hay[n] === x.join());
}

// Ficheros que se graban, en orden. `indice` es firmware/indice.json (lo crea tools/instalar/publicar.py).
// Al actualizar, la aplicación va antes que otadata: si se corta con app1 en uso, la placa sigue arrancando
// la versión anterior. Los ajustes (nvs) y el historial (spiffs) no se tocan.
export function ficherosAGrabar(indice, env, modo) {
  const todos = indice?.placas?.[env];
  if (!todos) return null;
  const orden = modo === "actualizar" ? [APP0, OTADATA] : todos.map((f) => f.dir);
  const lista = orden.map((dir) => todos.find((f) => f.dir === dir));
  return lista.includes(undefined) ? null : lista;
}
