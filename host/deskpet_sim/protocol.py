"""Contrato HTTP del bridge, sin red.

Replica la bandeja de `GET /poll` y la regla con la que el firmware decide
si un JSON "tiene algo para mostrar" (`deliver` en main.cpp). Un mensaje
que solo trae `card` hoy se descarta en la placa.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from datetime import datetime


LOCALHOST = ("127.0.0.1", "::1")


def authorized(ip: str, header: str | None, token: str) -> bool:
    return ip in LOCALHOST or header == token


def ingest_poll(msg: dict | None) -> dict:
    """Qué hace la placa con un cuerpo de GET /poll.

    Nunca hay voz. Una `card` sola se guarda. Si el JSON viejo trae `say`
    o `audio` (el bridge de la Mac antes hablaba los recordatorios), el
    texto pasa a ser una tarjeta y el audio se tira.
    """
    if not msg:
        return {"speech": False, "audio": False, "cards": [], "badge": False}
    cards: list[dict] = []
    card = msg.get("card")
    if isinstance(card, dict):
        cards.append({
            "kind": card.get("kind") or "note",
            "title": card.get("title") or card.get("summary") or "",
            "count": int(card.get("count") or 0),
        })
    else:
        text = msg.get("say") or msg.get("reply") or ""
        if text:
            cards.append({"kind": "note", "title": text, "count": 0})
    return {"speech": False, "audio": False, "cards": cards, "badge": bool(cards)}


def ingest_explicit(msg: dict) -> dict:
    """Respuesta a /listen o /brain: él preguntó, así que puede haber voz."""
    text = msg.get("say") or msg.get("reply") or ""
    return {"speech": bool(text or msg.get("audio")), "audio": bool(msg.get("audio"))}


@dataclass
class Bridge:
    token: str = "test-token"
    outbox: list[dict] = field(default_factory=list)
    reminders: list[dict] = field(default_factory=list)

    def say(self, text: str, expression: str = "happy", wake: bool = True, card: dict | None = None) -> None:
        """Encola un aviso mudo. `expression` y `wake` se ignoran: /poll no habla."""
        del expression, wake
        self.outbox.append({"card": card or {"kind": "note", "title": text, "count": 0}})

    def enqueue_card(self, card: dict, expression: str = "curious") -> None:
        del expression
        self.outbox.append({"card": card})

    def due_reminders(self, now: datetime) -> None:
        due = [r for r in self.reminders if r["cuando"] <= now]
        if not due:
            return
        self.reminders = [r for r in self.reminders if r not in due]
        for r in due:
            self.outbox.append({"card": {"kind": "reminder", "title": r["texto"], "count": 0}})

    def poll(self, now: datetime | None = None) -> dict:
        if now is not None:
            self.due_reminders(now)
        if not self.outbox:
            return {}
        return self.outbox.pop(0)
