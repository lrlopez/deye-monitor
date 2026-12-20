# Control del inversor

La pantalla **Control**, entre [Configuración](07-configuracion.md) y el
[panel](02-panel-principal.md) (a un deslizamiento a la izquierda del panel), cambia desde el propio equipo algunos ajustes del inversor: el
**modo de trabajo**, los de la **batería** y el **horario** (*time of use*), y guarda **perfiles**: conjuntos
de ajustes con nombre que se aplican con dos toques. Nada se escribe sin que veas antes la lista exacta de
cambios, y nada se da por aplicado hasta que el equipo lo vuelve a leer del inversor.

![Pantalla Control, pestaña Perfiles](img/control-perfiles.png)

!!! warning "Antes de empezar"
    Estos ajustes los suele fijar el instalador. Un valor equivocado puede dejar la casa sin batería
    o verter a la red cuando tu contrato no lo permite. Si no sabes qué hace un ajuste, no lo cambies.

## Activar los cambios

Por defecto la pantalla es **de solo consulta**: muestra los valores, pero no deja tocarlos. Para
poder cambiarlos, marca **Permitir cambios en el inversor** en
[Configuración → Seguridad](07-configuracion.md#seguridad) y pulsa **Guardar**. Esta casilla solo se
puede cambiar desde la pantalla táctil.

![Pantalla Control en solo consulta](img/control-solo-consulta.png)

### PIN

Si quieres que no cualquiera ante la pantalla pueda cambiar el inversor, pon un **PIN de 4 cifras** en
[Configuración → Seguridad](07-configuracion.md#seguridad). Con PIN, la pantalla se sigue viendo, pero lo
pide antes de **Aplicar** un cambio y antes de crear, cambiar o borrar perfiles.

![Teclado del PIN](img/control-pin.png)

Tras acertarlo no se vuelve a pedir durante 5 minutos, salvo que salgas de la pantalla Control. Tras 5
intentos fallidos el teclado se bloquea 1 minuto, y el doble en cada bloqueo siguiente.

## Qué se puede cambiar

Arriba, cuatro pestañas: **Perfiles** (la que se abre al entrar, ver [Perfiles](#perfiles)) y tres
que agrupan los ajustes. A la derecha, cuándo se leyó el inversor por última vez:
el equipo lo vuelve a leer al entrar en la pantalla y después cada 10 minutos.

**Modo**

![Pantalla Control, pestaña Modo](img/control-modo.png)

| Ajuste | Qué hace |
|---|---|
| **Modo de trabajo** | *Selling first* vende a la red lo que sobra. *Zero export to load* no vierte a la red y solo alimenta la salida LOAD del inversor. *Zero export to CT* no vierte y sigue el consumo de toda la casa con la pinza CT. Son los nombres que usa el propio inversor. |
| **Prioridad del sol** | *Batería primero*: el sol carga antes la batería. *Cargas primero*: el sol alimenta antes la casa. |
| **Vender excedente solar** | Exporta a la red lo que sobra del sol. |
| **Venta máxima** | Tope de la potencia que se vende a la red, de 100 en 100 W. |
| **Limitar la importación** e **Importación máxima** | Es el *Grid Peak Shaving* del inversor: la casa y la carga de la batería juntas no toman de la red más de esos vatios (de 100 en 100 W, al menos 500 W si está activado). Si la casa pide más, el inversor reduce primero la carga de la batería desde la red y después tira de la batería. Útil para no pasar de la potencia contratada mientras se carga con la red. |

![Límite de importación cambiado, antes de revisar](img/control-limite-red.png)

![Revisión del límite de importación](img/control-limite-red-revision.png)

**Batería**

![Pantalla Control, pestaña Batería](img/control-bateria.png)

| Ajuste | Qué hace |
|---|---|
| **Carga máxima** y **Descarga máxima** | Corriente máxima de carga y de descarga de la batería, de 5 en 5 A, hasta 120 A. |
| **Apagado**, **Batería baja** y **Reinicio** | Niveles de batería en %: por debajo del de apagado el inversor deja de usarla, el de batería baja es el aviso y, tras un apagado, vuelve a usarla al llegar al de reinicio. Siempre debe cumplirse apagado < batería baja < reinicio. |
| **Cargar desde la red** | Permite cargar la batería con la red en los tramos del horario que lo tengan marcado. |
| **Corriente desde la red** | Corriente de carga cuando carga con la red. No puede superar la carga máxima. |
| **Cargar con la red bajo** | La red empieza a cargar la batería por debajo de este nivel. |

**Horario**

![Pantalla Control, pestaña Horario](img/control-horario.png)

El inversor tiene un único programa de **seis tramos** que se aplica en los días marcados. Cada tramo
empieza a una hora y dura hasta que empieza el siguiente; el último llega hasta el primero, cruzando
la medianoche.

| Ajuste | Qué hace |
|---|---|
| **Programación horaria** | Activa o desactiva el programa entero. Desactivado, el inversor no usa los tramos. |
| **Días** | Los días de la semana en que se aplica el programa (L, M, X, J, V, S, D). Pulsa cada uno para marcarlo o desmarcarlo. |
| **Barra de 24 h** | Resumen del día: cada tramo ocupa su franja, con la altura de su objetivo de batería, en **verde** si carga con la red (marcado en el tramo y activado en la pestaña Batería) y en **azul** si no. |
| **Tramos 1 a 6** | Hora de inicio, potencia, objetivo de batería y si carga con la red. Pulsa un tramo para editarlo. |

Al pulsar un tramo se abre su editor:

![Editor de un tramo](img/control-tramo.png)

- **Empieza**: de 5 en 5 minutos, entre el inicio del tramo anterior y el del siguiente (los tramos
  deben ir en orden). Arriba se indica cuándo acaba.
- **Potencia**: la potencia máxima del inversor en ese tramo, de 100 en 100 W.
- **Objetivo de batería**: en los tramos que cargan con la red, hasta dónde carga; en los demás, por
  debajo de qué nivel deja de descargar. No puede ser menor que el nivel de apagado.
- **Cargar desde la red**: el tramo carga la batería con la red. Solo tiene efecto si **Cargar desde
  la red** está activado en la pestaña Batería.

**Aceptar** pasa los valores al borrador; **Cancelar** los descarta. Como en las otras pestañas, nada
llega al inversor hasta que lo revises y lo apliques.

![Horario con cambios sin aplicar](img/control-horario-borrador.png)

## Cambiar un ajuste

Usa los botones **−** y **+** (mantén pulsado para avanzar deprisa), las listas desplegables o los
interruptores. Lo que cambias es un **borrador**: el inversor no se entera hasta que lo apliques.

Para saltar a un valor lejano, toca el **número** que hay entre **−** y **+** (tiene un recuadro cuando se
puede cambiar): se abre un selector con una rueda de valores, con los mismos pasos que los botones
(1 %, 5 A o 100 W). Gira la rueda hasta el valor que quieras y pulsa **Aceptar**. Si el inversor tiene
un valor fuera de esos pasos (por ejemplo 42 A), también aparece en la rueda, así que Aceptar sin
moverla no lo cambia. En el editor de un tramo funciona igual con la hora de inicio, la potencia y el
objetivo de batería.

![Selector de valor](img/control-selector.png)

![Borrador con dos cambios](img/control-borrador.png)

- Los ajustes cambiados se ven en **amarillo**, con el valor que tiene ahora el inversor debajo.
- El pie cuenta los cambios. **Descartar** vuelve a los valores del inversor.
- Si una combinación no es válida, el ajuste se marca en **rojo** con el motivo y no se puede revisar
  hasta corregirlo.

![Valor no válido](img/control-error.png)

## Revisar y aplicar

**Revisar** abre la lista exacta de lo que va a cambiar, con el valor actual y el nuevo. Si un cambio
tiene consecuencias que conviene saber (por ejemplo, activar la carga desde la red o pasar a
*Selling first*), aparece un aviso en amarillo encima.

![Revisión de los cambios](img/control-revision.png)

En el horario, la revisión enumera cada tramo que cambia («Tramo 2: empieza 04:00 > 05:00, objetivo
90 > 80 %») y avisa si un tramo cargará con la red, si la carga desde la red está desactivada en la
pestaña Batería (los tramos no cargarán), si un objetivo queda por debajo del nivel de batería baja o
si el programa queda activado sin ningún día marcado.

![Revisión de un cambio de horario](img/control-horario-revision.png)

Al pulsar **Aplicar**, el equipo lee el inversor en ese momento, escribe solo los ajustes que cambian
y los **vuelve a leer** para comprobar que se han guardado. Tarda unos segundos. Si mientras tanto
alguien cambió otro ajuste desde el panel del inversor, se respeta: solo se escriben los tuyos.

![Aplicando los cambios](img/control-aplicando.png)

El resultado puede ser:

- **Aplicado y verificado** (verde): el inversor tiene los valores nuevos.
- **Sin cambios**: el inversor ya los tenía; no se escribe nada.
- **Aplicado en parte** (amarillo): al releer, algún ajuste no coincide. Puedes **reintentar** o
  **deshacer**.
- **No aplicado** (rojo): el datalogger no respondió o el cambio no era válido. No se ha cambiado nada,
  salvo que el mensaje diga que se envió pero no se pudo comprobar: en ese caso, revisa los valores
  en unos minutos.

![Aplicado y verificado](img/control-aplicado.png)

![Aplicado en parte](img/control-en-parte.png)

Si el datalogger tarda en contestar, puedes cerrar el aviso: el cambio se aplicará en cuanto conteste
y el resultado aparecerá igualmente. Entre dos cambios hay que esperar unos segundos.

## Perfiles

Un perfil es una «foto» con nombre de los ajustes del inversor, por ejemplo **Invierno** y **Verano**,
para pasar de uno a otro sin repasar cada ajuste. Se guardan en el propio equipo (hasta 8) y no se
pierden al reiniciarlo, al actualizar el firmware ni al borrar el historial.

![Pestaña Perfiles](img/control-perfiles.png)

Cada tarjeta muestra el nombre y un resumen de lo que guarda. El perfil cuyos ajustes tiene ahora el
inversor se marca en **verde** con ✓. Arriba se indica el último perfil aplicado y, en amarillo, si el
inversor ya no tiene sus ajustes porque alguien los cambió después (desde el panel, desde la app o
desde las otras pestañas). Nunca se vuelve a aplicar solo.

**Crear un perfil.** Deja el inversor como quieras (desde las otras pestañas o desde el propio
inversor), pulsa **Nuevo perfil**, escribe un nombre y elige qué grupos guarda:

![Nuevo perfil](img/control-perfil-nuevo.png)

- **Modo**, **Batería** y **Horario** son las tres pestañas. Un perfil solo cambia los grupos marcados
  y deja el resto como esté: así, un perfil **Noche barata** con solo el horario no toca el modo ni la
  batería. El límite de importación va en el grupo **Modo**. Los perfiles creados con la versión 4.9.0 o
  anteriores no lo guardaban: siguen funcionando y no lo cambian; para incluirlo, usa **Guardar los
  ajustes actuales** en su menú.

**Aplicar un perfil.** Toca su tarjeta. Se abre la misma revisión que en un cambio a mano, con solo lo
que cambia respecto al inversor y los avisos que correspondan; nada se escribe hasta pulsar
**Aplicar**. Si el inversor ya tiene esos ajustes, lo dice y no escribe nada.

![Revisión de un perfil](img/control-perfil-revision.png)

Si tienes cambios sin aplicar en las otras pestañas, aplícalos o descártalos antes de usar un perfil.
Para aplicar perfiles hace falta **Permitir cambios en el inversor**; sin ello, se pueden crear,
cambiar y borrar, pero no aplicar.

**Cambiar o borrar un perfil.** El botón del lápiz de cada tarjeta abre su menú:

![Menú de un perfil](img/control-perfil-menu.png)

- **Nombre y grupos**: cambia el nombre o los grupos que aplica (los valores guardados no cambian).
- **Guardar los ajustes actuales**: sustituye los valores del perfil por los que tiene ahora el
  inversor. Es la forma de corregir un perfil: ajusta el inversor y vuelve a guardarlo.
- **Borrar**: pide confirmación. El inversor no cambia.

Si un perfil se creó con otro datalogger, la revisión lo avisa. Un perfil que no se puede leer aparece
como **Perfil dañado**: bórralo y vuelve a crearlo. Los perfiles van incluidos en la
[copia de seguridad de la configuración](11-datos-y-copias.md#copia-de-seguridad-de-la-configuracion).

## Deshacer

Tras aplicar, el pie ofrece **Deshacer**, que prepara los valores de antes y abre la misma revisión.
Solo recuerda el último cambio y lo olvida al reiniciar el equipo.

## Control remoto

Los **perfiles** también se pueden aplicar sin estar delante de la pantalla, desde la
[web](08-interfaz-web.md#control-del-inversor), desde [Telegram](09-telegram.md#perfiles-del-inversor) y,
si lo permites, desde [Home Assistant](10-home-assistant-mqtt.md#perfil-del-inversor). Los cambios
sueltos (un solo ajuste) siguen siendo solo de la pantalla.

Valen las mismas reglas que aquí: hace falta **Permitir cambios en el inversor**, se ve la lista de
cambios antes de aplicar, no se aplica si hay otro cambio en curso y el resultado solo cuenta tras releer
el inversor. El **PIN** de la pantalla no se pide en remoto: cada vía tiene su propia barrera (la clave de
administración en la web, el código de confirmación en Telegram y una casilla aparte para Home Assistant).
