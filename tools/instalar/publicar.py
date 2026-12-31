#!/usr/bin/env python3
"""Prepara los ficheros que instala la página «¿Qué placa tengo?» (docs/manual/instalar).

    python3 tools/instalar/publicar.py <versión> <carpeta> <destino>

<carpeta> tiene una subcarpeta por entorno con bootloader.bin, partitions.bin, boot_app0.bin y firmware.bin
(la crea build_release.yml y va en la release como deye_monitor_usb_<versión>.zip). <destino> es la carpeta
instalar/firmware de la web ya generada: recibe una copia y el indice.json con direcciones y SHA-256.
Falla si una imagen no es de su placa, para no publicar una instalación que no arrancaría.
"""
import hashlib
import json
import pathlib
import shutil
import sys

# Id. del chip en la cabecera de la imagen (bytes 12-13) y dirección del cargador de arranque
CHIPS = {"sunton": (9, 0x0), "guition": (18, 0x2000)}


def main(version, origen, destino):
    placas = {}
    for carpeta in sorted(p for p in pathlib.Path(origen).iterdir() if p.is_dir()):
        env = carpeta.name
        chip, dir_arranque = CHIPS[env.split("_")[0]]
        datos = {n: (carpeta / f"{n}.bin").read_bytes() for n in ("bootloader", "partitions", "boot_app0", "firmware")}
        for n in ("bootloader", "firmware"):
            b = datos[n]
            assert b[0] == 0xE9 and int.from_bytes(b[12:14], "little") == chip, f"{env}/{n}.bin no es una imagen de su chip"
        assert datos["bootloader"][3] >> 4 == 4, f"{env}/bootloader.bin no está preparado para 16 MiB de flash"
        assert f"DEYE_FW_ENV:{env}\0".encode() in datos["firmware"], f"{env}/firmware.bin no lleva la marca de su placa"
        assert datos["partitions"][:2] == b"\xaa\x50", f"{env}/partitions.bin no es una tabla de particiones"
        assert len(datos["firmware"]) <= 0x3F0000 and dir_arranque + len(datos["bootloader"]) <= 0x8000
        lista = []
        for n, direccion in (("bootloader", dir_arranque), ("partitions", 0x8000), ("boot_app0", 0xE000), ("firmware", 0x10000)):
            fichero = f"{env}/{n}.bin"
            salida = pathlib.Path(destino) / fichero
            salida.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(carpeta / f"{n}.bin", salida)
            lista.append({"dir": direccion, "fichero": fichero, "sha256": hashlib.sha256(datos[n]).hexdigest()})
        placas[env] = lista
    assert placas, "no hay ninguna placa que publicar"
    (pathlib.Path(destino) / "indice.json").write_text(json.dumps({"version": version, "placas": placas}, indent=1))
    print(f"{version}: {', '.join(placas)}")


if __name__ == "__main__":
    main(*sys.argv[1:4])
