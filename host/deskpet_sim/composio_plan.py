"""Qué puede leer el bridge de la cuenta Composio, y con qué ritmo.

Los slugs y el estado de conexión salen de la cuenta al 2026-12-11.
Este módulo no llama a Composio: solo decide la próxima lectura.
"""

from __future__ import annotations

from dataclasses import dataclass, field

# Activas ese día. Drive, Calendar y Notion aparecieron en la búsqueda y NO tenían cuenta.
CONNECTED = ("gmail", "github", "granola_mcp")
NOT_CONNECTED = ("googledrive", "googlecalendar", "notion")

# Lecturas permitidas en el lazo proactivo. Nada de enviar, borrar ni pagar.
GMAIL_COUNT = {
    "toolkit": "gmail",
    "tool": "GMAIL_GET_LABEL",
    "arguments": {"id": "UNREAD", "user_id": "me"},
}
GMAIL_LATEST = {
    "toolkit": "gmail",
    "tool": "GMAIL_FETCH_EMAILS",
    "arguments": {
        "query": "is:unread",
        "user_id": "me",
        "verbose": False,
        "include_payload": False,
        "max_results": 1,
    },
}
GRANOLA_MEETINGS = {
    "toolkit": "granola_mcp",
    "tool": "GRANOLA_MCP_LIST_MEETINGS",
    "arguments": {},
    "note": "El schema completo no vino en la búsqueda. Resolver argumentos con list_tools antes de llamar.",
}

VOICE_COOLDOWN_S = 30 * 60
GMAIL_EVERY_S = 5 * 60
GRANOLA_EVERY_S = 15 * 60


@dataclass
class ProactiveState:
    last_gmail: float = -1e9
    last_granola: float = -1e9
    last_unread: int | None = None
    last_spoken: float = -1e9
    enabled: bool = True


@dataclass
class ProactivePlan:
    reads: list[dict] = field(default_factory=list)
    speak: bool = False
    reason: str = ""


def quiet_hour(hour_local: int) -> bool:
    """Misma ventana de noche que `petTick`: 23 a 7."""
    return hour_local >= 23 or hour_local < 7


def plan(
    *,
    now_s: float,
    hour_local: int,
    state: ProactiveState,
    unread_changed: bool = False,
) -> ProactivePlan:
    if not state.enabled:
        return ProactivePlan(reason="apagado")
    if quiet_hour(hour_local):
        return ProactivePlan(reason="horario de sueño")
    reads: list[dict] = []
    if now_s - state.last_gmail >= GMAIL_EVERY_S:
        reads.append(dict(GMAIL_COUNT))
        if unread_changed or state.last_unread is None:
            reads.append(dict(GMAIL_LATEST))
    if now_s - state.last_granola >= GRANOLA_EVERY_S:
        reads.append(dict(GRANOLA_MEETINGS))
    speak = bool(reads) and (now_s - state.last_spoken) >= VOICE_COOLDOWN_S
    why = "lectura" if reads else "todavía no toca"
    if reads and not speak:
        why = "tarjeta muda: la voz habló hace poco"
    return ProactivePlan(reads=reads, speak=speak, reason=why)


def card_from_unread(count: int, subject: str = "") -> dict:
    """Texto corto, sin cuerpo del mail ni direcciones."""
    title = " ".join(subject.split())[:48]
    return {"kind": "mail", "count": int(count), "title": title}
