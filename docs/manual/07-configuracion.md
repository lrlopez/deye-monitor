# Configuración

La primera pantalla (en el extremo izquierdo, dos a la izquierda del panel) reúne todos los ajustes del equipo. Desde aquí se puede
configurar todo sin ordenador.

## El menú

La pantalla se presenta como un **menú de diez tarjetas** (WiFi y red, Inversor, Batería, Gráfica,
Telegram, Pantalla, Tiempo, Acceso web, Actualizaciones y Datos), cada una con su icono y un resumen de su
estado actual («MiRed», «Objetivo 25%», «Autoescalado», «Sin clave», «Versión 4.6.0»…). Si una sección
tiene un campo mal escrito, su tarjeta muestra «Revisar» en rojo. Toca una para abrir solo esa sección;
el **título de la barra superior**, junto a la casa («‹ Inversor»), vuelve al menú.

La barra superior y la inferior quedan **siempre fijas**: si una sección no cabe en la pantalla, se
desliza solo su contenido (con el dedo, arriba y abajo). Al escribir en un campo, el contenido sube
solo para que el teclado no lo tape.

![Menú de configuración](img/config-menu.png)

En la barra inferior hay siempre dos botones, con el resultado del último guardado entre ellos:

- **Guardar** guarda **todos** los cambios hechos en cualquier sección, no solo la que tienes
  abierta.
- **Reiniciar sin guardar** reinicia el equipo descartando los cambios (pide confirmación).

!!! note "¿Cuándo reinicia el equipo al guardar?"
    Solo cuando cambias algo que se aplica al arrancar: la **WiFi**, la **IP o el número de serie del
    inversor**, el **nombre mDNS** o la **zona horaria**. El brillo, Telegram, la gráfica, el reloj y
    el resto de ajustes se aplican al instante, sin reiniciar.

## Validación inmediata

Cada campo se comprueba **mientras escribes**. Si un dato no es válido, el campo se rodea de rojo y un
aviso en la parte superior te explica el motivo (IP del inversor mal escrita, número de serie con
letras, clave demasiado corta…). Además, solo se pueden teclear los caracteres que tienen sentido
(por ejemplo, dígitos y puntos en una IP). **Guardar** se niega mientras haya un campo inválido y te
lleva a la sección con el error.

![Aviso de un campo no válido](img/config-validacion.png)

## WiFi y red

![Sección WiFi y red](img/config-wifi.png)

Reúne todo lo relativo a la conexión del equipo:

- **SSID** y **Contraseña** de tu red. El botón de **búsqueda** escanea las redes cercanas y te las
  lista por intensidad de señal; tocar una rellena el nombre.
- La contraseña, vacía (red abierta) o de 8 a 63 caracteres.
- **IP** del equipo e **intensidad de la señal WiFi** (solo lectura, se refrescan solas).
- **mDNS**: el nombre con el que se accede desde la red (`inversor` → `http://inversor.local`).
  Solo letras, números y guiones (máximo 31, sin guion al principio ni al final).
- **Zona horaria**: un desplegable con las zonas más habituales (España y Europa central, Canarias,
  Portugal y Reino Unido, Europa oriental, UTC, México, Colombia y Perú, Argentina y Uruguay, Chile y
  Estados Unidos este, centro y Pacífico), cada una con sus reglas de cambio de hora de verano. Es
  importante que sea la correcta: de ella depende en qué momento empieza y termina cada día en el
  historial. **Un cambio de zona reinicia el equipo.** Al tocar el desplegable, la sección sube para
  que la lista se abra hacia abajo con sitio.

## Inversor

![Sección Inversor](img/config-inversor.png)

| Campo | Qué es |
|---|---|
| **IP Logger** | La dirección del stick WiFi del inversor. El botón de **localización** junto al campo la **busca automáticamente** (ver más abajo). |
| **Núm. Serie** | Número de serie del stick, en decimal (etiqueta del stick o app SolarmanPV). |
| **Inv. máx W** | Potencia pico de tu inversor; determina el fondo de escala de los indicadores de solar. |
| **Red máx W** | Potencia máxima de red contratada; fondo de escala del indicador de red. |
| **Cap. bat. Wh** | Capacidad total de tu batería en Wh, a mano. Sirve para estimar la autonomía. Solo se usa si no se está usando la del inversor (siguiente fila) o si el inversor no la informa. |
| **Usar la del inversor** | Si está marcada (por defecto), el equipo **lee del inversor la capacidad en Ah que configuró el instalador** (registro 204) y la usa en lugar de la manual. El texto de la casilla muestra lo leído («628 Ah»); mientras no se haya leído, o si el valor no es verosímil, se usa la capacidad manual. Se lee al arrancar y después cada unos 10 minutos. |
| **Tensión nom. V** | Tensión nominal de tu batería, para pasar los Ah del inversor a Wh (Wh = Ah × V). 51,2 V por defecto, que es lo habitual en las baterías de litio de 16 celdas; pon 48 si la tuya es de 48 V. Por ejemplo, 628 Ah a 51,2 V son unos 32.150 Wh. |
| **Permitir cambios en el inversor** | Sin marcar (por defecto), la pantalla [Control](06-control.md) es de solo consulta. Márcala y pulsa **Guardar** para poder cambiar desde ella el modo de trabajo, la batería y el horario del inversor, y aplicar perfiles. Solo se cambia desde la pantalla táctil. |
| **Pedir PIN** y **PIN Control** | Opcional. Si marcas la casilla y escribes 4 cifras, la pantalla Control pide ese PIN antes de **Aplicar** un cambio y antes de crear, cambiar o borrar perfiles. El campo nunca muestra el PIN guardado: para cambiarlo, escribe otro; para quitarlo, desmarca la casilla. Pulsa **Guardar**. |

Las últimas filas están al final de la sección: desliza el contenido hacia arriba para verlas.

![Configuración, Inversor: permitir cambios y PIN](img/config-inversor-pin.png)

**Búsqueda automática de la IP.** Escribe primero el número de serie y pulsa el botón de
localización: el equipo busca el stick en tu red, **verifica** que el dispositivo encontrado responde
con ese número de serie y rellena la IP. Si hay varios candidatos, te deja elegir. Es útil si tu
router cambia la IP del stick: además, el equipo **lo redescubre solo** cuando pierde la
comunicación durante un rato, y actualiza la IP guardada.

## Batería

![Sección Batería: tramo vigente y programación](img/config-bateria.png)

Muestra cómo está configurado **el propio inversor**: la batería, el modo de trabajo y la programación
horaria (*time of use*). Es **solo de consulta**: el modo, la batería y el horario se cambian en la pantalla [Control](06-control.md).

- Arriba, el **tramo vigente**: hasta qué nivel de batería se carga o descarga ahora (el **objetivo**),
  hasta qué hora y si se carga desde la red.
- La **línea temporal** resume el día. Cada columna es un tramo y su altura, el objetivo. Las **verdes**
  cargan desde la red; las **azules**, no. La línea blanca marca la hora actual.
- **Días activos**: en azul, los días en que se aplica la programación; hoy va rodeado de blanco. El
  inversor tiene un único programa de seis tramos para todos los días marcados.
- La **tabla** detalla cada tramo, con el vigente resaltado.

![Sección Batería: ajustes de la batería](img/config-bateria-detalle.png)

Más abajo están la **capacidad**, las intensidades máximas de **carga** y **descarga**, la **carga de red**,
los niveles de **apagado, batería baja y reinicio** y el **modo** (con el nombre que usa el inversor:
*Selling first*, *Zero export to load* o *Zero export to CT*), y el **límite de red**: la potencia máxima
que el inversor toma de la red entre la carga de la batería y la casa (*Grid Peak Shaving*), que se
cambia en la pestaña Modo de [Control](06-control.md).

El equipo lee esta configuración al arrancar, cada 10 minutos y al abrir la sección; mientras la tienes
abierta, la vuelve a leer **cada minuto** y justo después de **aplicar un cambio o un perfil** (desde
Control, la web, Telegram o Home Assistant), así que lo que ves se actualiza solo. El botón
**Actualizar**, arriba a la derecha, la lee en ese momento: la última línea dice «Leyendo del
inversor...» hasta que llega (unos segundos). Esa línea indica cuándo se leyó, en amarillo si hace
demasiado. Si aparece «Sin datos del inversor» de forma permanente, puede que tu modelo guarde estos
ajustes de otra manera: está comprobado en un **SUN-6K-SG05**.

Estos datos se usan también en la [estimación de la batería](02-panel-principal.md) del panel.

## Gráfica

![Sección Gráfica](img/config-grafica.png)

- **Autoescalado**: la escala vertical de la [gráfica](04-grafica.md) se adapta a los valores del
  día.
- **Máximo (kW)**: con el autoescalado desactivado, fija el máximo del eje.

## Telegram

![Sección Telegram](img/config-telegram.png)

Para recibir avisos y consultar datos desde el móvil (ver [Telegram](09-telegram.md)):

- **Bot Token** y **Chat ID**: los datos de tu bot y tu conversación.
- **Aviso bat.** y **Crítico**: los niveles de batería (en %) que disparan el aviso amarillo y el
  crítico. Por defecto, 25 % y 20 %.
- **Solar**, **Red**, **Logger**: qué tipos de aviso quieres recibir (inicio y fin de la producción
  solar, cortes de red y pérdida de comunicación con el inversor).
- **Informe diario**: si lo marcas, recibirás cada día a las 21:00 un resumen con los totales.
- **Probar**: envía un mensaje de prueba para comprobar que todo funciona.

## Pantalla

![Sección Pantalla](img/config-pantalla.png)

| Ajuste | Para qué sirve |
|---|---|
| **Brillo operación** | Brillo mientras usas la pantalla (10–100 %). |
| **Brillo diurno** | Brillo en reposo durante el día. |
| **Brillo reducido** | Brillo en reposo por la noche. |
| **Reducir con inactividad** y **Espera** | Tras ese tiempo sin tocar (de 10 a 180 segundos), la pantalla baja al brillo de reposo. |
| **Horario nocturno** | Franja horaria (con los dos extremos ajustables) en la que se usa el brillo reducido. |
| **Reloj en reposo** | Al entrar en reposo, muestra un reloj grande en lugar del panel (ver [Panel principal](02-panel-principal.md#reloj-en-reposo)). |

El brillo sube a *Brillo operación* en cuanto tocas la pantalla, aunque sea de noche.

## Tiempo

![Sección Tiempo](img/config-tiempo.png)

Icono y temperatura en la barra del panel y en el reloj en reposo, con la previsión al tocarlos (ver
[Tiempo](02-panel-principal.md#tiempo)). Los datos son de [Open-Meteo](https://open-meteo.com/), gratis y
sin registro.

| Ajuste | Para qué sirve |
|---|---|
| **Mostrar el tiempo** | Activa o desactiva el tiempo en la pantalla. |
| **Localidad** y **Buscar** | Escribe el nombre de tu pueblo o ciudad y pulsa **Buscar** (o la tecla ✓ del teclado). El equipo consulta el buscador de Open-Meteo y muestra hasta seis resultados con su provincia o región y su país; **toca el tuyo** para rellenar la latitud y la longitud (también marca *Mostrar el tiempo*). La localidad elegida queda indicada en verde. |
| **Latitud** y **Longitud** | Dónde consultar el tiempo, en grados con punto decimal (p. ej. 40.4168 y -3.7038). Las rellena la búsqueda, pero también se pueden escribir a mano; en ese caso la sección indica «Coordenadas escritas a mano». |
| **Placas kWp** | Potencia pico de tus placas, para estimar la producción del día. Con 0 no se estima. |

![Resultados de la búsqueda de localidad](img/config-tiempo-busqueda.png)

Pulsa **Guardar** para usar la localidad elegida. Si marcas *Mostrar el tiempo* sin localidad ni
coordenadas, se guarda igualmente pero un aviso te recuerda que faltan. Para buscar hace falta que el
equipo tenga conexión a Internet.

## Acceso web

![Sección Acceso web](img/config-acceso-web.png)

Aquí se define la **clave de la web de administración** (mínimo 8 caracteres). Es el **único sitio**
donde se puede cambiar: deliberadamente no se puede hacer desde la web, para que nadie que acceda a
tu red pueda bloquearte el acceso. Mientras no haya clave, la administración web y las
actualizaciones desde el navegador están **bloqueadas** (el resumen de la sección lo recuerda en
amarillo).

## Actualizaciones

![Sección Actualizaciones](img/config-actualizaciones.png)

Información del sistema y actualización del firmware **desde la propia pantalla**, sin ordenador:

- **Versión** instalada, **Placa** (de qué modelo es este equipo), **Modelo datos** (ver más abajo),
  tiempo **En marcha**, **RAM libre** (y el mayor bloque contiguo, que es lo que necesita la conexión
  cifrada con GitHub) y **Almacenam.** usado del historial.
- **Buscar** consulta GitHub. A su derecha se ve el estado («Consultando…», «Hay una versión nueva:
  v4.5.0», «Al día»…).
- Tras una consulta correcta aparece un **desplegable con las últimas versiones publicadas**, no solo
  la más nueva: puedes elegir cualquiera (cada una indica si es la **instalada** o una **anterior**). El
  botón **Instalar** cambia según la elegida («Instalar v4.5.0», «Volver a v4.4.1», «Reinstalar
  v4.4.2») y pide **confirmación** antes de empezar.

![Elegir la versión a instalar](img/config-actualizaciones-version.png)

Durante la instalación la pantalla muestra el avance y se congela el resto de la interfaz; al
terminar, el equipo **se reinicia solo**. Si algo falla (sin WiFi, sin memoria, versión
incompatible…), no se instala nada y el motivo aparece en esta misma sección.

**Modelo de datos.** Cada versión del firmware lleva un número que indica el formato en que guarda sus
datos (configuración, historial, copias de seguridad). Se puede **instalar una versión con el mismo
modelo o con uno superior** (la nueva se encarga de migrar lo guardado), pero **no una con un modelo
inferior** al instalado: no sabría leer lo que ya hay en el equipo. Por eso volver a una versión
anterior solo funciona mientras no haya cambiado el modelo de datos; si lo ha hecho, el equipo lo
rechaza antes de instalar nada. Esta protección vale también para la subida manual del fichero.

!!! note "Sin contraseña"
    En la pantalla no se pide la clave de administración: quien tiene el equipo delante ya puede
    cambiar cualquier ajuste (la clave web solo se define aquí). La web, en cambio, sí la exige.

## Datos

![Sección Datos](img/config-datos.png)

Permite **borrar todo el historial** guardado (medidas de 5 minutos, horarias y diarias). Es
irreversible, así que pide **dos confirmaciones seguidas**. Tu configuración no se toca.
