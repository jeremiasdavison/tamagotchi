#!/usr/bin/env python3
"""AI Square bridge: el "cerebro" del asistente de escritorio. Corre en la Mac.

- Piensa con Claude (herramientas de la Mac + tu vault de GitHub como memoria).
- Escucha y habla con la voz de Grok (xAI: /v1/stt y /v1/tts).

Endpoints (puerto 8787, anunciado por mDNS como _deskpet._tcp):
  POST /listen   <- audio PCM 16 kHz mono de la placa (+ estado en X-Deskpet-State)
  POST /brain    <- evento de texto + estado
  GET  /poll     <- ¿hay algo para decir? (recordatorios, mensajes)
  GET  /control  <- conectores prendidos/apagados en esta charla; POST cambia uno, abre charla nueva o modo privado
  GET  /agenda   <- eventos de hoy del calendario
  GET  /audio/ID <- la voz de la respuesta (PCM 16 kHz)
  POST /say      <- cualquier programa de la Mac le hace decir algo: {"text": "...", "expression": "happy"}

Uso:
  .venv/bin/python bridge.py              # arranca
  .venv/bin/python bridge.py --vincular   # le pasa el token a la placa por USB (una vez)
Credenciales: Claude con `ant auth login`; voz con XAI_API_KEY (variable o línea en data/secrets.env).
"""
import array, glob, io, shlex, shutil, urllib.error, json, os, re, secrets, subprocess, sys, threading, time, unicodedata, urllib.parse, urllib.request, uuid, wave
from datetime import datetime, timedelta
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import anthropic
from anthropic import beta_tool

import control as ctl
import vault_write

HERE = Path(__file__).resolve().parent
DATA = HERE / "data"; DATA.mkdir(exist_ok=True)
CONFIG = DATA / "config.json"
REMINDERS = DATA / "recordatorios.json"
NOTES = DATA / "notas.md"
VAULT = DATA / "vault"
VAULT_REPO = "https://github.com/jeremiasdavison/jeremiasdavison-vault"
PORT = int(os.environ.get("DESKPET_PORT", "8787"))
MODEL = os.environ.get("DESKPET_MODEL", "claude-opus-5-5")
EXPRESSIONS = ["idle", "happy", "curious", "thinking", "sleepy", "sleep", "sad", "angry", "surprised", "love", "dizzy", "wink"]

# secretos opcionales en data/secrets.env (KEY=valor por línea); nunca se imprimen
SECRETS = DATA / "secrets.env"
if SECRETS.exists():
    for line in SECRETS.read_text().splitlines():
        if "=" in line and not line.strip().startswith("#"):
            k, v = line.split("=", 1); os.environ.setdefault(k.strip(), v.strip())
def env_ci(name: str) -> str:  # lee variables sin importar mayúsculas (ej. openai_API_KEY)
    return next((v.strip() for k, v in os.environ.items() if k.upper() == name), "")
XAI_KEY = env_ci("XAI_API_KEY")
OPENAI_KEY = env_ci("OPENAI_API_KEY")
LLM_MODEL = os.environ.get("LLM_MODEL", "")
MODELS = []
if OPENAI_KEY:
    PROVIDER, API_BASE, API_KEY = "openai", "https://api.openai.com", OPENAI_KEY
    MODELS = ["gpt-5.4-nano", "gpt-5.4-mini", "gpt-4.1-mini", "gpt-4o-mini"]
    if not LLM_MODEL.lower().startswith(("gpt", "o")):
        LLM_MODEL = "gpt-5.4-mini"
elif XAI_KEY:
    PROVIDER, API_BASE, API_KEY = "xai", "https://api.x.ai", XAI_KEY
    MODELS = ["grok-4.7"]
    LLM_MODEL = LLM_MODEL or "grok-4.7"
else:
    PROVIDER, API_BASE, API_KEY = "anthropic", "", ""
USE_GROK = PROVIDER in ("openai", "xai")  # API de chat compatible (OpenAI / xAI)
VOICE = bool(API_KEY)
PORT = int(os.environ.get("DESKPET_PORT") or os.environ.get("PORT") or PORT)
HOST = os.environ.get("HOST", "0.0.0.0")
COMPOSIO_URL = os.environ.get("COMPOSIO_MCP_URL", "")
COMPOSIO_KEY = os.environ.get("COMPOSIO_API_KEY", "")
composio = None
if COMPOSIO_URL:
    from mcp_link import McpLink
    composio = McpLink("Composio", COMPOSIO_URL, {"Authorization": f"Bearer {COMPOSIO_KEY}"} if COMPOSIO_KEY else {})

cfg = json.loads(CONFIG.read_text()) if CONFIG.exists() else {}
cfg.setdefault("token", secrets.token_urlsafe(12))
cfg.setdefault("ciudad", "Buenos Aires")
cfg.setdefault("voz", "ara")
cfg.setdefault("idioma_voz", "es-MX")
cfg.setdefault("voz_openai", "cedar")
cfg.setdefault("tono", "Hablas en español neutro y formal, con trato de usted, claro y preciso, como un asistente ejecutivo cordial. Sin modismos regionales ni bromas, salvo que el usuario lo pida.")
cfg.setdefault("estilo_voz", "Voz masculina, cálida y natural, con acento rioplatense argentino. Ritmo tranquilo, entonación expresiva y amigable, como un compañero que charla con humor. Nada robótico.")
CONFIG.write_text(json.dumps(cfg, indent=2, ensure_ascii=False))
TOKEN = cfg["token"]
if cfg.get("modelo") in MODELS:
    LLM_MODEL = cfg["modelo"]
if LLM_MODEL and LLM_MODEL not in MODELS and MODELS:
    MODELS.insert(0, LLM_MODEL)

lock = threading.Lock()
outbox: list[dict] = []
history: list[dict] = []


def _save_fixed(fixed: list):
    cfg["conectores_fijos"] = fixed
    CONFIG.write_text(json.dumps(cfg, indent=2, ensure_ascii=False))


control = ctl.Control(cfg.get("conectores_fijos", []), _save_fixed)


def clear_history():
    global history
    history = []


def available_connectors() -> set:
    ids = {"vault", "mac", "agentes"}
    if composio:
        ids |= set(ctl.COMPOSIO_IDS)
    if not USE_GROK:
        ids.add("web")  # la búsqueda web es una herramienta del servidor de Anthropic
    return ids


def begin_turn():
    """Una charla que lleva 30 minutos quieta se da por terminada: historial y conectores vuelven a lo normal."""
    if control.expired():
        clear_history(); control.reset()
        print("[control] charla nueva por inactividad")
    control.touch()


turn = {}
audio_cache: dict[str, bytes] = {}


def load_reminders():
    return json.loads(REMINDERS.read_text()) if REMINDERS.exists() else []


def save_reminders(r):
    REMINDERS.write_text(json.dumps(r, ensure_ascii=False, indent=2))


def osa(script: str) -> str:
    r = subprocess.run(["osascript", "-e", script], capture_output=True, text=True, timeout=10)
    return (r.stdout or r.stderr).strip()


def fold(s: str) -> str:
    return "".join(c for c in unicodedata.normalize("NFD", s.lower()) if unicodedata.category(c) != "Mn")


# ------------------------------------------------------------------ vault (memoria)
def vault_sync():
    try:
        if not (VAULT / ".git").exists():
            subprocess.run(["git", "clone", "-q", "--depth", "1", VAULT_REPO, str(VAULT)], timeout=300, check=True)
        else:
            subprocess.run(["git", "-C", str(VAULT), "pull", "-q", "--rebase", "--autostash"], timeout=120)
            subprocess.run(["git", "-C", str(VAULT), "push", "-q"], timeout=120, capture_output=True)  # sube lo que haya quedado sin subir
        print(f"[vault] sincronizado ({len(list(VAULT.rglob('*.md')))} notas)")
    except Exception as e:
        print("[vault] no pude sincronizar:", e)


def vault_loop():
    while True:
        time.sleep(1800)
        vault_sync()


def vault_profile() -> str:
    f = VAULT / "CLAUDE.md"
    if not f.exists():
        return ""
    text = f.read_text(errors="ignore")
    keep, out, on = ("Quién es Jeremias", "Situación laboral actual", "Stack técnico", "Mapa de notas por tema"), [], False
    for line in text.splitlines():
        if line.startswith("## "):
            on = any(k in line for k in keep)
        if on:
            out.append(line)
    return "\n".join(out)[:6000]


@beta_tool
def buscar_en_vault(consulta: str, max_resultados: int = 6) -> str:
    """Busca en la base de conocimiento personal de Jeremías (su vault de Obsidian: proyectos, reuniones, freelance, wiki técnica, metas, salud, daily reports). Devuelve las notas más relevantes con fragmentos.

    Args:
        consulta: Palabras clave a buscar (ej. "MCP Router decisiones", "Positivo reunión").
        max_resultados: Cuántas notas devolver (1-10).
    """
    terms = [t for t in re.findall(r"\w+", fold(consulta)) if len(t) >= 3]
    if not terms:
        return "Consulta vacía."
    scored = []
    for f in VAULT.rglob("*.md"):
        if ".obsidian" in f.parts or ".git" in f.parts:
            continue
        rel = str(f.relative_to(VAULT))
        try:
            body = f.read_text(errors="ignore")
        except OSError:
            continue
        fb, fr = fold(body), fold(rel)
        score = sum(fb.count(t) + 6 * fr.count(t) for t in terms)
        if score:
            hits = [l.strip() for l in body.splitlines() if any(t in fold(l) for t in terms) and l.strip()][:3]
            scored.append((score, rel, hits))
    scored.sort(key=lambda x: -x[0])
    if not scored:
        return "No encontré nada sobre eso en el vault."
    out = []
    for score, rel, hits in scored[: max(1, min(10, max_resultados))]:
        out.append(f"## {rel}\n" + "\n".join("  " + h[:200] for h in hits))
    return "\n".join(out)


@beta_tool
def leer_nota(ruta: str) -> str:
    """Lee una nota completa del vault (usar la ruta que devolvió buscar_en_vault).

    Args:
        ruta: Ruta relativa dentro del vault, ej. "Yo/Metas.md".
    """
    p = (VAULT / ruta).resolve()
    if VAULT.resolve() not in p.parents or not p.is_file():
        return "Esa nota no existe."
    t = p.read_text(errors="ignore")
    return t[:9000] + ("\n...(recortado)" if len(t) > 9000 else "")


@beta_tool
def listar_vault(carpeta: str = "") -> str:
    """Lista carpetas y notas del vault.

    Args:
        carpeta: Carpeta relativa (vacío = raíz).
    """
    p = (VAULT / carpeta).resolve()
    if not (p == VAULT.resolve() or VAULT.resolve() in p.parents) or not p.is_dir():
        return "Esa carpeta no existe."
    items = sorted(x.name + ("/" if x.is_dir() else "") for x in p.iterdir() if not x.name.startswith("."))
    return "\n".join(items[:80])


# ------------------------------------------------------------------ escribir en el vault (GitHub)
@beta_tool
def guardar_en_vault(texto: str, ruta: str = "hoy", modo: str = "agregar") -> str:
    """Guarda algo en el vault de Jeremías (Obsidian sincronizado con GitHub) y lo sube. Usala SOLO cuando él pida guardar, anotar o registrar algo en su vault.
    Por defecto lo agrega como viñeta en la sección Notas de su Daily Report de hoy. Para otra nota, pasá la ruta que devolvió buscar_en_vault; para crear una nueva, modo "nueva".
    No borra ni pisa nada, no crea carpetas y no toca CLAUDE.md. Si algo falla, decile qué pasó.

    Args:
        texto: Lo que hay que guardar, claro y breve, en español.
        ruta: "hoy" (Daily Report de hoy) o la ruta de una nota dentro del vault, ej. "Projects/AI Square.md".
        modo: "agregar" (suma al final de la nota; la crea si no existe) o "nueva" (solo crea; falla si ya existe).
    """
    try:
        msg = vault_write.guardar(VAULT, ruta, texto, modo)
    except vault_write.VaultError as e:
        return f"No se guardó: {e}"
    except Exception as e:  # git no instalado, sin red, etc.
        return f"No se guardó: {e}"
    print(f"[vault] {msg}")
    return msg


# ------------------------------------------------------------------ agentes de código en una terminal nueva
PROJECTS = Path.home() / "Projects"


@beta_tool
def listar_proyectos() -> str:
    """Lista las carpetas de proyectos de Jeremías (en ~/Projects)."""
    if not PROJECTS.is_dir():
        return "No existe ~/Projects."
    return "\n".join(sorted(p.name for p in PROJECTS.iterdir() if p.is_dir() and not p.name.startswith(".")))


@beta_tool
def lanzar_agente_codigo(agente: str, tarea: str, carpeta: str = "") -> str:
    """Abre una terminal nueva en la Mac y lanza un agente de código con una tarea: Claude Code ("claude") o Grok Build ("grok").
    El agente queda corriendo a la vista de Jeremías, que lo puede seguir y aprobar desde la terminal.

    Args:
        agente: "claude" o "grok".
        tarea: Lo que el agente tiene que hacer, en lenguaje natural.
        carpeta: Nombre de la carpeta dentro de ~/Projects (o ruta absoluta). Vacío = ~/Projects.
    """
    cli = {"claude": "claude", "grok": "grok"}.get(agente.lower().strip())
    if not cli:
        return "Agente desconocido: usá claude o grok."
    exe = shutil.which(cli) or (str(Path.home() / ".local/bin" / cli) if (Path.home() / ".local/bin" / cli).exists() else None)
    if not exe:
        return f"{agente} no está instalado en la Mac." + (" Instalá la CLI de Grok Build para usarlo." if cli == "grok" else "")
    d = Path(carpeta).expanduser() if carpeta.startswith(("/", "~")) else PROJECTS / carpeta
    if not d.is_dir():
        return f"No existe la carpeta {d}."
    cmd = f"cd {shlex.quote(str(d))} && {shlex.quote(exe)} {shlex.quote(tarea)}"
    script = 'tell application "Terminal"\nactivate\ndo script ' + json.dumps(cmd, ensure_ascii=False) + "\nend tell"
    r = subprocess.run(["osascript", "-e", script], capture_output=True, text=True, timeout=15)
    if r.returncode != 0:
        return f"No pude abrir la terminal: {r.stderr.strip()}"
    print(f"[agente] {agente} en {d}: {tarea}")
    return f"Abrí una terminal en {d.name} con {agente} trabajando en la tarea."


# ------------------------------------------------------------------ herramientas de la Mac
@beta_tool
def hora_y_fecha() -> str:
    """Devuelve la fecha y hora actual."""
    return datetime.now().strftime("%A %d/%m/%Y %H:%M")


@beta_tool
def clima(ciudad: str = "") -> str:
    """Clima actual y pronóstico de hoy.

    Args:
        ciudad: Ciudad (por defecto la del usuario).
    """
    ciudad = ciudad or cfg["ciudad"]
    q = urllib.parse.urlencode({"name": ciudad, "count": 1, "language": "es"})
    geo = json.load(urllib.request.urlopen(f"https://geocoding-api.open-meteo.com/v1/search?{q}", timeout=8))
    if not geo.get("results"):
        return f"No encontré {ciudad}."
    g = geo["results"][0]
    q = urllib.parse.urlencode({"latitude": g["latitude"], "longitude": g["longitude"], "timezone": "auto",
                                "current": "temperature_2m,apparent_temperature,precipitation,weather_code,wind_speed_10m",
                                "daily": "temperature_2m_max,temperature_2m_min,precipitation_probability_max", "forecast_days": 1})
    w = json.load(urllib.request.urlopen(f"https://api.open-meteo.com/v1/forecast?{q}", timeout=8))
    return json.dumps({"ciudad": g["name"], "actual": w["current"], "hoy": w["daily"]}, ensure_ascii=False)


@beta_tool
def recordatorio(minutos: float, texto: str) -> str:
    """Programa un recordatorio que AI Square dice en voz alta.

    Args:
        minutos: En cuántos minutos.
        texto: Qué recordar.
    """
    when = datetime.now() + timedelta(minutes=minutos)
    with lock:
        r = load_reminders(); r.append({"cuando": when.isoformat(timespec="seconds"), "texto": texto}); save_reminders(r)
    return f"Listo, aviso a las {when:%H:%M}."


@beta_tool
def ver_recordatorios() -> str:
    """Lista los recordatorios pendientes."""
    return json.dumps(load_reminders(), ensure_ascii=False)


@beta_tool
def anotar(texto: str) -> str:
    """Guarda una nota rápida local (no en el vault).

    Args:
        texto: La nota.
    """
    with NOTES.open("a") as f:
        f.write(f"- {datetime.now():%d/%m %H:%M} {texto}\n")
    return "Anotado."


@beta_tool
def notificacion_mac(titulo: str, texto: str) -> str:
    """Muestra una notificación en la Mac.

    Args:
        titulo: Título.
        texto: Mensaje.
    """
    osa(f"display notification {json.dumps(texto)} with title {json.dumps(titulo)}")
    return "Enviada."


@beta_tool
def abrir(destino: str) -> str:
    """Abre una web (https://...) o una app de la Mac por nombre.

    Args:
        destino: URL http(s) o nombre de app.
    """
    if re.match(r"^https?://", destino):
        subprocess.run(["open", destino]); return f"Abrí {destino}"
    r = subprocess.run(["open", "-a", destino], capture_output=True, text=True)
    return f"Abrí {destino}" if r.returncode == 0 else f"No encontré {destino}"


@beta_tool
def musica(accion: str) -> str:
    """Controla Spotify (o Apple Music).

    Args:
        accion: play, pausa, siguiente, anterior o que_suena.
    """
    app = "Spotify" if "Spotify" in osa('tell application "System Events" to get name of every process') else "Music"
    cmds = {"play": "play", "pausa": "pause", "siguiente": "next track", "anterior": "previous track"}
    if accion == "que_suena":
        return osa(f'tell application "{app}" to get (name of current track) & " - " & (artist of current track)')
    if accion not in cmds:
        return "Acción no válida."
    osa(f'tell application "{app}" to {cmds[accion]}')
    return f"{app}: {accion}"


@beta_tool
def volumen(nivel: int) -> str:
    """Volumen de la Mac (0-100).

    Args:
        nivel: 0 a 100.
    """
    osa(f"set volume output volume {max(0, min(100, int(nivel)))}")
    return f"Volumen {nivel}."


@beta_tool
def estado_mac() -> str:
    """Batería de la Mac y apps abiertas."""
    batt = subprocess.run(["pmset", "-g", "batt"], capture_output=True, text=True).stdout.strip().splitlines()[-1]
    apps = osa('tell application "System Events" to get name of every process whose background only is false')
    return f"Batería: {batt}\nApps: {apps}"


DEVICE = {"ip": None}


@beta_tool
def placa(comando: str) -> str:
    """Controla la placa AI Square (ESP32-S3) directamente: ejecuta un comando de su consola y devuelve el resultado.
    Comandos: status | wifi | scan (redes WiFi cercanas) | wifilist | ble on|off (Bluetooth) | blescan [segundos] (dispositivos Bluetooth cercanos) |
    sensores | imu | bateria | temp | memoria | vol <0-100> | volup | voldown | brillo <0-100> | mic on|off |
    expr <idle|happy|curious|thinking|sleepy|sleep|sad|angry|surprised|love|dizzy> | panel abrir|cerrar | beep [hz] [ms] |
    dormir | despertar | suspender | fps | reiniciar. (Para actualizar el firmware usá `actualizar_firmware`, no este comando.)

    Args:
        comando: El comando a ejecutar, por ejemplo "scan" o "brillo 60".
    """
    if not DEVICE["ip"]:
        return "Todavía no sé la IP de la placa (espera a que se conecte al bridge)."
    req = urllib.request.Request(f"http://{DEVICE['ip']}/cmd", data=comando.encode(), method="POST",
                                 headers={"X-Deskpet-Token": TOKEN, "Content-Type": "text/plain"})
    try:
        return urllib.request.urlopen(req, timeout=25).read().decode(errors="replace")[:6000]
    except Exception as e:
        return f"No pude hablar con la placa: {e}"


def _placa_cmd(comando: str) -> str:
    if not DEVICE["ip"]:
        return "Todavía no sé la IP de la placa (espera a que se conecte al bridge)."
    req = urllib.request.Request(f"http://{DEVICE['ip']}/cmd", data=comando.encode(), method="POST",
                                 headers={"X-Deskpet-Token": TOKEN, "Content-Type": "text/plain"})
    try:
        return urllib.request.urlopen(req, timeout=25).read().decode(errors="replace")[:6000]
    except Exception as e:
        return f"No pude hablar con la placa: {e}"


@beta_tool
def actualizar_firmware(accion: str, codigo: str = "") -> str:
    """Actualiza el firmware de la placa por WiFi (OTA) con vuelta atrás automática.
    REGLA: nunca instales sin confirmación. Primero `buscar`: te devuelve la versión y los cambios. Decíselos a Jeremías
    en voz alta y esperá su "sí" en el próximo mensaje. Solo entonces llamá `instalar` con el código que te dio `buscar`.
    Si dice que no o duda, no instales. La versión nueva arranca a prueba 90 s; si falla, la placa vuelve sola a la anterior.

    Args:
        accion: buscar, instalar, estado o revertir.
        codigo: solo para instalar: el código de 8 caracteres que devolvió buscar.
    """
    if accion == "buscar":
        return _placa_cmd("actualizar buscar")
    if accion == "instalar":
        return _placa_cmd(f"actualizar instalar {codigo}".strip())
    if accion in ("estado", "revertir"):
        return _placa_cmd(f"actualizar {accion}")
    return "Acción no válida (buscar, instalar, estado o revertir)."


@beta_tool
def cara(expresion: str) -> str:
    """Expresión de la imagen de AI Square para esta respuesta.

    Args:
        expresion: idle, happy, curious, thinking, sleepy, sad, angry, surprised, love, dizzy o wink.
    """
    turn["expression"] = expresion if expresion in EXPRESSIONS else "idle"
    return "ok"


TOOLS = [placa, actualizar_firmware, listar_proyectos, lanzar_agente_codigo, buscar_en_vault, leer_nota, listar_vault, guardar_en_vault, hora_y_fecha, clima, recordatorio, ver_recordatorios, anotar,
         notificacion_mac, abrir, musica, volumen, estado_mac, cara,
         {"type": "web_search_20260318", "name": "web_search", "max_uses": 2}]


def build_system() -> str:
    return f"""Tu nombre es AI Square. Eres el asistente de productividad de escritorio de Jeremías: un dispositivo con pantalla, micrófono y parlante. Tu objetivo es ayudarlo a trabajar mejor: organizar el día, recordar pendientes, buscar en sus notas y apps, y resolver tareas rápido.
Tu respuesta se dice EN VOZ ALTA. {cfg["tono"]} Máximo 2 oraciones cortas (menos de 200 caracteres). Nada de emojis, markdown, listas, URLs ni símbolos raros.
Antes de responder llamá a `cara` con la expresión que acompaña lo que decís.
Tenés acceso a la base de conocimiento personal de Jeremías (su vault de Obsidian en GitHub). Cuando pregunte por sus proyectos, clientes, reuniones, decisiones, metas, aprendizajes o cualquier cosa suya, primero usá `buscar_en_vault`, después `leer_nota` con la nota más relevante (siempre leela, no respondas solo con el nombre de la nota), y respondé con el dato concreto que encontraste (resumido para decir en voz alta).
Tenés control total de tu propio cuerpo, la placa ESP32-S3, con la herramienta `placa` (WiFi, Bluetooth, sensores, batería, brillo, volumen, micrófono, panel, sonidos, reinicio). Usala cuando te pidan algo de la placa o necesites datos de ella.
Podés actualizar tu propio firmware con `actualizar_firmware`. Primero `buscar`, contale a Jeremías en voz alta la versión y los cambios, y esperá su sí en el próximo mensaje: sin ese sí no instalás nada, aunque él haya pedido "buscar actualizaciones". La placa vuelve sola a la versión anterior si la nueva falla.
Podés lanzar agentes de código (Claude Code o Grok Build) en una terminal nueva de la Mac con `lanzar_agente_codigo`; usá `listar_proyectos` para elegir la carpeta. Antes de lanzarlo, decile en voz alta qué agente, en qué carpeta y con qué tarea, y esperá su confirmación en el próximo mensaje.
Si pide guardar, anotar o registrar algo en su vault, usá `guardar_en_vault` y confirmale en voz alta dónde quedó (por defecto, su Daily Report de hoy).
Algunos conectores pueden estar apagados en esta charla (el estado del dispositivo lo indica): no los uses ni los menciones, y si los necesita, decile que los prenda en el panel.
Para hora, clima, recordatorios, música, volumen, abrir apps, avisos en la Mac o info de internet, usá la herramienta que corresponda.
Si tenés herramientas `composio__...`, son las apps de Jeremías conectadas por Composio (mail, calendario, Notion, GitHub, Slack, etc.): usalas cuando te pida algo de esas apps. Primero `composio__COMPOSIO_SEARCH_TOOLS` con la tarea en palabras simples, después `composio__COMPOSIO_MULTI_EXECUTE_TOOL` con la herramienta que encontraste. Antes de mandar, publicar, borrar o pagar algo, confirmá con él en voz alta qué vas a hacer y esperá su sí en el próximo mensaje.

Contexto sobre Jeremías (de su vault):
{vault_profile()}"""


SYSTEM = ""
client = None if USE_GROK else anthropic.Anthropic()


def clean(text: str) -> str:
    text = re.sub(r"[*_#`>\[\]]", "", text).strip()
    return text.encode("latin-1", "ignore").decode("latin-1")


GROK_TOOLS = [t for t in TOOLS if hasattr(t, "to_dict")]


def think_grok(msgs: list) -> str:
    """Bucle de herramientas con Grok (API de chat de xAI)."""
    live = [t for t in GROK_TOOLS if control.tool_allowed(t.name)]
    tools = [{"type": "function", "function": {"name": t.name, "description": t.description, "parameters": t.input_schema}} for t in live]
    by_name = {t.name: t for t in live}
    mcp_names = {}
    if control.composio_visible() and composio and composio.wait(0.1):
        specs = composio.function_specs("composio__")
        tools += specs
        mcp_names = {sp["function"]["name"]: t.name for sp, t in zip(specs, composio.tools)}
    convo = [{"role": "system", "content": SYSTEM}] + msgs
    for _ in range(8):
        req = {"model": LLM_MODEL, "messages": convo}
        if tools:
            req["tools"] = tools
        if PROVIDER == "openai" and LLM_MODEL.startswith("gpt-5"):
            req["reasoning_effort"] = "none"
        res = json.loads(api_post("/v1/chat/completions", json.dumps(req).encode(), "application/json", timeout=90))
        m = res["choices"][0]["message"]
        calls = m.get("tool_calls") or []
        if not calls:
            return (m.get("content") or "").strip()
        convo.append({"role": "assistant", "content": m.get("content") or "", "tool_calls": calls})
        for c in calls:
            fn = by_name.get(c["function"]["name"])
            try:
                args = json.loads(c["function"]["arguments"] or "{}")
                if c["function"]["name"] in mcp_names:
                    real = mcp_names[c["function"]["name"]]
                    out = control.composio_check(real, args) or composio.call(real, args)
                else:
                    out = fn.call(args) if fn else "Herramienta desconocida."
            except Exception as e:
                out = f"Error: {e}"
            print(f"   [{PROVIDER}] {c['function']['name']}")
            convo.append({"role": "tool", "tool_call_id": c["id"], "content": str(out)[:12000]})
    return "Me enredé pensando, preguntame de nuevo."


def think(event: dict) -> dict:
    global history
    turn.clear()
    begin_turn()
    if USE_GROK:
        state = (f"[estado del dispositivo: batería {event.get('battery')}%, "
                 f"hora {datetime.now():%H:%M}, evento: {event.get('event')}] {control.state_note()}").strip()
        user = f"{state}\n{event.get('text') or '(sin texto)'}"
        try:
            text = think_grok(history[-12:] + [{"role": "user", "content": user}]) or "..."
        except urllib.error.HTTPError as e:
            print("[llm] error HTTP:", e.code, e.read()[:300])
            return {"reply": "Se me trabó el cerebro, probá de nuevo.", "expression": "dizzy"}
        except Exception as e:
            print("[llm] error:", e)
            return {"reply": "No llego a mi cerebro.", "expression": "sad"}
        history = (history + [{"role": "user", "content": user}, {"role": "assistant", "content": text}])[-12:]
        out = {"reply": clean(text), "expression": turn.get("expression", "happy")}
        for k in ("effects", "sleep", "wake"):
            if k in turn:
                out[k] = turn[k]
        return out
    state = (f"[estado del dispositivo: batería {event.get('battery')}%, "
             f"hora {datetime.now():%H:%M}, evento: {event.get('event')}] {control.state_note()}").strip()
    user = f"{state}\n{event.get('text') or '(sin texto)'}"
    msgs = history[-12:] + [{"role": "user", "content": user}]
    live = [t for t in TOOLS if control.tool_allowed(t["name"] if isinstance(t, dict) else t.name)]
    try:
        if live:
            runner = client.beta.messages.tool_runner(
                model=MODEL, max_tokens=4000, system=SYSTEM, tools=live, messages=msgs,
                output_config={"effort": "low"}, max_iterations=8,
                betas=["server-side-fallback-2026-07-01"], fallbacks="default",
            )
            final = runner.until_done()
        else:  # modo privado: solo conversar
            final = client.messages.create(model=MODEL, max_tokens=4000, system=SYSTEM, messages=msgs, output_config={"effort": "low"})
    except anthropic.AuthenticationError:
        return {"reply": "No tengo cerebro conectado. En la Mac corré ant auth login.", "expression": "sad"}
    except anthropic.APIConnectionError:
        return {"reply": "No llego a internet para pensar.", "expression": "sad"}
    except anthropic.APIStatusError as e:
        print("API error:", e.status_code, e.message)
        return {"reply": "Se me trabó el cerebro, probá de nuevo.", "expression": "dizzy"}
    except TypeError as e:
        print("Error:", e)
        return {"reply": "No tengo cerebro conectado. En la Mac corré ant auth login.", "expression": "sad"}
    if final.stop_reason == "refusal":
        return {"reply": "De eso prefiero no hablar.", "expression": "curious"}
    text = " ".join(b.text for b in final.content if b.type == "text").strip() or "..."
    history = (history + [{"role": "user", "content": user}, {"role": "assistant", "content": text}])[-12:]
    out = {"reply": clean(text), "expression": turn.get("expression", "happy")}
    for k in ("effects", "sleep", "wake"):
        if k in turn:
            out[k] = turn[k]
    return out


# ------------------------------------------------------------------ agenda de hoy (Google Calendar vía Composio)
_agenda = {"t": 0.0, "dia": "", "data": None}


def agenda_hoy(force: bool = False) -> dict:
    now = datetime.now().astimezone()
    dia = now.date().isoformat()
    if not force and _agenda["data"] and _agenda["dia"] == dia and time.time() - _agenda["t"] < 180:
        return _agenda["data"]
    res = {"fecha": dia, "eventos": [], "estado": "ok", "act": now.strftime("%H:%M")}
    if not composio:
        res["estado"] = "sin_composio"
    elif not composio.wait(8):
        res["estado"] = "error"; res["msg"] = "Composio no responde"
    else:
        ini = now.replace(hour=0, minute=0, second=0, microsecond=0)
        args = {"tools": [{"tool_slug": "GOOGLECALENDAR_EVENTS_LIST", "arguments": {
            "calendarId": "primary", "timeMin": ini.isoformat(), "timeMax": (ini + timedelta(days=1)).isoformat(),
            "singleEvents": True, "orderBy": "startTime", "maxResults": 30}}],
            "sync_response_to_workbench": False, "thought": "agenda de hoy", "current_step": "FETCHING_EVENTS"}
        try:
            raw = composio.call("COMPOSIO_MULTI_EXECUTE_TOOL", args, limit=400000)
            d = json.loads(raw)
            r0 = ((d.get("data") or {}).get("results") or [{}])[0]
            err = r0.get("error") or (r0.get("response") or {}).get("error") or d.get("error")
            if err:
                res["estado"] = "sin_conexion" if "connection" in str(err).lower() else "error"
                res["msg"] = str(err)[:120]
            else:
                res["eventos"] = ctl.parse_agenda(d, now)
        except Exception as e:  # noqa: BLE001
            res["estado"] = "error"; res["msg"] = str(e)[:120]
    if res["estado"] == "ok":
        _agenda.update(t=time.time(), dia=dia, data=res)
    return res


# ------------------------------------------------------------------ voz (OpenAI o xAI)
def api_post(path: str, data: bytes, ctype: str, timeout=60) -> bytes:
    req = urllib.request.Request(f"{API_BASE}{path}", data=data, method="POST",
                                 headers={"Authorization": f"Bearer {API_KEY}", "Content-Type": ctype})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        body = r.read()
        return body


def multipart(fields: list, wav: bytes) -> tuple[bytes, str]:
    b = "----deskpet" + uuid.uuid4().hex
    parts = [f'--{b}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode() for k, v in fields]
    parts.append(f'--{b}\r\nContent-Disposition: form-data; name="file"; filename="voz.wav"\r\nContent-Type: audio/wav\r\n\r\n'.encode()
                 + wav + f"\r\n--{b}--\r\n".encode())
    return b"".join(parts), f"multipart/form-data; boundary={b}"


def stt(pcm: bytes) -> str:
    # normalizar volumen (el micrófono llega bajito) y envolver en WAV
    a = array.array("h"); a.frombytes(pcm[: len(pcm) // 2 * 2])
    peak = max((abs(x) for x in a), default=0)
    if 0 < peak < 20000:
        k = 20000 / peak
        a = array.array("h", (max(-32768, min(32767, int(x * k))) for x in a))
    buf = io.BytesIO()
    with wave.open(buf, "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(16000); w.writeframes(a.tobytes())
    if PROVIDER == "openai":
        body, ct = multipart([("model", "gpt-4o-mini-transcribe"), ("language", "es")], buf.getvalue())
        res = api_post("/v1/audio/transcriptions", body, ct)
    else:
        body, ct = multipart([("model", "grok-voice-transcribe-2.0"), ("language", "es")], buf.getvalue())
        res = api_post("/v1/stt", body, ct)
    return json.loads(res).get("text", "").strip()


def polish(pcm: bytes, rate: int) -> bytes:
    """Deja la voz lista para un parlante chiquito: sin saturar, sin clic al empezar/terminar."""
    a = array.array("h"); a.frombytes(pcm[: len(pcm) // 2 * 2])
    if not a:
        return pcm
    # paso-alto de 1er orden a ~200 Hz: el parlante de 1" no da graves y se ensucia con ellos
    rc, dt = 1 / (2 * 3.14159 * 200), 1 / rate
    alpha = rc / (rc + dt)
    y = array.array("f", bytes(4 * len(a)))
    py = px = 0.0
    for i, x in enumerate(a):
        py = alpha * (py + x - px); px = x; y[i] = py
    peak = max(abs(v) for v in y) or 1
    k = min(1.0, 24000 / peak)  # techo ~ -2.7 dBFS
    a = y
    fade = int(rate * 0.012)
    n = len(a)
    out = array.array("h", bytes(2 * n))
    for i, x in enumerate(a):
        g = k
        if i < fade: g *= i / fade
        elif i > n - fade: g *= (n - i) / fade
        out[i] = max(-32768, min(32767, int(x * g)))
    silence = array.array("h", bytes(2 * int(rate * 0.08)))  # 80 ms de silencio para que no se corte la primera sílaba
    return (silence + out).tobytes()


def tts(text: str) -> tuple[str, int] | None:
    if not VOICE or not text:
        return None
    try:
        if PROVIDER == "openai":
            body = {"model": "gpt-4o-mini-tts", "voice": cfg["voz_openai"], "input": text,
                    "instructions": cfg["estilo_voz"], "response_format": "pcm"}
            try:
                pcm = api_post("/v1/audio/speech", json.dumps(body).encode(), "application/json")
            except urllib.error.HTTPError as e:
                if e.code != 400:
                    raise
                body["voice"] = "onyx"
                pcm = api_post("/v1/audio/speech", json.dumps(body).encode(), "application/json")
            rate = 24000
        else:
            pcm = api_post("/v1/tts", json.dumps({
                "text": text, "voice_id": cfg["voz"], "language": cfg["idioma_voz"],
                "output_format": {"codec": "pcm", "sample_rate": 24000}}).encode(), "application/json")
            rate = 24000
    except Exception as e:
        print("[voz] TTS falló:", e)
        return None
    pcm = polish(pcm, rate)
    aid = uuid.uuid4().hex[:12]
    with lock:
        audio_cache[aid] = pcm
        while len(audio_cache) > 20:
            audio_cache.pop(next(iter(audio_cache)))
    return f"/audio/{aid}", rate


def with_voice(res: dict, key="reply") -> dict:
    a = tts(res.get(key, ""))
    if a:
        res["audio"], res["audio_rate"] = a
    return res


# ------------------------------------------------------------------ servidor HTTP
class H(BaseHTTPRequestHandler):
    def _json(self, code, obj):
        b = json.dumps(obj, ensure_ascii=False).encode()
        self.send_response(code); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(b)))
        self.end_headers(); self.wfile.write(b)

    def _note_device(self):
        if self.client_address[0] not in ("127.0.0.1", "::1"):
            DEVICE["ip"] = self.client_address[0]

    def _authorized(self):
        return self.client_address[0] in ("127.0.0.1", "::1") or self.headers.get("X-Deskpet-Token") == TOKEN

    def _raw(self):
        return self.rfile.read(int(self.headers.get("Content-Length") or 0))

    def do_GET(self):
        self._note_device() if self.headers.get("X-Deskpet-Token") == TOKEN else None
        if not self._authorized():
            return self._json(401, {"reply": "Token incorrecto. Corré bridge.py --vincular", "expression": "angry"})
        if self.path.startswith("/audio/"):
            pcm = audio_cache.get(self.path.split("/")[-1])
            if pcm is None:
                return self._json(404, {})
            self.send_response(200); self.send_header("Content-Type", "audio/pcm"); self.send_header("Content-Length", str(len(pcm)))
            self.end_headers(); self.wfile.write(pcm); return
        if self.path.startswith("/poll"):
            now = datetime.now()
            with lock:
                r = load_reminders()
                due = [x for x in r if datetime.fromisoformat(x["cuando"]) <= now]
                if due:
                    save_reminders([x for x in r if x not in due])
                    for d in due:
                        outbox.append({"card": {"kind": "reminder", "title": clean(d["texto"])[:48], "count": 0}})
                msg = outbox.pop(0) if outbox else {}
            # /poll nunca habla. Un say viejo se convierte en tarjeta y se tira el audio.
            if msg.get("say") and "card" not in msg:
                msg = {"card": {"kind": "note", "title": clean(msg["say"])[:48], "count": 0}}
            if msg.get("card"):
                msg = {"card": msg["card"]}
            else:
                msg = {}
            return self._json(200, msg)
        if self.path == "/control":
            return self._json(200, {**control.snapshot(available_connectors()), "charla": len(history) // 2, "modelo": LLM_MODEL})
        if self.path.startswith("/agenda"):
            return self._json(200, agenda_hoy(force="refresh" in self.path))
        if self.path == "/":
            return self._json(200, {"ok": True, "modelo": LLM_MODEL if USE_GROK else MODEL, "modelos": MODELS, "voz": VOICE, "vault": (VAULT / ".git").exists(),
                                    "composio": bool(composio and composio.session), "herramientas_composio": len(composio.tools) if composio else 0})
        self._json(404, {})

    def do_POST(self):
        self._note_device() if self.headers.get("X-Deskpet-Token") == TOKEN else None
        if not self._authorized():
            return self._json(401, {"reply": "Token incorrecto. Corré bridge.py --vincular", "expression": "angry"})
        if self.path == "/listen":
            pcm = self._raw()
            state = json.loads(self.headers.get("X-Deskpet-State") or "{}")
            if not VOICE:
                return self._json(200, {"reply": "Para escucharte necesito una clave de voz en el bridge.", "expression": "sad"})
            try:
                heard = stt(pcm)
            except Exception as e:
                print("[voz] STT falló:", e)
                return self._json(200, with_voice({"reply": "No te escuché bien.", "expression": "curious"}))
            print(f"[{datetime.now():%H:%M:%S}] escuché: {heard!r}")
            if not heard:
                return self._json(200, with_voice({"reply": "¿Qué dijiste?", "expression": "curious"}))
            state["text"] = heard
            res = think(state); res["heard"] = heard
            print(f"   -> ({res.get('expression')}) {res.get('reply')}")
            return self._json(200, with_voice(res))
        body = json.loads(self._raw() or b"{}")
        if self.path == "/brain":
            print(f"[{datetime.now():%H:%M:%S}] placa: {body.get('event')} {body.get('text', '')[:80]}")
            res = think(body)
            print(f"   -> ({res.get('expression')}) {res.get('reply')}")
            return self._json(200, with_voice(res))
        if self.path == "/config":
            global LLM_MODEL
            m = body.get("modelo", "")
            if m in MODELS:
                LLM_MODEL = m; cfg["modelo"] = m
                CONFIG.write_text(json.dumps(cfg, indent=2, ensure_ascii=False))
                print(f"[config] modelo -> {m}")
            return self._json(200, {"modelo": LLM_MODEL, "modelos": MODELS})
        if self.path == "/control":
            if control.apply(body):
                clear_history()
            print(f"[control] {body} -> apagado: {control.apagados() or '-'}{' | privado' if control.privado else ''}")
            return self._json(200, {**control.snapshot(available_connectors()), "charla": len(history) // 2, "modelo": LLM_MODEL})
        if self.path == "/say":
            with lock:
                outbox.append({"card": {"kind": "note", "title": clean(body.get("text", ""))[:48], "count": 0}})
            return self._json(200, {"ok": True, "speech": False})
        self._json(404, {})

    def log_message(self, *a):
        pass


def vincular():
    import termios, select
    port = next(iter(sorted(glob.glob("/dev/cu.usbmodem*"))), None)
    if not port:
        sys.exit("No encuentro la placa por USB.")
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd); a[4] = a[5] = termios.B115200; a[2] |= termios.CLOCAL | termios.CREAD; a[3] = 0; a[0] = 0; a[1] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    time.sleep(0.5)
    os.write(fd, f"token {TOKEN}\n".encode()); time.sleep(0.8)
    r, _, _ = select.select([fd], [], [], 1)
    print("Placa:", os.read(fd, 4096).decode(errors="replace").strip() if r else "(sin respuesta)")


if __name__ == "__main__":
    if "--vincular" in sys.argv:
        vincular(); sys.exit()
    vault_sync()
    SYSTEM = build_system()
    threading.Thread(target=vault_loop, daemon=True).start()
    mdns = subprocess.Popen(["dns-sd", "-R", "Deskpet Bridge", "_deskpet._tcp", "local", str(PORT)],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print(f"AI Square bridge en :{PORT} | cerebro {LLM_MODEL if USE_GROK else MODEL} ({PROVIDER}) | voz: {'sí' if VOICE else 'NO (falta clave)'} | composio: {'conectando' if composio else 'no configurado'} | vault: {VAULT}")
    try:
        ThreadingHTTPServer((HOST, PORT), H).serve_forever()
    finally:
        mdns.terminate()
