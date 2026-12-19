#!/bin/sh
# Genera las fuentes de iconos del tiempo (src/fonts/lv_font_wx_<N>.c): iconos de Font Awesome 5 Free
# Solid (licencia SIL OFL 1.1) y el signo «°» de Montserrat. El resto de caracteres (cifras, letras)
# caen en la Montserrat del mismo tamaño (--lv-fallback), así que una etiqueta con esta fuente puede
# llevar «☀ 14°» sin mezclar etiquetas.
#
# Requisitos: Node.js. Descarga lv_font_conv 1.5.3 y @fortawesome/fontawesome-free 5.15.4 con npm pack.
# uso: tools/fonts/gen_weather_fonts.sh
set -e
P=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
( cd "$T" && npm pack --silent lv_font_conv@1.5.3 @fortawesome/fontawesome-free@5.15.4 >/dev/null &&
  mkdir conv fa && tar xzf lv_font_conv-1.5.3.tgz -C conv && tar xzf fortawesome-fontawesome-free-5.15.4.tgz -C fa )
MONT="$P/.pio/libdeps/sunton_4827s043/lvgl/scripts/built_in_font/Montserrat-Medium.ttf"
[ -f "$MONT" ] || { echo "Falta $MONT (compila antes sunton_4827s043)"; exit 1; }
# sol, luna, sol con nube, luna con nube, nube, niebla, lluvia, chubasco, nieve, tormenta, sol y lluvia, luna y lluvia
ICONS=0xF185,0xF186,0xF6C4,0xF6C3,0xF0C2,0xF75F,0xF73D,0xF740,0xF2DC,0xF0E7,0xF743,0xF73C
for N in 14 22 28 32 42 48; do
  node "$T/conv/package/lv_font_conv.js" --bpp 4 --size $N --no-compress \
    --font "$T/fa/package/webfonts/fa-solid-900.ttf" --range $ICONS \
    --font "$MONT" --range 0xB0 \
    --format lvgl --lv-include lvgl.h --lv-fallback lv_font_montserrat_$N -o "$P/src/fonts/lv_font_wx_$N.c"
  sed -i.bak -e "s|$T/fa/package/webfonts/||; s|$P/||g" "$P/src/fonts/lv_font_wx_$N.c" && rm -f "$P/src/fonts/lv_font_wx_$N.c.bak"
done
# 72 px para el reloj en reposo de las placas grandes: no hay Montserrat 72 en LVGL, así que lleva
# dentro las cifras, el signo menos y el espacio (solo hace falta «☀ -3°»).
N=72
node "$T/conv/package/lv_font_conv.js" --bpp 4 --size $N --no-compress \
  --font "$T/fa/package/webfonts/fa-solid-900.ttf" --range $ICONS \
  --font "$MONT" --range 0x20,0x2D,0x30-0x39,0xB0 \
  --format lvgl --lv-include lvgl.h -o "$P/src/fonts/lv_font_wx_$N.c"
sed -i.bak -e "s|$T/fa/package/webfonts/||; s|$P/||g" "$P/src/fonts/lv_font_wx_$N.c" && rm -f "$P/src/fonts/lv_font_wx_$N.c.bak"
echo ok
