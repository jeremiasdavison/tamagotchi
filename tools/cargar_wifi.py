#!/usr/bin/env python3
"""Pasa las redes WiFi guardadas en esta Mac a la Deskpet por USB.

- Lee la lista de redes preferidas de macOS.
- Para cada una pide la clave al Llavero (macOS te muestra un diálogo: aprobala).
- La manda a la placa por el puerto serie con el comando `wifiadd`.
Las claves nunca se imprimen ni se guardan en archivos.

Uso:  python3 cargar_wifi.py [--puerto /dev/cu.usbmodem101] [--todas]
      --todas  incluye también redes con "5G" en el nombre (la ESP32 solo usa 2.4 GHz)
"""
import argparse, glob, os, re, select, subprocess, sys, termios, time

p = argparse.ArgumentParser()
p.add_argument("--puerto", default=None)
p.add_argument("--todas", action="store_true")
args = p.parse_args()

port = args.puerto or next(iter(sorted(glob.glob("/dev/cu.usbmodem*"))), None)
if not port:
    sys.exit("No encuentro la Deskpet. ¿Está enchufada por USB?")

out = subprocess.run(["networksetup", "-listpreferredwirelessnetworks", "en0"], capture_output=True, text=True).stdout
ssids = [l.strip() for l in out.splitlines()[1:] if l.strip()]
five = re.compile(r"5\s?G(hz)?\b|5\.8|-5G", re.I)
if not args.todas:
    skipped = [s for s in ssids if five.search(s)]
    ssids = [s for s in ssids if not five.search(s)]
    if skipped:
        print(f"Salteo {len(skipped)} redes que parecen de 5 GHz (usá --todas para incluirlas).")

fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
a = termios.tcgetattr(fd); a[4] = a[5] = termios.B115200; a[2] |= termios.CLOCAL | termios.CREAD; a[3] = 0; a[0] = 0; a[1] = 0
termios.tcsetattr(fd, termios.TCSANOW, a)

def read_for(t):
    buf = b""; end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try: buf += os.read(fd, 4096)
            except OSError: pass
    return buf.decode(errors="replace")

read_for(1.0)
ok = fail = 0
print(f"Cargando {len(ssids)} redes en {port}. macOS te va a pedir permiso para cada clave.\n")
for s in ssids:
    r = subprocess.run(["security", "find-generic-password", "-D", "AirPort network password", "-a", s, "-w"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        print(f"  -  {s}: sin clave en el Llavero (o la rechazaste), salteo")
        continue
    pw = r.stdout.rstrip("\n")
    if "\t" in s or "\n" in s or "\t" in pw:
        print(f"  -  {s}: caracteres raros, salteo"); continue
    os.write(fd, f"wifiadd {s}\t{pw}\n".encode())
    del pw
    resp = read_for(0.6)
    if "OK wifiadd" in resp:
        ok += 1; print(f"  OK {s}")
    else:
        fail += 1; print(f"  !! {s}: la placa no confirmó")

os.write(fd, b"wifilist\n"); time.sleep(0.5)
print("\nEn la placa:\n" + read_for(1.0))
print(f"Listo: {ok} cargadas, {fail} con error. La Deskpet se conecta sola a la primera que encuentre.")
