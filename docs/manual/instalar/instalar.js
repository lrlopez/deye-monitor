// Página «¿Qué placa tengo?»: lee el chip por USB (Web Serial), dice qué placa es e instala el firmware.
// Identificar solo lee. Solo se graba tras elegir el modo y confirmar el modelo. No envía nada a ningún servidor.
import { PLACAS, candidatas, buscarMarca, ranuraActiva, trozos, tablaDeye, ficherosAGrabar } from "./placas.mjs";

const $ = (id) => document.getElementById(id);
const BAUDIOS_ROM = 115200;
const BAUDIOS = 460800;   // si el adaptador no los admite, esptool-js vuelve a 115200
let cancelado = false, ocupado = false;
let puerto = null;        // el último elegido: no se vuelve a pedir para instalar
let placa = null;         // entorno propuesto o elegido
let indice = null;        // firmware/indice.json

function estado(texto, tipo = "info") {
  $("estado").textContent = texto;
  $("estado").dataset.tipo = tipo;
}
function anotar(texto) {
  $("registro").textContent += texto + "\n";
}
function mostrar(id, si) { $(id).hidden = !si; }
function avance(valor, max = 1) {
  mostrar("avance", true);
  if (valor === null) $("avance").removeAttribute("value");
  else { $("avance").max = max; $("avance").value = valor; }
}
function ocupar(si) {
  ocupado = si;
  for (const e of document.querySelectorAll("#conectar, #i-modo, #i-confirmo, [data-env]")) e.disabled = si;
  if (!si) { mostrar("avance", false); mostrar("saltar", false); }
  revisarBoton();
}

// ── Resultado ───────────────────────────────────────────────────────────

const modo = () => document.querySelector("[name=modo]:checked")?.value;

function revisarBoton() {
  const b = $("instalar"), cero = modo() === "cero";
  b.disabled = ocupado || !("serial" in navigator) || !modo() || !$("i-confirmo").checked;
  b.textContent = cero ? "Borrar e instalar" : "Instalar";
  b.classList.toggle("peligro", cero);
}

function resultado(env, porque) {
  const p = PLACAS[env];
  placa = env;
  $("r-nombre").textContent = $("i-placa").textContent = p.nombre;
  $("r-detalle").textContent = p.detalle;
  $("r-porque").textContent = porque;
  $("r-entorno").textContent = env;
  $("r-fichero").textContent = `deye_monitor_${env}_<versión>.bin`;
  $("r-orden").textContent = env === "guition_jc1060p470_r3"
    ? `pio run -e ${env}\nESPTOOL=~/venv-esptool/bin/esptool tools/flash_p4.sh`
    : `pio run -e ${env} --target upload`;
  const disponible = !!ficherosAGrabar(indice, env, "cero");
  $("i-version").textContent = disponible ? indice.version : "";
  $("i-confirmo").checked = false;
  for (const r of document.querySelectorAll("[name=modo]")) r.checked = false;
  mostrar("instalacion", disponible);
  mostrar("sin-instalacion", !disponible);
  mostrar("pregunta", false);
  mostrar("resultado", true);
  revisarBoton();
  $("resultado").focus();
}

function preguntar() {
  mostrar("pregunta", true);
  $("pregunta").focus();
}

// ── Placa ───────────────────────────────────────────────────────────────

async function pedirPuerto() {
  try {
    puerto = await navigator.serial.requestPort();
    return true;
  } catch (e) {
    if (e.name === "NotFoundError") estado("No has elegido ningún puerto. Si la lista salía vacía, prueba con otro cable: algunos solo cargan.", "aviso");
    else estado(`El navegador no ha dejado abrir el puerto: ${e.message}`, "error");
    return false;
  }
}

// Conecta, identifica el chip, ejecuta `tarea` y deja siempre la placa reiniciada y el puerto cerrado
async function conPlaca(tarea) {
  let transporte, cargador;
  try {
    const { ESPLoader, Transport } = await import("./vendor/esptool-js-0.8.1.js");
    transporte = new Transport(puerto);
    cargador = new ESPLoader({
      transport: transporte, baudrate: BAUDIOS, romBaudrate: BAUDIOS_ROM,
      terminal: { clean() {}, write(t) { anotar(t); }, writeLine(t) { anotar(t); } },
    });
    cargador.FLASH_READ_TIMEOUT = 5000;   // por defecto, 100 s sin respuesta
    await cargador.detectChip();
    if (!cargador.chip) throw new Error("no se reconoce el chip");
    const chip = cargador.chip.CHIP_NAME;
    const revision = chip === "ESP32-P4" ? await cargador.chip.getChipRevision(cargador) : 0;
    const visible = chip === "ESP32-P4" ? `${chip} revisión ${Math.floor(revision / 100)}.${revision % 100}` : chip;
    anotar(`Chip: ${visible}`);
    return await tarea(cargador, visible, candidatas(chip, revision));
  } finally {
    try { if (cargador?.chip) await cargador.after("hard_reset"); } catch (e) { anotar(`Reinicio: ${e.message}`); }
    try { await transporte?.disconnect(); } catch (e) { anotar(`Cierre: ${e.message}`); }
  }
}

// Leer y grabar la flash necesita el programa auxiliar de Espressif, que se carga en RAM
async function cargarAuxiliar(cargador) {
  // Como hace esptool: por el USB del propio chip, el vigilante reiniciaría la placa a mitad del trabajo
  await cargador.chip.postConnect?.(cargador);
  await cargador.runStub();
  if (!cargador.IS_STUB) throw new Error("la placa no admite el programa auxiliar");
  await cargador.changeBaud();
}

// ── Identificar ─────────────────────────────────────────────────────────

async function marcaInstalada(cargador) {
  await cargarAuxiliar(cargador);
  const inicio = ranuraActiva(await cargador.readFlash(0xe000, 0x2000));
  if ((await cargador.readFlash(inicio, 0x1000))[0] !== 0xe9) return null;   // sin firmware en esa zona
  const lista = trozos(inicio);
  mostrar("saltar", true);
  for (let i = 0; i < lista.length && !cancelado; i++) {
    avance(i, lista.length);
    const env = buscarMarca(await cargador.readFlash(lista[i].dir, lista[i].tam));
    if (env) return env;
  }
  return null;
}

async function identificar() {
  if (!await pedirPuerto()) return;
  cancelado = false;
  $("registro").textContent = "";
  mostrar("resultado", false);
  mostrar("pregunta", false);
  ocupar(true);
  let alTerminar = () => {};
  try {
    estado("Conectando con la placa…");
    await conPlaca(async (cargador, visible, { entornos, leerMarca }) => {
      if (!entornos.length) {
        estado(`Es un ${visible}: no corresponde a ninguna de las placas compatibles.`, "aviso");
      } else if (!leerMarca) {
        estado("Placa identificada.", "bien");
        alTerminar = () => resultado(entornos[0], `Lleva un chip ${visible}. De las placas compatibles, solo esta lo usa.`);
      } else {
        estado("Este chip lo llevan dos placas. Mirando si ya tiene Deye Monitor instalado: puede tardar un minuto…");
        let env = null;
        try { env = await marcaInstalada(cargador); } catch (e) { anotar(`No se ha podido leer la flash: ${e.message}`); }
        if (entornos.includes(env)) {
          estado("Placa identificada.", "bien");
          alTerminar = () => resultado(env, `Lleva un chip ${visible} y ya tiene instalado Deye Monitor para esta placa.`);
        } else {
          if (env) anotar(`El firmware instalado es de otra placa: ${env}`);
          estado(`Es una Guition con chip ${visible}. Falta saber cuál de las dos.`, "aviso");
          alTerminar = preguntar;
        }
      }
    });
  } catch (e) {
    anotar(`Error: ${e.message}`);
    estado("No he podido hablar con la placa. Cierra cualquier otro programa que use el puerto y reintenta. "
      + "Si sigue igual, mantén pulsado el botón BOOT mientras conectas.", "error");
  } finally {
    ocupar(false);
  }
  alTerminar();   // con la placa ya reiniciada y el puerto libre
}

// ── Instalar ────────────────────────────────────────────────────────────

class Aviso extends Error {}   // no se ha grabado nada: el texto se enseña tal cual

async function descargar(lista) {
  const datos = [];
  for (const f of lista) {
    const r = await fetch(new URL(`firmware/${f.fichero}`, import.meta.url));
    if (!r.ok) throw new Aviso(`No se ha podido descargar el firmware (error ${r.status}). No se ha grabado nada.`);
    const b = new Uint8Array(await r.arrayBuffer());
    const huella = [...new Uint8Array(await crypto.subtle.digest("SHA-256", b))].map((x) => x.toString(16).padStart(2, "0")).join("");
    if (huella !== f.sha256) throw new Aviso("El firmware descargado está dañado. Recarga la página y reintenta. No se ha grabado nada.");
    datos.push({ address: f.dir, data: b });
  }
  return datos;
}

const avisarAlSalir = (e) => e.preventDefault();

async function instalar() {
  const env = placa, cero = modo() === "cero";
  if (!puerto && !await pedirPuerto()) return;
  $("registro").textContent = "";
  ocupar(true);
  avance(null);
  $("estado").scrollIntoView({ block: "center" });
  let grabando = false;
  addEventListener("beforeunload", avisarAlSalir);
  try {
    estado("Descargando el firmware…");
    const ficheros = await descargar(ficherosAGrabar(indice, env, cero ? "cero" : "actualizar"));
    estado("Conectando con la placa…");
    await conPlaca(async (cargador, visible, { entornos }) => {
      if (!entornos.includes(env)) throw new Aviso(`La placa conectada lleva un ${visible} y no es una ${PLACAS[env].nombre}. No se ha grabado nada.`);
      await cargarAuxiliar(cargador);
      const tam = await cargador.detectFlashSize();
      if (tam !== "16MB") throw new Aviso(`La placa tiene ${tam || "un tamaño desconocido"} de memoria flash y Deye Monitor necesita 16 MB. No se ha grabado nada.`);
      if (!cero && !tablaDeye(await cargador.readFlash(0x8000, 0x1000))) {
        throw new Aviso("Esta placa no tiene Deye Monitor, así que no hay nada que actualizar. Elige «Instalar desde cero». No se ha grabado nada.");
      }
      grabando = true;
      if (cero) {
        estado("Borrando la placa. No la desconectes…");
        await cargador.eraseFlash();
      }
      estado("Instalando. No desconectes la placa ni cierres esta página…");
      const total = ficheros.reduce((n, f) => n + f.data.length, 0);
      const previos = ficheros.map((_, i) => ficheros.slice(0, i).reduce((n, f) => n + f.data.length, 0));
      // Comprueba cada fichero con su MD5 y falla si lo grabado no coincide
      await cargador.writeFlash({
        fileArray: ficheros, flashMode: "keep", flashFreq: "keep", flashSize: "keep", eraseAll: false, compress: true,
        reportProgress: (i, hecho) => avance(previos[i] + hecho, total),
      });
    });
    estado(`Instalado Deye Monitor ${indice.version} y comprobado. La placa se está reiniciando. `
      + (cero ? "La primera vez tarda un poco más y muestra el asistente de configuración." : "Se han conservado los ajustes y el historial.")
      + " Si la pantalla sigue apagada, desconecta el cable y vuelve a conectarlo.", "bien");
  } catch (e) {
    anotar(`Error: ${e.message}`);
    if (e instanceof Aviso) estado(e.message, "aviso");
    else if (grabando) estado("La instalación se ha interrumpido y la placa puede no arrancar. No está estropeada: desconéctala, vuelve a conectarla y repite la instalación. "
      + "Si no responde, mantén pulsado el botón BOOT mientras la conectas.", "error");
    else estado("No he podido preparar la placa y no se ha grabado nada. Cierra cualquier otro programa que use el puerto y reintenta. "
      + "Si sigue igual, mantén pulsado el botón BOOT mientras conectas.", "error");
    puerto = null;   // tras un fallo puede haber que elegir otro
  } finally {
    removeEventListener("beforeunload", avisarAlSalir);
    ocupar(false);
  }
}

// ── Inicio ──────────────────────────────────────────────────────────────

try {
  const r = await fetch(new URL("firmware/indice.json", import.meta.url), { cache: "no-cache", signal: AbortSignal.timeout(8000) });
  if (r.ok) indice = await r.json();
} catch (e) { anotar(`Sin firmware publicado: ${e.message}`); }

if ("serial" in navigator) {
  $("conectar").addEventListener("click", identificar);
  $("saltar").addEventListener("click", () => { cancelado = true; });
  $("instalar").addEventListener("click", instalar);
  $("i-modo").addEventListener("change", revisarBoton);
  $("i-confirmo").addEventListener("change", revisarBoton);
} else {
  $("conectar").disabled = true;
  estado("Este navegador no puede acceder al USB. Usa Chrome, Edge o Firefox 151 o posterior en un ordenador, o elige tu placa en la tabla de abajo.", "aviso");
}
for (const b of document.querySelectorAll("[data-env]")) {
  b.addEventListener("click", () => resultado(b.dataset.env, "La has elegido tú."));
}
