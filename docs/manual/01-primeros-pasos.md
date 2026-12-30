# Primeros pasos

Este capítulo recorre lo que ocurre desde que enciendes el equipo por primera vez hasta que ves
tus datos en pantalla, y explica cómo moverte entre las pantallas.

## Qué necesitas antes de empezar

Solo necesitas **la contraseña de tu red WiFi**. Tiene que ser una red de 2,4 GHz, la misma a la que
está conectado el stick WiFi del inversor.

El inversor lo busca el propio equipo. Por si no lo encontrara, conviene tener localizado el **número
de serie del stick**, que está en su etiqueta y en la aplicación SolarmanPV (*Dispositivo → S/N*). Es
un número de unas diez cifras.

## Pantalla de arranque

Al encenderse, el equipo muestra una pantalla de arranque con el avance de cada paso: almacenamiento,
histórico, caché, hora (NTP), WiFi, servidor web y Telegram. Tarda unos segundos; cuando termina,
pasa sola al panel principal. Si algún paso no puede completarse (por ejemplo, la WiFi todavía no
está configurada), lo marca con un aviso pero el equipo sigue arrancando.

## Asistente de primer arranque

Si el equipo **no tiene ninguna WiFi guardada**, tras la pantalla de arranque aparece un asistente
a pantalla completa que te guía en cuatro pasos. Puedes salir en cualquier momento con **Omitir**
(arriba a la derecha): te pedirá confirmación y, si lo omites, no volverá a aparecer; todo lo que
hace el asistente se puede hacer más tarde desde [Configuración](07-configuracion.md).

![Bienvenida del asistente](img/asistente-0.png)

**Bienvenida.** Pulsa **Empezar**. Mientras la lees, el equipo ya está buscando las redes cercanas.

### Paso 1 — Red WiFi

![Lista de redes](img/asistente-wifi.png)

Aparecen las redes que ve el equipo, **ordenadas por intensidad de señal** (verde: buena, amarillo:
justa, rojo: débil). **Toca la tuya** y escribe su contraseña:

![Contraseña de la red](img/asistente-clave.png)

El teclado tiene los números siempre a la vista, y **Mostrar la contraseña** te permite comprobar lo
que has escrito. Si tu red es abierta, no se pide nada.

Al pulsar **Conectar**, el equipo **se conecta en ese momento**. Si la contraseña no es correcta te lo
dice y puedes corregirla sin volver a escribirla entera; si todo va bien, pasa solo al paso siguiente.

![Contraseña incorrecta](img/asistente-clave-mal.png)

Si tu red no aparece, pulsa **Buscar otra vez**. Si está oculta, elige **Otra red (oculta)**, al final
de la lista, y escribe su nombre.

### Paso 2 — Inversor

El equipo busca el stick WiFi del inversor en tu red. Puede tardar hasta un minuto.

![Buscando el inversor](img/asistente-buscando.png)

Cuando lo encuentra, averigua también su **número de serie** y hace una lectura de prueba: si ves la
carga de tu batería y la potencia de tus placas, es el tuyo. Pulsa **Siguiente**.

![Inversor encontrado](img/asistente-inversor.png)

Si encuentra varios, toca el tuyo:

![Elegir entre varios inversores](img/asistente-varios.png)

Si no encuentra ninguno, comprueba que el stick está encendido y conectado a la misma red, y pulsa
**Buscar otra vez**. También puedes pulsar **Escribir los datos**: te pedirá primero el número de serie
y después la dirección IP, que verás en la lista de dispositivos de tu router, y los probará.

![No se ha encontrado el inversor](img/asistente-nada.png)

![Número de serie a mano](img/asistente-serie.png)

Con **Dejar para luego** sigues sin inversor; lo puedes añadir en **Configuración → Inversor**.

### Paso 3 — Clave de administración

![Paso de la clave web](img/asistente-web.png)

Pulsa **Crear clave** para definir la **clave de la web de administración** (mínimo 8 caracteres). Con
ella podrás entrar en la página de administración y actualizar el firmware desde el navegador. Es
opcional, pero **sin clave esas páginas quedan bloqueadas** (ver [Interfaz web](08-interfaz-web.md)).
Se puede definir más tarde en **Configuración → Seguridad**.

### Paso 4 — Resumen

![Resumen del asistente](img/asistente-resumen.png)

Revisa los datos y pulsa **Guardar y reiniciar**. El equipo guarda la configuración, se reinicia y
arranca ya conectado a tu red y leyendo tu inversor. Hasta ese momento no se guarda nada.

## Moverse por las pantallas

El equipo tiene **seis pantallas** dispuestas en horizontal. Se pasa de una a otra **deslizando el
dedo** a izquierda o derecha. El equipo arranca en el **panel**, que es la tercera: a su izquierda
quedan las pantallas para cambiar cosas y a su derecha, las de consulta.

```
Configuración ←→ Control ←→ Panel ←→ Gráfica ←→ Estadísticas ←→ Perfil de energía
```

- Los **puntos** del borde inferior indican en cuál estás. **Se pueden tocar** para saltar
  directamente a esa pantalla.
- El botón de la **casa**, en la esquina superior izquierda de todas las pantallas salvo el panel,
  te devuelve al panel principal. El equipo te lo recuerda con un aviso la primera vez que
  cambias de pantalla (y te avisa también de que la barra superior del panel cambia la vista).
  Cada pista se muestra una sola vez.
- Los **avisos temporales** (confirmaciones, errores de un campo) aparecen en una franja sobre la
  pantalla y desaparecen solos.

## Acceder desde el navegador

Una vez conectado, el equipo es también una pequeña web. Escribe en cualquier navegador de tu red:

- `http://inversor.local` (el nombre `inversor` se puede cambiar en Configuración → WiFi y red), o
- `http://` seguido de la IP del equipo, que puedes ver en **Configuración → WiFi y red**.

Más detalles en [Interfaz web](08-interfaz-web.md).
