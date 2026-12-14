#!/usr/bin/env python3
"""Dictado desde AI Square por Bluetooth (Windows y macOS).

Recibe el audio de la placa, lo transcribe en esta PC (sin APIs ni tokens) y lo
escribe en la ventana que tenga el foco. En la placa: `dictado on` una sola vez,
micrófono prendido, y mantener apretada la pantalla para hablar.

    python tools/dictado.py            # escribe el texto
    python tools/dictado.py --enter    # además aprieta Enter
"""
import argparse
import asyncio
import ctypes
import os
import pathlib
import struct
import subprocess
import sys
import time
from ctypes import wintypes

import numpy as np
from bleak import BleakClient, BleakScanner
from faster_whisper import WhisperModel

SERVICIO = "6f0d1a10-9c4e-4b7a-9d2e-a15a0a4e0001"
TX = "6f0d1a10-9c4e-4b7a-9d2e-a15a0a4e0002"
RX = "6f0d1a10-9c4e-4b7a-9d2e-a15a0a4e0003"
# Se recuerda la primera placa: así otro aparato cercano no puede hacerse pasar por ella.
RECORDADA = pathlib.Path(__file__).with_name(".dictado_device")

PASOS = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88,
         97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
         724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660,
         4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
         18500, 20350, 22385, 24623, 27086, 29794, 32767]
SALTOS = [-1, -1, -1, -1, 2, 4, 6, 8]


def decodificar(datos: bytes, muestras: int) -> np.ndarray:
    pred = idx = 0
    salida = np.zeros(muestras, dtype=np.int16)
    i = 0
    for byte in datos:
        for c in (byte & 15, byte >> 4):
            if i == muestras:
                return salida
            paso = PASOS[idx]
            delta = paso >> 3
            if c & 4:
                delta += paso
            if c & 2:
                delta += paso >> 1
            if c & 1:
                delta += paso >> 2
            pred = max(-32768, min(32767, pred - delta if c & 8 else pred + delta))
            idx = max(0, min(88, idx + SALTOS[c & 7]))
            salida[i] = pred
            i += 1
    return salida


class _Tecla(ctypes.Structure):
    _fields_ = [("vk", wintypes.WORD), ("scan", wintypes.WORD), ("flags", wintypes.DWORD),
                ("time", wintypes.DWORD), ("extra", ctypes.c_size_t)]


class _Raton(ctypes.Structure):  # solo para que el union tenga el tamaño que Windows espera
    _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("data", wintypes.DWORD),
                ("flags", wintypes.DWORD), ("time", wintypes.DWORD), ("extra", ctypes.c_size_t)]


class _Union(ctypes.Union):
    _fields_ = [("ki", _Tecla), ("mi", _Raton)]


class _Input(ctypes.Structure):
    _fields_ = [("type", wintypes.DWORD), ("u", _Union)]


def _mandar(vk: int, scan: int, flags: int) -> None:
    for extra in (0, 0x0002):  # apretar y soltar
        ev = _Input(1, _Union(ki=_Tecla(vk, scan, flags | extra, 0, 0)))
        if ctypes.windll.user32.SendInput(1, ctypes.byref(ev), ctypes.sizeof(ev)) != 1:
            raise OSError("Windows no aceptó la tecla (¿la ventana corre como administrador?)")


def escribir_windows(texto: str, enter: bool) -> None:
    crudo = texto.encode("utf-16-le")
    for (unidad,) in struct.iter_unpack("<H", crudo):
        _mandar(0, unidad, 0x0004)  # KEYEVENTF_UNICODE
    if enter:
        _mandar(0x0D, 0, 0)


def escribir_mac(texto: str, enter: bool) -> None:
    # Se pega con Cmd+V: el `keystroke` de AppleScript rompe los acentos.
    utf8 = {**os.environ, "LANG": "en_US.UTF-8"}
    anterior = subprocess.run(["pbpaste"], capture_output=True, env=utf8).stdout
    subprocess.run(["pbcopy"], input=texto.encode("utf-8"), env=utf8, check=True)
    try:
        orden = 'tell application "System Events" to keystroke "v" using command down'
        subprocess.run(["osascript", "-e", orden], check=True)
        time.sleep(0.3)  # dar tiempo a que la app pegue antes de devolver el portapapeles
        if enter:
            subprocess.run(["osascript", "-e", 'tell application "System Events" to key code 36'], check=True)
    finally:
        subprocess.run(["pbcopy"], input=anterior, env=utf8)


escribir = escribir_mac if sys.platform == "darwin" else escribir_windows


async def buscar() -> str:
    conocida = RECORDADA.read_text().strip() if RECORDADA.exists() else None
    print("Buscando AI Square por Bluetooth...")
    while True:
        d = await BleakScanner.find_device_by_filter(
            lambda dev, adv: dev.address == conocida if conocida else SERVICIO in adv.service_uuids, timeout=10)
        if d:
            return d.address


async def sesion(modelo: WhisperModel, args) -> None:
    direccion = await buscar()
    cola: asyncio.Queue = asyncio.Queue()
    cortado = asyncio.Event()
    async with BleakClient(direccion, disconnected_callback=lambda _: cortado.set()) as placa:
        await placa.start_notify(TX, lambda _, d: cola.put_nowait(bytes(d)))
        RECORDADA.write_text(direccion)
        print("Conectada. Mantené apretada la pantalla de la placa y hablá.")
        muestras, partes, sec = 0, bytearray(), 0
        while not cortado.is_set():
            try:
                p = await asyncio.wait_for(cola.get(), 1)
            except asyncio.TimeoutError:
                continue
            if p[:1] == b"B":
                muestras, partes, sec = struct.unpack_from("<I", p, 1)[0], bytearray(), 0
                print(f"Recibiendo {muestras / 16000:.1f} s de audio...")
            elif p[:1] == b"D" and muestras:
                if struct.unpack_from("<H", p, 1)[0] != sec & 0xFFFF:
                    print("Se perdió un pedazo de audio; repetí la frase.")
                    muestras = 0
                    continue
                sec += 1
                partes += p[3:]
            elif p[:1] == b"E" and muestras:
                audio = decodificar(bytes(partes), muestras).astype(np.float32) / 32768
                muestras = 0
                pico = float(np.abs(audio).max())
                if pico > 0:
                    audio *= min(0.9 / pico, 8.0)  # el micrófono llega bajo
                texto = await asyncio.to_thread(transcribir, modelo, audio, args.idioma)
                if not texto:
                    print("No entendí nada.")
                    continue
                print(f"> {texto}")
                escribir(texto, args.enter)
                corto = texto.encode("utf-8")[:180].decode("utf-8", "ignore")
                await placa.write_gatt_char(RX, corto.encode("utf-8"), response=True)
    print("Se cortó la conexión.")


def transcribir(modelo: WhisperModel, audio: np.ndarray, idioma: str) -> str:
    segmentos, _ = modelo.transcribe(audio, language=idioma, vad_filter=True, beam_size=1)
    return " ".join(s.text.strip() for s in segmentos).strip()


async def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--modelo", default="small", help="tiny, base, small (default) o medium")
    ap.add_argument("--idioma", default="es")
    ap.add_argument("--enter", action="store_true", help="apretar Enter después del texto")
    args = ap.parse_args()
    print(f"Cargando el modelo {args.modelo} (la primera vez se descarga)...")
    modelo = WhisperModel(args.modelo, device="cpu", compute_type="int8")
    while True:
        try:
            await sesion(modelo, args)
        except Exception as e:  # la placa puede apagarse o alejarse: se reintenta
            print(f"Error: {e}")
        await asyncio.sleep(2)


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
