"""Centro de control de AI Square: qué conectores ve el agente en esta charla, modo privado y agenda de hoy.

Todo vive en memoria y es por charla: un cambio dura hasta "Nueva charla" o hasta 30 minutos sin hablarle,
salvo que se lo deje fijo (mantener apretado el interruptor en la placa). Solo lo fijo se guarda en disco.
"""
from __future__ import annotations
import json, threading, time
from datetime import datetime

IDLE_RESET = 30 * 60  # segundos sin hablarle: la charla se da por terminada y vuelve todo a lo normal

# Cada conector cubre herramientas propias del bridge (`tools`) y/o acciones de Composio por prefijo de slug (`slugs`).
# "apps" es el cajón de "cualquier otra app" y recibe todo slug que no encaje en los demás.
GROUPS = [
    {"id": "vault", "n": "Vault", "d": "tus notas en GitHub",
     "tools": {"buscar_en_vault", "leer_nota", "listar_vault", "guardar_en_vault"}, "slugs": ()},
    {"id": "gmail", "n": "Gmail", "d": "correo", "tools": set(), "slugs": ("GMAIL_",)},
    {"id": "calendario", "n": "Calendario", "d": "Google Calendar", "tools": set(), "slugs": ("GOOGLECALENDAR_",)},
    {"id": "granola", "n": "Granola", "d": "reuniones", "tools": set(), "slugs": ("GRANOLA",)},
    {"id": "apps", "n": "Otras apps", "d": "Notion, GitHub, Slack...", "tools": set(), "slugs": None},
    {"id": "web", "n": "Web", "d": "búsqueda en internet", "tools": {"web_search"}, "slugs": ()},
    {"id": "mac", "n": "Mac", "d": "música, volumen, apps",
     "tools": {"musica", "volumen", "abrir", "estado_mac", "notificacion_mac"}, "slugs": ()},
    {"id": "agentes", "n": "Agentes", "d": "Claude Code en la Mac",
     "tools": {"listar_proyectos", "lanzar_agente_codigo"}, "slugs": ()},
]
BY_ID = {g["id"]: g for g in GROUPS}
COMPOSIO_IDS = ("gmail", "calendario", "granola", "apps")
# Meta-herramientas de Composio que ejecutan código o llamadas libres: dependen del cajón "apps".
COMPOSIO_FREE = {"COMPOSIO_PROXY_EXECUTE", "COMPOSIO_REMOTE_BASH_TOOL", "COMPOSIO_REMOTE_WORKBENCH"}

# Perfiles: qué se apaga con cada uno. "todo" lo enciende todo.
PROFILES = {
    "todo": set(),
    "foco": {"gmail", "web", "agentes"},
}


def toolkit_of(slug: str) -> str:
    """Conector al que pertenece un slug de Composio (GMAIL_FETCH_EMAILS -> gmail)."""
    up = (slug or "").upper()
    for g in GROUPS:
        if g["slugs"] and any(up.startswith(p) for p in g["slugs"]):
            return g["id"]
    return "apps"


class Control:
    def __init__(self, fixed_off=(), save=None):
        self._lock = threading.RLock()
        self.fixed = set(i for i in fixed_off if i in BY_ID)  # apagados que se quedan así entre charlas
        self.off = set(self.fixed)
        self.privado = False
        self.perfil = ""
        self.reanudados: list[str] = []  # conectores que se prendieron de nuevo desde el último turno
        self.last = time.time()
        self._save = save or (lambda fixed: None)

    # ---- vida de la charla
    def touch(self):
        with self._lock:
            self.last = time.time()

    def expired(self) -> bool:
        with self._lock:
            return time.time() - self.last > IDLE_RESET and (self.privado or self.off - self.fixed or self.perfil)

    def reset(self):
        """Nueva charla: vuelve todo a lo normal, salvo lo fijo."""
        with self._lock:
            self.off = set(self.fixed)
            self.privado = False
            self.perfil = ""
            self.last = time.time()

    # ---- cambios desde la placa
    def set(self, cid: str, on: bool, fijo: bool = False):
        if cid not in BY_ID:
            return
        with self._lock:
            antes = set(self.fixed)
            if on:
                if cid in self.off and BY_ID[cid]["n"] not in self.reanudados:
                    self.reanudados.append(BY_ID[cid]["n"])
                self.off.discard(cid); self.fixed.discard(cid)
            else:
                self.off.add(cid)
                if fijo:
                    self.fixed.add(cid)
                else:
                    self.fixed.discard(cid)
            if self.fixed != antes:
                self._save(sorted(self.fixed))
            self.perfil = ""

    def set_privado(self, v: bool):
        with self._lock:
            self.privado = bool(v)
            self.perfil = "privado" if v else ""

    def set_perfil(self, name: str) -> bool:
        with self._lock:
            if name == "privado":
                self.privado = True; self.perfil = "privado"
                return True
            if name not in PROFILES:
                return False
            self.privado = False
            self.off = set(self.fixed) | PROFILES[name]
            self.perfil = "" if name == "todo" else name
            return True

    # ---- consultas del agente
    def is_on(self, cid: str) -> bool:
        with self._lock:
            return not self.privado and cid not in self.off

    def tool_allowed(self, name: str) -> bool:
        """Herramienta propia del bridge: ¿la ve el agente en esta charla?"""
        with self._lock:
            if self.privado:
                return False
            for g in GROUPS:
                if name in g["tools"]:
                    return g["id"] not in self.off
            return True  # hora, clima, recordatorios, cara, placa... siempre

    def composio_visible(self) -> bool:
        with self._lock:
            return not self.privado and any(c not in self.off for c in COMPOSIO_IDS)

    def composio_check(self, tool: str, args: dict) -> str | None:
        """None si se puede ejecutar; si no, el motivo para devolverle al modelo."""
        with self._lock:
            if self.privado:
                return "Estamos en modo privado: no puedo usar herramientas."
            if tool in COMPOSIO_FREE:
                if "apps" in self.off:
                    return "Las otras apps están apagadas en esta charla."
                return None
            if tool == "COMPOSIO_MULTI_EXECUTE_TOOL":
                blocked = []
                for t in (args or {}).get("tools") or []:
                    cid = toolkit_of(str(t.get("tool_slug", "")))
                    if cid in self.off and BY_ID[cid]["n"] not in blocked:
                        blocked.append(BY_ID[cid]["n"])
                if blocked:
                    return f"{', '.join(blocked)} está apagado en esta charla. Avisale a Jeremías que lo prenda en el panel si lo necesita."
            return None

    def apagados(self) -> list[str]:
        with self._lock:
            return [BY_ID[c]["n"] for c in (c["id"] for c in GROUPS) if c in self.off]

    def state_note(self) -> str:
        """Línea que se le pasa al modelo con cada turno."""
        with self._lock:
            if self.privado:
                self.reanudados = []
                return "[modo privado: no tenés herramientas, solo conversá]"
            ap = self.apagados()
            nota = f"[apagado en esta charla: {', '.join(ap)}]" if ap else ""
            if self.reanudados:
                # el historial puede traer "no puedo": hay que decirle que ahora sí
                nota = (nota + f" [ahora SÍ están disponibles: {', '.join(self.reanudados)}; usalos si hace falta, aunque antes hayas dicho que no]").strip()
                self.reanudados = []
            return nota

    def snapshot(self, available: set | None = None) -> dict:
        with self._lock:
            left = max(0, IDLE_RESET - (time.time() - self.last))
            temp = bool(self.privado or self.off - self.fixed)
            return {
                "conectores": [
                    {"id": g["id"], "n": g["n"], "d": g["d"], "on": g["id"] not in self.off, "fijo": g["id"] in self.fixed}
                    for g in GROUPS if available is None or g["id"] in available
                ],
                "privado": self.privado,
                "perfil": self.perfil,
                "expira_min": int(left // 60) if temp else 0,
            }

    def apply(self, body: dict) -> bool:
        """Aplica un pedido POST /control. Devuelve True si pidió charla nueva (el bridge borra el historial)."""
        nueva = False
        if body.get("accion") == "nueva":
            self.reset(); nueva = True
        if "perfil" in body:
            if self.set_perfil(str(body["perfil"])):
                nueva = True  # cambiar de perfil corta el hilo anterior
        if "privado" in body:
            if bool(body["privado"]) != self.privado:
                nueva = True
            self.set_privado(bool(body["privado"]))
        if "set" in body:
            self.set(str(body["set"]), bool(body.get("on", True)), bool(body.get("fijo", False)))
        self.touch()
        return nueva


# ------------------------------------------------------------------ agenda de hoy
def _find_items(x):
    """Busca la lista de eventos (dicts con 'start') dentro de la respuesta de Composio, sin importar cómo la envuelva."""
    if isinstance(x, dict):
        for k in ("items", "events"):
            v = x.get(k)
            if isinstance(v, list) and any(isinstance(e, dict) and "start" in e for e in v):
                return v
        for v in x.values():
            r = _find_items(v)
            if r is not None:
                return r
    elif isinstance(x, list):
        for v in x:
            r = _find_items(v)
            if r is not None:
                return r
    return None


def _when(d: dict, tz):
    s = d.get("dateTime")
    if s:
        return datetime.fromisoformat(s.replace("Z", "+00:00")).astimezone(tz), False
    if d.get("date"):
        return datetime.fromisoformat(d["date"]).replace(tzinfo=tz), True
    return None, False


def parse_agenda(raw, day: datetime, limit: int = 12) -> list[dict]:
    """Eventos de ese día, ordenados. Descarta cancelados y rechazados. Todo el día va primero."""
    if isinstance(raw, str):
        try:
            raw = json.loads(raw)
        except ValueError:
            return []
    items = _find_items(raw) or []
    tz = day.tzinfo
    out = []
    for e in items:
        if not isinstance(e, dict) or e.get("status") == "cancelled":
            continue
        if any(a.get("self") and a.get("responseStatus") == "declined" for a in e.get("attendees") or []):
            continue
        ini, allday = _when(e.get("start") or {}, tz)
        fin, _ = _when(e.get("end") or {}, tz)
        if not ini:
            continue
        if allday:
            # un evento de todo el día cubre [inicio, fin): fin es exclusivo
            if not (ini.date() <= day.date() < (fin or ini).date() or ini.date() == day.date()):
                continue
        elif ini.date() != day.date():
            continue
        out.append({
            "h": "" if allday else ini.strftime("%H:%M"),
            "f": "" if allday or not fin else fin.strftime("%H:%M"),
            "t": (e.get("summary") or "(sin título)").strip()[:80],
            "l": (e.get("location") or "").strip()[:60],
            "dia": allday,
            "_o": (0, "") if allday else (1, ini.isoformat()),
        })
    out.sort(key=lambda v: v["_o"])
    for v in out:
        v.pop("_o")
    return out[:limit]
