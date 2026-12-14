#!/usr/bin/env python3
"""Prueba OTA de punta a punta contra la placa real, sin tocar GitHub.

Compila base (b1001), buena (b1002) y rota (b1003, se cuelga al arrancar), flashea la base por USB, las sirve
desde esta Mac y comprueba: 1) la buena se instala y queda validada; 2) la rota vuelve sola a la buena.
Uso (con el venv de PlatformIO):  python tools/ota_test.py [/dev/cu.usbmodemXXXX]
"""
import hashlib, http.server, json, os, pathlib, re, socket, subprocess, sys, threading, time
import serial  # pyserial (viene con PlatformIO)

ROOT = pathlib.Path(__file__).resolve().parent.parent
FW = ROOT / "firmware"
OUT = pathlib.Path(os.environ.get("TMPDIR", "/tmp")) / "ota_test"
OUT.mkdir(exist_ok=True)
PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/cu.usbmodem1101"
VARIANTS = [(1001, "base", ""), (1002, "good", ""), (1003, "bad", "-DOTA_TEST_HANG")]


def build(n, name, extra, upload=False):
    env = dict(os.environ, PLATFORMIO_BUILD_FLAGS=f'-DFW_BUILD={n} -DFW_COMMIT=\\"test{n}\\" {extra}')
    cmd = ["platformio", "run", "-d", str(FW)] + (["-t", "upload", "--upload-port", PORT] if upload else [])
    subprocess.run(cmd, env=env, check=True, capture_output=True)
    if not upload:
        (OUT / f"{name}.bin").write_bytes((FW / ".pio/build/deskpet/firmware.bin").read_bytes())


def manifest(n, name, host):
    b = (OUT / f"{name}.bin").read_bytes()
    (OUT / f"{name}.json").write_text(json.dumps({
        "board": "deskpet", "version": "test", "build": n, "commit": f"test{n}", "size": len(b),
        "sha256": hashlib.sha256(b).hexdigest(), "notes": f"prueba {name}", "url": f"http://{host}:8765/{name}.bin"}))


class Board:
    def __init__(self):
        self.s = serial.Serial(PORT, 115200, timeout=0.2)
        self.log = ""
    def read(self, secs):
        end = time.time() + secs
        while time.time() < end:
            d = self.s.read(4096).decode(errors="replace")
            if d: self.log += d; print(d, end="", flush=True)
    def cmd(self, c, secs=4):
        self.log = ""; self.s.write((c + "\n").encode()); self.read(secs); return self.log
    def wait_for(self, pat, secs):
        end = time.time() + secs
        while time.time() < end:
            self.read(1)
            if re.search(pat, self.log): return True
        return False


def main():
    host = socket.gethostbyname(socket.gethostname()) if False else subprocess.run(["ipconfig", "getifaddr", "en0"], capture_output=True, text=True).stdout.strip()
    for n, name, extra in VARIANTS: build(n, name, extra)
    for n, name, _ in VARIANTS: manifest(n, name, host)
    build(1001, "base", "", upload=True)
    os.chdir(OUT)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 8765), http.server.SimpleHTTPRequestHandler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    time.sleep(8)
    b = Board()
    print("\n== estado inicial"); b.cmd("actualizar estado")
    ok = {}
    for tag, name in (("buena", "good"), ("rota", "bad")):
        print(f"\n== actualización {tag}")
        b.cmd(f"actualizar url http://{host}:8765/{name}.json")
        out = b.cmd("actualizar buscar", 8)
        code = re.search(r"instalar ([0-9a-f]{8})", out)
        if not code: print("no anunció la versión"); break
        b.cmd("actualizar instalar " + code.group(1), 1)
        if name == "good":
            ok["instala"] = b.wait_for(r"periodo de prueba: .*b1002", 90)
            ok["validada"] = b.wait_for(r"Actualizacion lista|actualizada y validada", 60)
            time.sleep(2); out = b.cmd("actualizar estado"); ok["queda"] = "b1002" in out and "validada" in out
        else:
            ok["rota_arranca"] = b.wait_for(r"OTA_TEST_HANG", 90)
            ok["vuelve"] = b.wait_for(r"Deskpet .* boot", 120)   # el watchdog reinicia y el bootloader elige la anterior
            time.sleep(15); out = b.cmd("actualizar estado", 4)
            ok["quedo_buena"] = "b1002" in out and "no paso la prueba" in out
    print("\n\nRESULTADO:", json.dumps(ok, indent=1)); sys.exit(0 if ok and all(ok.values()) else 1)

main()
