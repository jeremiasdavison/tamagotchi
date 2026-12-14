"""Escritura segura en el vault de Obsidian que se sincroniza con GitHub.

Sigue las reglas del propio vault (CLAUDE.md): `git pull --rebase` antes de escribir, nombres con espacios,
frontmatter con tags / fecha_creacion / ultima_revision, nada de subcarpetas nuevas, nunca borrar, nunca pisar,
y después de cada cambio commit + pull --rebase + push.
"""
import re, subprocess, threading
from datetime import datetime
from pathlib import Path

DAILY_DIR = "Áreas/Daily Report"
PROTEGIDOS = {"CLAUDE.md", "AGENTS.md"}
MAX_CHARS = 4000
_lock = threading.Lock()


class VaultError(Exception):
    pass


def _git(vault: Path, *args: str, timeout: int = 90) -> subprocess.CompletedProcess:
    return subprocess.run(["git", "-C", str(vault), *args], capture_output=True, text=True, timeout=timeout)


def ruta_segura(vault: Path, ruta: str) -> Path:
    """Valida que la ruta sea una nota .md dentro del vault y no una de las protegidas."""
    ruta = (ruta or "").strip().replace("\\", "/").strip("/")
    if not ruta.lower().endswith(".md"):
        raise VaultError("La ruta tiene que terminar en .md")
    partes = ruta.split("/")
    if any(p in ("", ".", "..") or p.startswith(".") for p in partes):
        raise VaultError("Ruta no válida.")
    if partes[-1] in PROTEGIDOS:
        raise VaultError("Esa nota está protegida.")
    nombre = re.sub(r'[\\:*?"<>|]', "", partes[-1]).strip()
    if not nombre or nombre == ".md":
        raise VaultError("Nombre de nota no válido.")
    p = (vault / "/".join(partes[:-1]) / nombre).resolve()
    if vault.resolve() not in p.parents:
        raise VaultError("Esa ruta queda fuera del vault.")
    return p


def _daily_text(fecha: str) -> str:
    return f"# Daily Report - {fecha}\n\n## Notas\n"


def _agregar_a_seccion(texto: str, seccion: str, bullet: str) -> str:
    """Agrega un bullet al final de `## seccion` (la crea si no existe) sin tocar el resto."""
    lineas = texto.split("\n")
    ini = next((i for i, l in enumerate(lineas) if l.strip() == f"## {seccion}"), None)
    if ini is None:
        base = texto.rstrip("\n")
        return f"{base}\n\n## {seccion}\n{bullet}\n"
    fin = next((i for i in range(ini + 1, len(lineas)) if lineas[i].startswith("## ")), len(lineas))
    pos = fin
    while pos > ini + 1 and lineas[pos - 1].strip() == "":
        pos -= 1
    lineas.insert(pos, bullet)
    return "\n".join(lineas) if fin < len(lineas) else "\n".join(lineas).rstrip("\n") + "\n"


def _tocar_revision(texto: str, fecha: str) -> str:
    return re.sub(r"(?m)^(ultima_revision:\s*).*$", lambda m: m.group(1) + fecha, texto, count=1)


def guardar(vault: Path, ruta: str, texto: str, modo: str = "agregar", ahora: datetime | None = None, push: bool = True) -> str:
    """Devuelve el mensaje para el usuario. Lanza VaultError si no se pudo escribir.

    ruta "" o "hoy": agrega una viñeta en `## Notas` del Daily Report de hoy.
    modo "agregar": suma al final de una nota existente (o la crea). modo "nueva": crea la nota, error si ya existe.
    """
    ahora = ahora or datetime.now()
    fecha = ahora.strftime("%Y-%m-%d")
    texto = re.sub(r"\r\n?", "\n", (texto or "").strip())
    if not texto:
        raise VaultError("No hay nada para guardar.")
    if len(texto) > MAX_CHARS:
        raise VaultError(f"El texto es demasiado largo (máximo {MAX_CHARS} caracteres).")
    if modo not in ("agregar", "nueva"):
        raise VaultError('El modo es "agregar" o "nueva".')
    diario = (ruta or "").strip().lower() in ("", "hoy", "daily", "daily report")
    destino = f"{DAILY_DIR}/{fecha}.md" if diario else ruta
    with _lock:
        if not (vault / ".git").exists():
            raise VaultError("El vault no está sincronizado en esta Mac.")
        r = _git(vault, "pull", "--rebase", "--autostash", "-q")
        if r.returncode:
            raise VaultError("No pude traer los últimos cambios de GitHub: " + (r.stderr or r.stdout).strip()[:160])
        p = ruta_segura(vault, destino)
        existe = p.exists()
        if modo == "nueva" and existe:
            raise VaultError("Esa nota ya existe; usá modo agregar.")
        if not existe and not diario and not p.parent.exists():
            raise VaultError("Esa carpeta no existe; no creo carpetas nuevas.")
        p.parent.mkdir(parents=True, exist_ok=True)
        if diario:
            actual = p.read_text(encoding="utf-8") if existe else _daily_text(fecha)
            bullet = "- " + " ".join(texto.split())
            nuevo = _agregar_a_seccion(actual, "Notas", bullet)
        elif existe:
            actual = p.read_text(encoding="utf-8")
            nuevo = _tocar_revision(actual.rstrip("\n"), fecha) + "\n\n" + texto + "\n"
        else:
            titulo = p.stem
            nuevo = f"---\ntags: [ai-square]\nfecha_creacion: {fecha}\nultima_revision: {fecha}\n---\n# {titulo}\n\n{texto}\n"
        p.write_text(nuevo, encoding="utf-8")
        rel = str(p.relative_to(vault.resolve()))
        r = _git(vault, "add", "--", rel)
        if r.returncode:
            raise VaultError("git add falló: " + r.stderr.strip()[:160])
        resumen = re.sub(r"\s+", " ", texto)[:60]
        r = _git(vault, "commit", "-q", "-m", f"AI Square: {rel} ({resumen})")
        if r.returncode:
            raise VaultError("git commit falló: " + (r.stderr or r.stdout).strip()[:160])
        if not push:
            return f"Guardado en {rel} (sin subir)."
        r = _git(vault, "pull", "--rebase", "--autostash", "-q")
        if r.returncode:
            return f"Guardé la nota en {rel} pero no pude sincronizar con GitHub: {(r.stderr or r.stdout).strip()[:120]}"
        r = _git(vault, "push", "-q")
        if r.returncode:
            return f"Guardé la nota en {rel} pero no pude subirla a GitHub: {(r.stderr or r.stdout).strip()[:120]}"
        return f"Guardado en {rel} y subido a GitHub."
