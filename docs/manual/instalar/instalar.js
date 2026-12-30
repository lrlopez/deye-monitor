// Página «¿Qué placa tengo?»: lee el chip por USB (Web Serial) y dice qué firmware le corresponde.
// Solo lee: no escribe ni borra la flash. No envía nada a ningún servidor.
import { PLACAS, candidatas, buscarMarca, ranuraActiva, trozos } from "./placas.mjs";

const $ = (id) => document.getElementById(id);
const BAUDIOS = 115200;   // sin subir la velocidad: basta para esto y no falla con ningún adaptador
let cancelado = false;

function estado(texto, tipo = "info") {
  $("estado").textContent = texto;
  $("estado").dataset.tipo = tipo;
}
function anotar(texto) {
  $("registro").textContent += texto + "\n";
}
function mostrar(id, si) { $(id).hidden = !si; }

function resultado(env, porque) {
  const p = PLACAS[env];
  $("r-nombre").textContent = p.nombre;
  $("r-detalle").textContent = p.detalle;
  $("r-porque").textContent = porque;
  $("r-entorno").textContent = env;
  $("r-fichero").textContent = `deye_monitor_${env}_<versión>.bin`;
  $("r-orden").textContent = env === "guition_jc1060p470_r3"
    ? `pio run -e ${env}\nESPTOOL=~/venv-esptool/bin/esptool tools/flash_p4.sh`
    : `pio run -e ${env} --target upload`;
  mostrar("pregunta", false);
  mostrar("resultado", true);
  $("resultado").focus();
}

function preguntar() {
  mostrar("pregunta", true);
  $("pregunta").focus();
}

async function leer(cargador, dir, tam) {
  const datos = await cargador.readFlash(dir, tam);
  await cargador.transport.read(3000);   // huella MD5 que el chip envía al final y la librería no recoge
  return datos;
}

async function marcaInstalada(cargador) {
  // Como hace esptool: por el USB del propio chip, el vigilante reiniciaría la placa a mitad de la lectura
  await cargador.chip.postConnect?.(cargador);
  await cargador.runStub();   // leer la flash necesita el programa auxiliar de Espressif, en RAM
  const inicio = ranuraActiva(await leer(cargador, 0xe000, 0x2000));
  if ((await leer(cargador, inicio, 0x1000))[0] !== 0xe9) return null;   // sin firmware en esa zona
  const lista = trozos(inicio);
  $("avance").max = lista.length;
  mostrar("avance", true);
  mostrar("saltar", true);
  for (let i = 0; i < lista.length && !cancelado; i++) {
    $("avance").value = i;
    const env = buscarMarca(await leer(cargador, lista[i].dir, lista[i].tam));
    if (env) return env;
  }
  return null;
}

async function identificar() {
  let puerto;
  try {
    puerto = await navigator.serial.requestPort();
  } catch (e) {
    if (e.name === "NotFoundError") estado("No has elegido ningún puerto. Si la lista salía vacía, prueba con otro cable: algunos solo cargan.", "aviso");
    else estado(`El navegador no ha dejado abrir el puerto: ${e.message}`, "error");
    return;
  }
  cancelado = false;
  $("registro").textContent = "";
  mostrar("resultado", false);
  mostrar("pregunta", false);
  $("conectar").disabled = true;
  let transporte, cargador;
  try {
    estado("Conectando con la placa…");
    const { ESPLoader, Transport } = await import("./vendor/esptool-js-0.7.1.js");
    transporte = new Transport(puerto);
    cargador = new ESPLoader({
      transport: transporte, baudrate: BAUDIOS, romBaudrate: BAUDIOS,
      terminal: { clean() {}, write(t) { anotar(t); }, writeLine(t) { anotar(t); } },
    });
    cargador.FLASH_READ_TIMEOUT = 5000;   // por defecto, 100 s sin respuesta
    await cargador.detectChip();
    if (!cargador.chip) throw new Error("no se reconoce el chip");
    const chip = cargador.chip.CHIP_NAME;
    const revision = chip === "ESP32-P4" ? await cargador.chip.getChipRevision(cargador) : 0;
    const visible = chip === "ESP32-P4" ? `${chip} revisión ${Math.floor(revision / 100)}.${revision % 100}` : chip;
    anotar(`Chip: ${visible}`);
    const { entornos, leerMarca } = candidatas(chip, revision);

    if (!entornos.length) {
      estado(`Es un ${visible}: no corresponde a ninguna de las placas compatibles.`, "aviso");
    } else if (!leerMarca) {
      estado("Placa identificada.", "bien");
      resultado(entornos[0], `Lleva un chip ${visible}. De las placas compatibles, solo esta lo usa.`);
    } else {
      estado("Este chip lo llevan dos placas. Mirando si ya tiene Deye Monitor instalado: puede tardar unos minutos…");
      let env = null;
      try { env = await marcaInstalada(cargador); } catch (e) { anotar(`No se ha podido leer la flash: ${e.message}`); }
      if (entornos.includes(env)) {
        estado("Placa identificada.", "bien");
        resultado(env, `Lleva un chip ${visible} y ya tiene instalado Deye Monitor para esta placa.`);
      } else {
        if (env) anotar(`El firmware instalado es de otra placa: ${env}`);
        estado(`Es una Guition con chip ${visible}. Falta saber cuál de las dos.`, "aviso");
        preguntar();
      }
    }
  } catch (e) {
    anotar(`Error: ${e.message}`);
    estado("No he podido hablar con la placa. Cierra cualquier otro programa que use el puerto y reintenta. "
      + "Si sigue igual, mantén pulsado el botón BOOT mientras conectas.", "error");
  } finally {
    mostrar("avance", false);
    mostrar("saltar", false);
    try { if (cargador?.chip) await cargador.after("hard_reset"); } catch (e) { anotar(`Reinicio: ${e.message}`); }
    try { await transporte?.disconnect(); } catch (e) { anotar(`Cierre: ${e.message}`); }
    $("conectar").disabled = false;
  }
}

if ("serial" in navigator) {
  $("conectar").addEventListener("click", identificar);
  $("saltar").addEventListener("click", () => { cancelado = true; });
} else {
  $("conectar").disabled = true;
  estado("Este navegador no puede acceder al USB. Usa Chrome, Edge o Firefox 151 o posterior en un ordenador, o elige tu placa en la tabla de abajo.", "aviso");
}
for (const b of document.querySelectorAll("[data-env]")) {
  b.addEventListener("click", () => resultado(b.dataset.env, "La has elegido tú."));
}
