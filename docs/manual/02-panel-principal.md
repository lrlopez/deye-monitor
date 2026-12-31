# Panel principal

Es la pantalla con la que arranca el equipo, la tercera empezando por la izquierda: todo lo que está pasando **ahora mismo** en tu instalación, actualizado cada
cinco segundos.

![Panel principal](img/pantalla-dashboard.png)

## Barra superior

- A la izquierda, el **icono de WiFi** (verde, naranja o rojo según la señal; gris si no hay
  conexión) y la **fecha y hora** del equipo, sincronizadas por internet.
- En el centro, la **hora de la última lectura** del inversor y su frescura (ver
  [Datos obsoletos](#datos-obsoletos)).
- Si activas el [tiempo](#tiempo), su **icono y la temperatura** delante del autoconsumo. Para
  dejarles sitio, la hora de la última lectura pierde los segundos.
- A la derecha, el **autoconsumo instantáneo**: qué parte de lo que produces en este momento se
  consume en casa en lugar de exportarse. Es verde a partir del 80 %, amarillo del 50 al 80 % y rojo
  por debajo; si no hay producción, indica «Sin producción».
- El **icono de la esquina derecha** cambia entre las dos vistas del panel (tarjetas y flujo).

## Las cuatro tarjetas

| Tarjeta | Qué muestra |
|---|---|
| **Solar** | La potencia que producen tus paneles en vatios y el reparto entre las dos entradas (PV1 y PV2). |
| **Red** | La potencia que intercambias con la red. **Positivo: importas** (compras energía); **negativo: exportas** (viertes el excedente). La leyenda lo dice con palabras: *Importando*, *Exportando* o *Reposo*. |
| **Batería** | El nivel de carga (SOC, en %), la potencia con la que se carga o descarga y el estado (*Cargando*, *Descargando* o *Reposo*). Si la batería se mueve con rapidez, una flecha arriba o abajo indica si la potencia sube o baja. Debajo, una **estimación**: «Quedan 5h20» al descargar, «Llena en 2h10» al cargar o «Al 90% en 1h30» si se carga desde la red hasta un objetivo menor. |
| **Carga** | Lo que consume tu casa en este momento. |

!!! note "Cómo se calcula la estimación de la batería"
    Usa la capacidad que indicaste en **Configuración → Mi instalación** y la potencia **media de los
    últimos minutos** (así un pico puntual, como arrancar un horno, no la hace oscilar). Los límites
    salen de la [configuración del inversor](07-configuracion.md#bateria-del-inversor):

    - Al **descargar** cuenta hasta el objetivo del tramo horario vigente, que es donde el inversor deja
      de usar la batería. Si ya está por debajo, o no hay programación, cuenta hasta el nivel de apagado.
    - Al **cargar** cuenta hasta el objetivo del tramo si este carga desde la red; si no, hasta el 100 %.

    Mientras no se haya leído esa configuración se usa un mínimo del 10 %. Si la batería está en reposo
    o la estimación pasa de 48 horas, no se muestra.

## Vista de flujo de energía

Al tocar el icono de la esquina superior derecha, las tarjetas se sustituyen por un **esquema de
flujo**: Solar, Red y Batería alrededor de «Casa», con puntos que se desplazan para mostrar hacia
dónde va la energía y a qué intensidad (tres velocidades). Solo se anima cuando fluyen más de 50 W.
Bajo la batería aparece el mismo tiempo estimado que en las tarjetas: **Llena en …** (o **Al 80 %
en …** si el objetivo de carga es menor) en verde mientras carga y **Quedan …** en rojo mientras
descarga; si no hay estimación, no se muestra nada.

También se ven los **totales de hoy**, que se actualizan cada minuto:

- En **Solar**, la energía producida. Si tienes activado el [tiempo](#tiempo) con la potencia de tus
  placas, se compara con la prevista para todo el día: «9.8 de ~19 kWh» (la previsión es orientativa).
- Bajo **Red**, la energía importada y la exportada.
- Bajo la **casa**, la energía consumida.

La vista elegida se recuerda aunque reinicies.

![Vista de flujo de energía](img/pantalla-flujo.png)

## Datos obsoletos

Si el equipo deja de recibir lecturas del inversor, no se queda mostrando valores viejos como si
fueran actuales:

- Pasados **10 segundos**, la hora de la última lectura se pone en ámbar.
- Pasados **30 segundos**, los valores se **atenúan**, desaparece la estimación de la batería y sale un
  aviso fijo con el tiempo transcurrido («Sin datos hace 1 min»).
- Con la WiFi caída, el aviso lo indica con claridad para que sepas dónde buscar el problema.

Cuando vuelve a llegar un dato, todo recupera su aspecto normal.

![Aviso de datos obsoletos](img/pantalla-datos-obsoletos.png)

## Tiempo {#tiempo}

Opcionalmente, la barra superior muestra el **tiempo actual**: un icono en color (sol, nubes, lluvia,
niebla, nieve o tormenta; de noche, con luna) y la temperatura. Se activa en
**Configuración → Tiempo → Mostrar el tiempo**, buscando tu localidad por su nombre (o escribiendo la
latitud y la longitud de tu casa); también desde la [web de administración](08-interfaz-web.md).

![Tiempo en la barra superior](img/pantalla-tiempo.png)

Al tocar el icono se abre la **previsión de hoy y mañana**: máxima y mínima, probabilidad de lluvia y,
si indicaste la potencia de tus placas (kWp), la **producción solar estimada** del día a partir de la
radiación prevista sobre las placas, según su inclinación y orientación (en otro caso, la radiación en kWh/m²). Un toque en cualquier punto la cierra.

![Previsión de hoy y mañana](img/pantalla-prevision.png)

Los datos son de [Open-Meteo](https://open-meteo.com/) (gratis y sin registro) y se actualizan cada
30 minutos. La estimación de producción es orientativa: supone un 80 % de rendimiento y no tiene en
cuenta las sombras ni la producción que recorte el inversor. Si el equipo pasa más de 3 horas sin poder consultarlos, o
mientras se muestra el aviso de datos obsoletos, el tiempo se oculta.

## Temperatura y humedad interiores {#sonda-interior}

Si conectas una [sonda SHT40](14-instalacion-del-firmware.md#sonda-interior) (opcional), el equipo la
detecta solo, sin ningún ajuste, y muestra la **temperatura y la humedad** de la habitación:

- En el **reloj en reposo**, junto a la fecha.
- En el panel de **previsión del tiempo**, bajo los dos días.
- En la **barra superior**, con una casa gris, si no has activado el [tiempo](#tiempo) (que ocupa ese
  sitio). Si no hay hueco para todo, se muestra solo la temperatura.

También aparece en la [web](08-interfaz-web.md#panel), en el comando `/estado` de
[Telegram](09-telegram.md) y en [Home Assistant](10-home-assistant-mqtt.md). Se mide cada 10 segundos; si
la sonda deja de responder durante un minuto, el dato desaparece.

![Reloj en reposo con la sonda interior](img/pantalla-reloj-interior.png)

## Reloj en reposo

Si no tocas la pantalla durante un rato (el mismo tiempo de inactividad que reduce el brillo, ver
[Pantalla](07-configuracion.md#pantalla)), el panel se sustituye por un **reloj grande** con la
fecha y tres cifras clave: producción solar, consumo y nivel de batería. Un toque en cualquier punto
lo retira y vuelve a donde estabas. Se puede desactivar en **Configuración → Pantalla → Reloj en
reposo**. No aparece mientras el equipo no sepa la hora, que toma de internet al conectarse.

![Reloj en reposo](img/pantalla-reloj.png)

Con el [tiempo](#tiempo) activado, el reloj muestra también el icono y la temperatura en grande,
entre la fecha y las cifras.

![Reloj en reposo con el tiempo](img/pantalla-reloj-tiempo.png)

## Alertas sobre la pantalla

Los avisos importantes (batería baja, producción solar que empieza o termina, corte de red,
inversor sin comunicación, poca memoria libre, inversor demasiado caliente) aparecen como una
**franja de color** sobre cualquier pantalla durante unos segundos, con el mismo contenido que las
notificaciones de [Telegram](09-telegram.md).
