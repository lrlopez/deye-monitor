# Instalación y actualización del firmware

Este es el único capítulo técnico del manual. Está dirigido a quien **instala el programa por primera
vez** en una placa o a quien lo **mantiene al día**. Si tu equipo ya viene configurado y funcionando,
no necesitas leerlo, salvo la parte de [actualizar el firmware](#actualizar-el-firmware).

## Instalar desde el navegador (recomendado)

Necesitas una de las [placas compatibles](index.md#equipos-compatibles), un cable USB **de datos** (algunos solo
cargan) y un ordenador con Chrome, Edge o Firefox 151 o posterior. No hay que instalar nada más.

1. Conecta la placa al ordenador y abre
   [¿Qué placa tengo?](https://lrlopez.github.io/deye-monitor/instalar/).
2. Pulsa **Identificar mi placa** y elige el puerto. Este paso solo lee. Las dos Guition con chip anterior a la
   revisión 3 llevan el mismo; si aún no tienen Deye Monitor, te preguntará cuál es.
3. Elige qué quieres hacer:
    - **Actualizar** conserva los ajustes y el historial. La placa ya debe tener Deye Monitor.
    - **Instalar desde cero** borra **todo** lo que haya en la placa, también los ajustes y el historial. Es la
      opción para una placa nueva.
4. Comprueba que el modelo coincide con tu placa, confírmalo y pulsa el botón. Tarda unos dos minutos: no
   desconectes la placa ni cierres la página hasta que termine.

La página instala la última versión estable y comprueba lo que ha grabado. Si la instalación se interrumpe,
desconecta la placa, vuelve a conectarla y repítela.

!!! warning "Si llevas una versión de desarrollo"
    La página no compara versiones. Si tu equipo lleva una de desarrollo más nueva que la última estable, no
    uses **Actualizar**: la versión anterior podría no entender los datos guardados.

Con la placa ya instalada, sigue en [Primer arranque](#primer-arranque). Los apartados siguientes, hasta ese,
solo hacen falta para compilar el firmware.

## Compilar con PlatformIO: qué necesitas

- La placa con su cable USB.
- Un ordenador con **[PlatformIO](https://platformio.org/)** (la extensión de VS Code o la línea de
  comandos `pio`) y **Python 3.8 o superior**.
- El código del proyecto:

```bash
git clone https://github.com/lrlopez/deye-monitor.git
cd deye-monitor
```

!!! note "Los `.bin` de las *Releases* no sirven para estrenar una placa"
    Contienen **solo la aplicación**: valen para **actualizar** un equipo que ya tiene el firmware, pero les
    faltan el cargador de arranque y la tabla de particiones. Para una placa en blanco, usa la página
    anterior o PlatformIO.

## Elegir el entorno de tu placa

Si no sabes qué placa tienes, la página [¿Qué placa tengo?](https://lrlopez.github.io/deye-monitor/instalar/)
también te dice su entorno, en «Instalarlo de otra forma».

El fichero `platformio.ini` define un **entorno** por placa. Elige el tuyo:

| Placa | Entorno |
|---|---|
| Sunton 4827S043 (ESP32-S3, 480 × 272) | `sunton_4827s043` |
| Guition JC1060P470 (ESP32-P4, 1024 × 600), placa original | `guition_jc1060p470` |
| Guition JC1060P470 (ESP32-P4, 1024 × 600), revisión 3 | `guition_jc1060p470_r3` |
| Guition JC4880P443C (ESP32-P4, 480 × 800 girado a 800 × 480) | `guition_jc4880p443c` |

Usar el entorno de otra placa deja la pantalla o el táctil sin funcionar correctamente. Desde la 4.4.2
cada firmware lleva dentro el nombre de su placa y la subida manual por `/update` **rechaza** un `.bin`
de otra placa antes de instalarlo (la actualización desde GitHub hace la misma comprobación). Los `.bin`
de versiones anteriores no llevan ese nombre y se aceptan sin poder comprobarlo.

!!! warning "La Guition JC1060P470 existe en dos revisiones"
    Las placas de los primeros lotes llevan un chip ESP32-P4 «ES pre rev.300» y un panel antiguo
    (`guition_jc1060p470`). Las de los lotes de 2026 llevan un chip **rev v3.x** y un panel «V2» (lo pone
    en la parte trasera de la pantalla; `guition_jc1060p470_r3`). **No son intercambiables:** el firmware de
    una revisión no arranca en la otra (pantalla negra y sin puerto USB), y el equipo **no lo rechaza** si lo
    subes a mano desde `/update`. Si dudas, compara con la etiqueta de la trasera. Con la actualización
    desde GitHub no hay riesgo: cada placa descarga solo el fichero de su revisión.

    La revisión 3 se ha probado en una placa con chip rev v3.2 y panel V2: arranca, la pantalla se ve bien y
    el táctil responde. Aún no se ha probado con un inversor conectado ni el uso prolongado. En otro proyecto
    donde se usa el mismo panel se vieron unas rayas verticales tenues en tonos de gris medio; si las ves, avísanos.
    Comprueba el arranque con `pio device monitor`. Con el chip v3, `--target upload` falla (el esptool de
    PlatformIO se cuelga); usa en su lugar el script del proyecto, que necesita `esptool` 5.3 o superior:

    ```bash
    python3 -m venv ~/venv-esptool && ~/venv-esptool/bin/pip install esptool==5.3.dev3
    pio run -e guition_jc1060p470_r3
    ESPTOOL=~/venv-esptool/bin/esptool tools/flash_p4.sh
    ```

## Compilar y volcar

Conecta la placa por USB y ejecuta, sustituyendo el entorno por el tuyo:

```bash
pio run -e sunton_4827s043 --target upload
```

La primera compilación descarga las plataformas y bibliotecas y tarda unos minutos; las siguientes
son rápidas. Para ver lo que escribe el equipo mientras arranca:

```bash
pio device monitor
```

Las placas ESP32-P4 usan una versión de la biblioteca gráfica con un parche que se aplica
automáticamente al compilar; no tienes que hacer nada.

Para compilar sin volcar, por ejemplo para comprobar que todo funciona:

```bash
pio run -e guition_jc4880p443c
```

El resultado es `.pio/build/<entorno>/firmware.bin`.

## Primer arranque

Con la memoria vacía, el equipo arranca, **crea sus ficheros de datos** (puede tardar un poco la
primera vez) y muestra el [asistente de primer arranque](01-primeros-pasos.md#asistente-de-primer-arranque).
En el monitor serie verás algo parecido a esto cuando todo va bien:

```
[WiFi] Conectado: 192.168.1.34
[NTP] Sincronizado
[mDNS] Activo: inversor.local
[Solarman] Conectando a 192.168.1.214:8899
[Live] PV:705W Grid:-914W Bat:-37W(99%) Load:360W
```

## Sonda de temperatura y humedad (opcional) {#sonda-interior}

Las tres placas admiten una sonda **SHT40** (I2C, dirección 0x44) para mostrar la
[temperatura y la humedad interiores](02-panel-principal.md#sonda-interior). Sirven las que vienen con
cable y resistencias de 10 kΩ incorporadas; se ha previsto un cable de hasta 1 m.

!!! danger "Siempre a 3,3 V y con el equipo desenchufado"
    El SHT40 admite 3,6 V como máximo: conectado a los 5 V se estropea. Invertir la alimentación también
    puede dañarlo. Antes de enchufar la sonda, **comprueba con un multímetro** qué contactos son 3,3 V y GND.

| Cable de la sonda | Señal | Guition 7" (JP1) | Guition 4,3" (JP1) | Sunton (conector P4) |
|---|---|---|---|---|
| Rojo | VCC | pin 3 (3V3) | pin 3 (3V3) | 3.3V |
| Negro | GND | pin 5 | pin 5 | GND |
| Verde | SDA | pin 7 (GPIO1) | pin 7 (GPIO52) | IO17 |
| Amarillo | SCL | pin 9 (GPIO2) | pin 9 (GPIO51) | IO18 |

Los colores son los habituales, pero cambian de un fabricante a otro: manda la señal que indique tu sonda.

- **Guition**: JP1 es la cabecera de 2×13 pines de 2,54 mm. Los cuatro contactos están seguidos en la
  columna impar, así que basta un conector **Dupont hembra de 1×4** en el orden de la tabla. En la
  columna de al lado, los pines 2 y 4 son de **5 V**, y los pares del 20 al 26 van al chip WiFi: no los
  uses. La cabecera es la de la JC1060P470**C**; otras variantes de la placa de 7" pueden no tenerla igual.
- **Sunton**: P4 es un conector pequeño de 4 contactos. Guíate por la serigrafía, no por la posición, y
  mide el paso antes de comprar el conector.

Coloca la sonda **a 20 o 30 cm del equipo** como mínimo y fuera del sol: la pantalla da calor y falsearía la
medida. Para usar otros pines, compila con `-DINDOOR_SDA=… -DINDOOR_SCL=…` (los dos).

## Actualizar el firmware

Una vez instalado, el firmware se actualiza **por la red**, sin cables. Hay dos formas, ambas desde la
página **`/update`** de la web del equipo (`http://inversor.local/update`), que está protegida por la
[clave de administración](08-interfaz-web.md#clave-de-administracion) (sin clave definida, la página
está bloqueada).

![Página de actualización con una versión nueva disponible](img/web-actualizacion-disponible.png)

!!! warning "Si tienes la versión 4.12.0 o anterior"
    Esas versiones no aceptan el certificado nuevo de GitHub y **Buscar actualización** falla. La primera
    vez hay que [subir el fichero a mano](#subiendo-el-fichero-a-mano) desde `/update` o actualizar
    [por cable](#por-cable). A partir de la 4.13.0 la búsqueda vuelve a funcionar.

### Desde GitHub (recomendado)

1. En el bloque **Actualizar desde GitHub**, pulsa **Buscar actualización**. El equipo consulta las
   últimas *releases* publicadas y compara con la versión instalada (que se muestra junto al nombre
   de tu placa y al **modelo de datos**).
2. Aparece un **selector de versión** con las últimas publicadas (por defecto, la última estable).
   Puedes elegir otra, también una **anterior** (el botón pasa a «Volver a vX.Y.Z»). Pulsa el botón
   y **confirma** en el segundo paso. Hay un enlace a las notas de la versión.
3. El equipo **descarga** el fichero de **tu placa**, comprueba su integridad y, solo si todo es
   correcto, lo instala y **se reinicia**. Mientras tanto, la pantalla muestra una barra con el
   avance y el resto de la interfaz queda parado. No desconectes el equipo hasta que se reinicie.

La descarga se verifica antes de instalar: conexión cifrada con certificado comprobado, tamaño,
cabecera del fichero y **huella SHA-256** publicada por GitHub. Si cualquier comprobación falla, **no
se instala nada** y el equipo sigue funcionando con la versión actual.

!!! warning "Volver a una versión anterior: el modelo de datos"
    Cada firmware lleva la **versión de su modelo de datos** (el formato de la configuración y el
    historial). Se acepta una versión con el **mismo modelo o superior** (migrará lo guardado) y se
    **rechaza una con modelo inferior**, porque no entendería lo que el equipo ya tiene guardado. Se
    comprueba en la descarga (se corta en cuanto se ve la marca) y también en la subida manual, siempre
    antes de activar la imagen: si se rechaza, no se instala nada. Las versiones hasta la 4.4.2 no
    llevan la marca y cuentan como modelo 1 (por eso la protección solo empieza a actuar desde la
    primera versión que la incluye: una 4.4.2 ya instalada no puede aplicarla). Lo mismo puede hacerse **desde la pantalla táctil**
    (Configuración → Sistema, ver [Configuración](07-configuracion.md#sistema)).

!!! note "Si falla la descarga"
    Si GitHub cambiara de autoridad certificadora, la descarga automática podría fallar «cerrada» (por
    seguridad). La subida manual, descrita a continuación, seguiría funcionando.

### Subiendo el fichero a mano

1. Descarga de la página de *Releases* del proyecto el fichero de tu placa
   (`deye_monitor_<placa>_<versión>.bin`).
2. En `/update`, en el bloque inferior, elige el fichero y pulsa **Actualizar**.
3. La barra de progreso muestra la subida; al terminar, el equipo se reinicia solo.

### Por cable

Con el equipo conectado por USB, la [página de instalación](#instalar-desde-el-navegador-recomendado) lo
actualiza si eliges **Actualizar**. Con PlatformIO, `pio run -e <entorno> --target upload` hace lo mismo.

!!! note "Tu configuración y tu historial se conservan"
    Actualizar el firmware no borra la configuración ni el historial: viven en zonas de memoria
    distintas a la del programa. La excepción es **Instalar desde cero**, que borra toda la placa.

## Versiones y novedades

Cada versión publicada en GitHub incluye un fichero por placa y el **registro de cambios**
(`CHANGELOG.md`), donde se detalla lo nuevo, lo corregido y los cambios que pueden afectar a tu
instalación. La **versión instalada** aparece en la pantalla de arranque, en la página `/update` y en
el pie del panel web. Las versiones de desarrollo llevan un sufijo con el número de cambios y el
identificador de la compilación (por ejemplo, `3.7.0+24.g1a2b3c4`).

## Ajustes avanzados de compilación

Algunos umbrales internos (los límites de las alertas, el factor de CO2, los tiempos de aviso de datos obsoletos…)
están reunidos con nombre en `src/tuning.h` y pueden cambiarse al compilar añadiendo una línea
`-DTUNE_NOMBRE=valor` a los `build_flags` de tu entorno en `platformio.ini`. Es un ajuste para quien
compila su propio firmware; no hace falta tocar nada para un uso normal.

## Documentación

Este manual está en la carpeta `docs/manual` del repositorio, escrito en Markdown. Se publica
automáticamente como **web** (GitHub Pages), como **PDF** y como **ZIP descargable** con cada
versión; las instrucciones para generarlo en local están en `docs/manual/README.md`.
