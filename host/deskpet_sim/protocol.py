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


def firmware_will_deliver(msg: dict) -> bool:
    """True si `deliver()` marcaría resReady. No mira `card`."""
    reply = msg.get("reply") or msg.get("say") or ""
    expr = msg.get("expression") or ""
    effects = msg.get("effects") or {}
    return bool(
        reply
        or expr
        or effects.get("hunger")
        or effects.get("energy")
        or effects.get("mood")
        or msg.get("sleep")
        or msg.get("wake")
    )


@dataclass
class Bridge:
    token: str = "test-token"
    outbox: list[dict] = field(default_factory=list)
    reminders: list[dict] = field(default_factory=list)

    def say(self, text: str, expression: str = "happy", wake: bool = True, card: dict | None = None) -> None:
        item = {"say": text, "expression": expression, "wake": wake}
        if card:
            item["card"] = card
        self.outbox.append(item)

    def enqueue_card(self, card: dict, expression: str = "curious") -> None:
        """Aviso silencioso. El firmware actual lo tira si no hay say/expression útiles.
        Con expression != "" sí cambia la cara, pero no dibuja la tarjeta."""
        self.outbox.append({"expression": expression, "card": card, "wake": False})

    def due_reminders(self, now: datetime) -> None:
        due = [r for r in self.reminders if r["cuando"] <= now]
        if not due:
            return
        self.reminders = [r for r in self.reminders if r not in due]
        for r in due:
            self.outbox.append({"say": "Le recuerdo: " + r["texto"], "expression": "surprised", "wake": True})

    def poll(self, now: datetime | None = None) -> dict:
        if now is not None:
            self.due_reminders(now)
        if not self.outbox:
            return {}
        return self.outbox.pop(0)
