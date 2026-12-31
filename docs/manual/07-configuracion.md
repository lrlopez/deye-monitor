# Configuración

La primera pantalla (en el extremo izquierdo, dos a la izquierda del panel) reúne todos los ajustes del equipo. Desde aquí se puede
configurar todo sin ordenador.

## El menú

La pantalla se presenta como un **menú de nueve tarjetas** en tres filas, agrupadas por para qué sirven:

| Fila | Tarjetas |
|---|---|
| Conectar el equipo | **WiFi y red**, **Inversor**, **Mi instalación** |
| Lo que se ve y avisa | **Pantalla** (con la gráfica), **Tiempo**, **Avisos** (Telegram y Home Assistant) |
| Mantenerlo | **Seguridad**, **Sistema** (versión, actualizaciones, reiniciar y borrar el historial), **Batería del inversor** |

Cada tarjeta lleva un resumen que contesta a «¿está bien?»: el nombre de la red WiFi, «Conectado, hace
5 s» o «Sin respuesta» en rojo para el inversor, «Telegram activo, 4 avisos», «Sin clave web» en
amarillo, «Hay una versión nueva» en verde… Si una sección tiene un campo mal escrito, su tarjeta
muestra «Revisar» en rojo. Toca una para abrir solo esa sección; el **título de la barra superior**,
junto a la casa («‹ Inversor»), vuelve al menú.

![Menú de configuración](img/config-menu.png)

La barra superior queda **siempre fija**: si una sección no cabe en la pantalla, se desliza solo su
contenido (con el dedo, arriba y abajo). Al escribir en un campo, el contenido sube solo para que el
teclado no lo tape.

**Ayuda en la propia pantalla.** Bajo los ajustes menos obvios (la tensión nominal de la batería, el
horario nocturno, los kWp de las placas, el PIN…) hay una línea gris que explica para qué sirven.

**Valores con rueda.** Los brillos, la espera, los umbrales de Telegram y el máximo de la gráfica se
pueden ajustar con su deslizador o **tocando el número**: se abre la misma rueda que en
[Control](06-control.md), más precisa con el dedo. Las horas del horario nocturno se eligen igual.

![Selector de rueda al tocar un valor](img/config-selector.png)

## Guardar y descartar

Los cambios no se aplican hasta que los guardas, y **se ven siempre**:

- La tarjeta de cada sección con cambios sin guardar lleva un **punto ámbar** en la esquina.
- Abajo aparece una barra con **Descartar**, las secciones con cambios («Sin guardar: Pantalla,
  Tiempo») y **Guardar**. Sin cambios, la barra no está y el menú ocupa toda la pantalla.
- **Guardar** guarda **todos** los cambios, de cualquier sección, no solo la que tienes abierta.
- **Descartar** vuelve a los valores guardados, sin reiniciar (pide confirmación).

![Cambios sin guardar en Pantalla](img/config-cambios.png)

!!! note "¿Cuándo reinicia el equipo al guardar?"
    Solo cuando cambias algo que se aplica al arrancar: la **WiFi**, la **IP o el número de serie del
    inversor**, el **nombre en red** o la **zona horaria**. Entonces el botón lo dice: **Guardar y
    reiniciar**, en ámbar. El brillo, los avisos, la gráfica, el reloj y el resto de ajustes se
    aplican al instante, sin reiniciar.

![Guardar y reiniciar](img/config-guardar-reiniciar.png)

Si sales de Configuración (deslizando o con la casa) con cambios sin guardar, un aviso te lo recuerda y
te deja **Volver**, **Descartar** o **Guardar**.

![Aviso al salir con cambios sin guardar](img/config-salir.png)

## Validación inmediata

Cada campo se comprueba **mientras escribes**. Si un dato no es válido, el campo se rodea de rojo y un
aviso te explica el motivo (puerto fuera de rango, PIN incompleto, clave demasiado corta…). Además, solo se pueden teclear los caracteres que tienen sentido
(por ejemplo, dígitos en un puerto). **Guardar** se niega mientras haya un campo inválido y te
lleva a la sección con el error.

![Aviso de un campo no válido](img/config-validacion.png)

## WiFi y red

![Sección WiFi y red](img/config-wifi.png)

Reúne todo lo relativo a la conexión del equipo:

- **La red WiFi**, con el estado de la conexión y la señal. Toca la tarjeta para cambiarla: sale la
  lista de redes cercanas, tocas la tuya, escribes la contraseña y el equipo **se conecta en el
  momento** para comprobarla. Si no es correcta, te lo dice. Con **Cancelar** vuelve a la de antes.

  ![Elegir la red WiFi](img/config-wifi-elegir.png)

  La red nueva no se conserva hasta que pulses **Guardar y reiniciar**.

  ![Red nueva, sin guardar todavía](img/config-wifi-nueva.png)
- **IP del equipo** (solo lectura).
- **Nombre en red** (mDNS): el nombre con el que se accede desde la red (`inversor` → `http://inversor.local`).
  Solo letras, números y guiones (máximo 31, sin guion al principio ni al final).
- **Zona horaria**: un desplegable con las zonas más habituales (España y Europa central, Canarias,
  Portugal y Reino Unido, Europa oriental, UTC, México, Colombia y Perú, Argentina y Uruguay, Chile y
  Estados Unidos este, centro y Pacífico), cada una con sus reglas de cambio de hora de verano. Es
  importante que sea la correcta: de ella depende en qué momento empieza y termina cada día en el
  historial. Al tocar el desplegable, la sección sube para que la lista se abra hacia abajo con sitio.

## Inversor

![Sección Inversor](img/config-inversor.png)

La tarjeta muestra la dirección y el número de serie del stick WiFi del inversor y si el equipo recibe
datos: «Conectado, hace 5 s» en verde o «Sin respuesta» en rojo, con el tiempo desde la última lectura.

Tócala para cambiarlo. El equipo **busca el stick en tu red**, averigua su número de serie y comprueba
con una lectura que responde; **Usar este** lo elige y **Guardar y reiniciar** lo aplica. Si hay varios,
te deja elegir. Si no aparece, **Escribir los datos** te pide el número de serie (está en la etiqueta del
stick y en la aplicación SolarmanPV) y la dirección IP.

![Buscar el inversor](img/config-inversor-elegir.png)

Si tu router cambia la IP del stick, el equipo **lo redescubre solo** cuando pierde la comunicación
durante un rato, y actualiza la IP guardada.

## Mi instalación

![Sección Mi instalación](img/config-instalacion.png)

Cómo es tu instalación, para las escalas del panel y la estimación de la batería:

| Campo | Qué es |
|---|---|
| **Inversor (W)** | Potencia pico de tu inversor; determina el fondo de escala de los indicadores de solar. |
| **Red (W)** | Potencia máxima de red contratada; fondo de escala del indicador de red. |
| **Capacidad (Wh)** | Capacidad total de tu batería en Wh, a mano. Sirve para estimar la autonomía. Solo se usa si no se está usando la del inversor (siguiente fila) o si el inversor no la informa. |
| **Usar la del inversor** | Si está marcada (por defecto), el equipo **lee del inversor la capacidad en Ah que configuró el instalador** (registro 204) y la usa en lugar de la manual. El texto de la casilla muestra lo leído («628 Ah»); mientras no se haya leído, o si el valor no es verosímil, se usa la capacidad manual. Se lee al arrancar y después cada unos 10 minutos. |
| **Tensión nom. (V)** | Tensión nominal de tu batería, para pasar los Ah del inversor a Wh (Wh = Ah × V). 51,2 V por defecto, que es lo habitual en las baterías de litio de 16 celdas; pon 48 si la tuya es de 48 V. Por ejemplo, 628 Ah a 51,2 V son unos 32.150 Wh. |

## Pantalla

![Sección Pantalla](img/config-pantalla.png)

| Ajuste | Para qué sirve |
|---|---|
| **Al tocarla** | Brillo mientras usas la pantalla (10–100 %). |
| **En reposo** | Brillo en reposo durante el día. |
| **Reducido** | Brillo en reposo por la noche (o tras la espera). |
| **Reducir el brillo si no se toca** y **Espera** | Tras ese tiempo sin tocar (de 10 a 180 segundos), la pantalla baja al brillo de reposo. |
| **Horario nocturno** y **De noche** | Franja horaria en la que se usa el brillo reducido. Toca cada hora para elegirla con la rueda, o mueve los extremos del deslizador. |
| **Reloj grande en reposo** | Al entrar en reposo, muestra un reloj grande en lugar del panel (ver [Panel principal](02-panel-principal.md#reloj-en-reposo)). |
| **Gráfica: Escala automática** | La escala vertical de la [gráfica](04-grafica.md) se adapta a los valores del día. |
| **Gráfica: Máximo** | Con la escala automática desactivada, fija el máximo del eje (en kW). |

El brillo sube al de **Al tocarla** en cuanto tocas la pantalla, aunque sea de noche.

## Tiempo

![Sección Tiempo](img/config-tiempo.png)

Icono y temperatura en la barra del panel y en el reloj en reposo, con la previsión al tocarlos (ver
[Tiempo](02-panel-principal.md#tiempo)). Los datos son de [Open-Meteo](https://open-meteo.com/), gratis y
sin registro.

| Ajuste | Para qué sirve |
|---|---|
| **Mostrar el tiempo** | Activa o desactiva el tiempo en la pantalla. |
| **Localidad** y **Buscar** | Escribe el nombre de tu pueblo o ciudad y pulsa **Buscar** (o la tecla ✓ del teclado). El equipo consulta el buscador de Open-Meteo y muestra hasta seis resultados con su provincia o región y su país; **toca el tuyo** para rellenar la latitud y la longitud (también marca *Mostrar el tiempo*). La localidad elegida se ve en el propio campo y debajo, en verde; para cambiarla, toca el campo y escribe otra. |
| **Latitud** y **Longitud** | Dónde consultar el tiempo, en grados con punto decimal (p. ej. 40.4168 y -3.7038). Las rellena la búsqueda, pero también se pueden escribir a mano; en ese caso la sección indica «Coordenadas escritas a mano». |
| **Placas kWp** | Potencia pico de tus placas, para estimar la producción del día. Con 0 no se estima. |
| **Inclinación** | Grados de inclinación de las placas: 0 si están tumbadas, 90 si están en vertical. Si no lo sabes, deja 30, lo habitual en un tejado. |
| **Orientación** | Hacia dónde miran las placas. Si están repartidas en dos orientaciones, elige la que más placas tenga: la estimación será menos precisa. |

![Potencia, inclinación y orientación de las placas](img/config-tiempo-placas.png)

![Resultados de la búsqueda de localidad](img/config-tiempo-busqueda.png)

Pulsa **Guardar** para usar la localidad elegida. Si marcas *Mostrar el tiempo* sin localidad ni
coordenadas, se guarda igualmente pero un aviso te recuerda que faltan. Para buscar hace falta que el
equipo tenga conexión a Internet.

## Avisos

![Sección Avisos](img/config-avisos.png)

**Telegram**, para recibir avisos y consultar datos desde el móvil (ver [Telegram](09-telegram.md)):

- **Token del bot** y **Chat ID**: los datos de tu bot y tu conversación.
- **Aviso batería** y **Crítico**: los niveles de batería (en %) que disparan el aviso amarillo y el
  crítico. Por defecto, 25 % y 20 %.
- **Solar**, **Red**, **Logger**: qué otros avisos quieres recibir (inicio y fin de la producción
  solar, cortes de red y pérdida de comunicación con el inversor). Los de batería llegan siempre.
- **Informe diario**: si lo marcas, recibirás cada día a las 21:00 un resumen con los totales.
- **Probar**: envía un mensaje de prueba para comprobar que todo funciona.

**Home Assistant (MQTT)**, lo mismo que en la [web](08-interfaz-web.md) (ver
[Home Assistant](10-home-assistant-mqtt.md)):

- **Publicar los datos por MQTT** lo activa.
- **Servidor**, **Puerto** (1883 por defecto), **Usuario** y **Contraseña** del broker. La contraseña
  nunca se muestra: déjala vacía para conservar la guardada.
- **Prefijo** de los temas propios (`deye` por defecto).
- **Home Assistant puede cambiar el perfil del inversor**: permite elegir el perfil desde Home
  Assistant (apagado por defecto).

## Seguridad

![Sección Seguridad](img/config-seguridad.png)

**Acceso web.** Aquí se define la **clave de la web de administración** (mínimo 8 caracteres; el
usuario es `admin`). Es el **único sitio** donde se puede cambiar: deliberadamente no se puede hacer
desde la web, para que nadie que acceda a tu red pueda bloquearte el acceso. Mientras no haya clave, la
administración web y las actualizaciones desde el navegador están **bloqueadas** (la tarjeta del menú lo
recuerda en amarillo).

**Pantalla Control.**

- **Permitir cambios en el inversor**: sin marcar (por defecto), la pantalla [Control](06-control.md)
  es de solo consulta. Márcala y pulsa **Guardar** para poder cambiar desde ella el modo de trabajo,
  la batería y el horario del inversor, y aplicar perfiles. Solo se cambia desde la pantalla táctil.
- **Pedir PIN** y **PIN**: opcional. Si marcas la casilla y escribes 4 cifras, la pantalla Control
  pide ese PIN antes de **Aplicar** un cambio y antes de crear, cambiar o borrar perfiles. El campo
  nunca muestra el PIN guardado: para cambiarlo, escribe otro; para quitarlo, desmarca la casilla.
  Pulsa **Guardar**.

## Sistema

![Sección Sistema](img/config-sistema.png)

Información del equipo, actualización del firmware **desde la propia pantalla** y mantenimiento:

- **Buscar** consulta GitHub. A su derecha se ve el estado («Consultando…», «Hay una versión nueva:
  v4.5.0», «Al día»…).
- Tras una consulta correcta aparece un **desplegable con las últimas versiones publicadas**, no solo
  la más nueva: puedes elegir cualquiera (cada una indica si es la **instalada** o una **anterior**). El
  botón **Instalar** cambia según la elegida («Instalar v4.5.0», «Volver a v4.4.1», «Reinstalar
  v4.4.2») y pide **confirmación** antes de empezar.
- **Equipo**: **Versión** instalada, **Placa** (de qué modelo es este equipo), **Modelo datos** (ver
  más abajo), tiempo **En marcha**, **RAM libre** (y el mayor bloque contiguo, que es lo que necesita la
  conexión cifrada con GitHub), **Almacenam.** usado del historial y **Sonda interior**: lo que mide la
  [sonda de temperatura y humedad](02-panel-principal.md#sonda-interior), o «No detectada» si no hay.
- **Reiniciar el equipo** (pide confirmación y avisa si hay cambios sin guardar).
- **Borrar todo el historial** guardado (medidas de 5 minutos, horarias y diarias). Es irreversible,
  así que pide **dos confirmaciones seguidas**. Tu configuración no se toca.

![Elegir la versión a instalar](img/config-actualizaciones-version.png)

Durante la instalación la pantalla muestra una barra con el avance y el resto de la interfaz queda parado; al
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

## Batería del inversor

![Sección Batería del inversor: tramo vigente y programación](img/config-bateria.png)

Muestra cómo está configurado **el propio inversor**: la batería, el modo de trabajo y la programación
horaria (*time of use*). Es **solo de consulta**: el botón **Cambiar en Control** lleva a la pantalla
[Control](06-control.md), donde se cambian el modo, la batería y el horario.

- Arriba, el **tramo vigente**: hasta qué nivel de batería se carga o descarga ahora (el **objetivo**),
  hasta qué hora y si se carga desde la red.
- La **línea temporal** resume el día. Cada columna es un tramo y su altura, el objetivo. Las **verdes**
  cargan desde la red; las **azules**, no. La línea blanca marca la hora actual.
- **Días activos**: en azul, los días en que se aplica la programación; hoy va rodeado de blanco. El
  inversor tiene un único programa de seis tramos para todos los días marcados.
- La **tabla** detalla cada tramo, con el vigente resaltado.

![Sección Batería del inversor: ajustes de la batería](img/config-bateria-detalle.png)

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
