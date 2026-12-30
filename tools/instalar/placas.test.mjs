// node --test tools/instalar/placas.test.mjs
import test from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { PLACAS, candidatas, buscarMarca, crc32, ranuraActiva, trozos, RANURAS, ficherosAGrabar, tablaDeye } from "../../docs/manual/instalar/placas.mjs";

const bytes = (s) => new TextEncoder().encode(s);
const otadata = (a, b) => {
  const d = new Uint8Array(0x2000).fill(0xff), v = new DataView(d.buffer);
  [a, b].forEach((s, i) => {
    if (!s) return;
    v.setUint32(i * 0x1000, s.sec, true);
    v.setUint32(i * 0x1000 + 24, s.estado ?? 0xffffffff, true);
    v.setUint32(i * 0x1000 + 28, s.crc ?? crc32(d.subarray(i * 0x1000, i * 0x1000 + 4)), true);
  });
  return d;
};

test("el chip decide la placa, salvo en las dos Guition con P4 anterior a la revisión 3", () => {
  assert.deepEqual(candidatas("ESP32-S3", 0).entornos, ["sunton_4827s043"]);
  assert.deepEqual(candidatas("ESP32-P4", 300).entornos, ["guition_jc1060p470_r3"]);
  assert.deepEqual(candidatas("ESP32-P4", 302), { entornos: ["guition_jc1060p470_r3"], leerMarca: false });
  assert.deepEqual(candidatas("ESP32-P4", 103), { entornos: ["guition_jc1060p470", "guition_jc4880p443c"], leerMarca: true });
  assert.deepEqual(candidatas("ESP32", 300).entornos, []);
  for (const [c, r] of [["ESP32-S3", 0], ["ESP32-P4", 0], ["ESP32-P4", 300]])
    for (const e of candidatas(c, r).entornos) assert.ok(PLACAS[e]);
});

test("la marca se encuentra completa y se ignora el prefijo suelto", () => {
  assert.equal(buscarMarca(bytes("xxDEYE_FW_ENV:\0\0\0DEYE_FW_ENV:guition_jc4880p443c\0yy")), "guition_jc4880p443c");
  assert.equal(buscarMarca(bytes("DEYE_FW_ENV:guition_jc1060p470_r3\0")), "guition_jc1060p470_r3");
  assert.equal(buscarMarca(bytes("DEYE_FW_ENV:guition_jc10")), null);   // cortada al final del trozo
  assert.equal(buscarMarca(bytes("nada")), null);
});

test("ranura activa", () => {
  assert.equal(crc32(Uint8Array.of(1, 0, 0, 0)), 0x4743989a);           // valor de boot_app0.bin
  assert.equal(ranuraActiva(otadata()), RANURAS[0]);
  assert.equal(ranuraActiva(otadata({ sec: 1 })), RANURAS[0]);
  assert.equal(ranuraActiva(otadata({ sec: 1 }, { sec: 2 })), RANURAS[1]);
  assert.equal(ranuraActiva(otadata({ sec: 3 }, { sec: 2 })), RANURAS[0]);
  assert.equal(ranuraActiva(otadata({ sec: 1 }, { sec: 2, estado: 4 })), RANURAS[0]);
  assert.equal(ranuraActiva(otadata({ sec: 1 }, { sec: 2, crc: 0 })), RANURAS[0]);
});

test("los trozos cubren la ranura y empiezan donde suele estar la marca", () => {
  const t = trozos(0x400000);
  assert.equal(t[0].dir, 0x490000);
  assert.equal(new Set(t.map((x) => x.dir)).size, 0x2f0000 / 0x10000);
  assert.ok(t.every((x) => x.tam > 0x10000));
});

test("al actualizar solo se graban la aplicación y, al final, otadata", () => {
  const placas = { x: [0x2000, 0x8000, 0xe000, 0x10000].map((dir) => ({ dir })) };
  const dirs = (modo) => ficherosAGrabar({ placas }, "x", modo).map((f) => f.dir);
  assert.deepEqual(dirs("actualizar"), [0x10000, 0xe000]);
  assert.deepEqual(dirs("cero"), [0x2000, 0x8000, 0xe000, 0x10000]);
  assert.equal(ficherosAGrabar({ placas }, "otra", "cero"), null);
  assert.equal(ficherosAGrabar(null, "x", "cero"), null);
});

test("tablaDeye coincide con partitions.csv", async () => {
  const csv = await readFile(new URL("../../partitions.csv", import.meta.url), "utf8");
  const filas = csv.split("\n").filter((l) => l && !l.startsWith("#")).map((l) => l.split(",").map((x) => x.trim()));
  const b = new Uint8Array(0x1000).fill(0xff), v = new DataView(b.buffer);
  filas.forEach(([nombre, , , dir, tam], i) => {
    b.fill(0, i * 32, i * 32 + 32);
    v.setUint16(i * 32, 0x50aa, true);
    v.setUint32(i * 32 + 4, Number(dir), true);
    v.setUint32(i * 32 + 8, Number(tam), true);
    b.set(bytes(nombre), i * 32 + 12);
  });
  assert.ok(tablaDeye(b));
  v.setUint32(2 * 32 + 8, 0x100000, true);   // app0 de otro tamaño
  assert.ok(!tablaDeye(b));
  assert.ok(!tablaDeye(new Uint8Array(0x1000).fill(0xff)));
});
