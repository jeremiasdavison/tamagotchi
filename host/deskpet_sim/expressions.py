"""Prioridad de expresiones, igual que `renderFrame` del firmware.

Orden, de mayor a menor:
1. `listening` -> curious (también pisa a thinking)
2. `thinking` y no `speaking` -> thinking (pisa la expresión temporal)
3. expresión temporal, si no venció
4. expresión base (idle, o sleep si la pantalla está en reposo)
"""

from __future__ import annotations

from dataclasses import dataclass

NAMES = (
    "idle",
    "happy",
    "curious",
    "thinking",
    "sleepy",
    "sleep",
    "sad",
    "angry",
    "surprised",
    "love",
    "dizzy",
    "wink",
)


def normalize(name: str) -> str:
    n = (name or "").strip().lower()
    return n if n in NAMES else "idle"


@dataclass
class Director:
    base: str = "idle"
    temp: str = "idle"
    temp_until: int = 0

    def react(self, name: str, now_ms: int, duration_ms: int) -> None:
        self.temp = normalize(name)
        self.temp_until = now_ms + duration_ms

    def shown(self, now_ms: int, *, listening: bool = False, thinking: bool = False, speaking: bool = False) -> str:
        expr = self.temp if now_ms < self.temp_until else self.base
        if thinking and not speaking:
            expr = "thinking"
        if listening:
            expr = "curious"
        return expr
