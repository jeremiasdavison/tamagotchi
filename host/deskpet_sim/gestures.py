"""Gestos del CST816, con las mismas reglas que `handleTouch` en el firmware.

El eje Y crece hacia abajo. Un deslizamiento hacia abajo tiene dy positivo.
"""

from __future__ import annotations

from dataclasses import dataclass, field


@dataclass
class Pointer:
    """Estado del dedo. `panel` y `usage` los actualiza quien consume los eventos,
    igual que `panelOpen` / `usageOpen` en el firmware."""

    mic_enabled: bool = True
    panel_open: bool = False
    usage_open: bool = False
    info_open: bool = False
    boot_guard_ms: int = 4000
    _down: bool = False
    _x0: int = 0
    _y0: int = 0
    _x: int = 0
    _y: int = 0
    _samples: int = 0
    _start: int = 0
    _long: bool = False
    looking: bool = False
    events: list[str] = field(default_factory=list)

    def step(self, now_ms: int, down: bool, x: int = 0, y: int = 0) -> list[str]:
        if now_ms < self.boot_guard_ms:
            down = False
        out: list[str] = []
        if down:
            if not self._down:
                self._down = True
                self._x0 = self._x = x
                self._y0 = self._y = y
                self._start = now_ms
                self._long = False
                self._samples = 0
            self._x, self._y = x, y
            self._samples += 1
            if self.panel_open or self.usage_open or self.info_open:
                self.looking = False
                return out
            self.looking = True
            if (
                not self._long
                and now_ms - self._start > 450
                and abs(self._x - self._x0) < 18
                and abs(self._y - self._y0) < 18
            ):
                self._long = True
                out.append("listen_start" if self.mic_enabled else "mic_blocked")
            return out

        self.looking = False
        if not self._down:
            return out
        self._down = False
        dx = self._x - self._x0
        dy = self._y - self._y0
        dur = now_ms - self._start
        if self._samples < 3 or dur < 60:
            out.append("ghost")
            return out
        if self.panel_open:
            if self._samples >= 3 and dy < -60 and self._y0 > 120 and abs(dy) > 2 * abs(dx):
                out.append("panel_close")
            return out
        if self.usage_open:
            if self._samples >= 3 and dy > 60 and self._y0 < 120 and abs(dy) > 2 * abs(dx):
                out.append("usage_close")
            return out
        if self.info_open:
            # Deslizar a la izquierda, o un toque, cierra los avisos.
            if dx < -60 and abs(dx) > 2 * abs(dy):
                out.append("info_close")
            elif abs(dx) <= 40 and abs(dy) <= 40:
                out.append("info_close")
            return out
        if self._long:
            out.append("listen_stop")
            return out
        if self._y0 < 90 and dy > 60 and abs(dy) > 2 * abs(dx) and dur < 900:
            out.append("panel_open")
            return out
        if self._y0 > 150 and dy < -60 and abs(dy) > 2 * abs(dx) and dur < 900:
            out.append("usage_open")
            return out
        if dx > 60 and abs(dx) > 2 * abs(dy) and dur < 900:
            out.append("info_open")
            return out
        if abs(dx) > 40 or abs(dy) > 40:
            # El `wake()` por dy < -60 del firmware queda después de este return:
            # cualquier swipe con |dy| > 40 sale acá y nunca despierta.
            out.append("swipe_ignored")
            return out
        out.append("pat")
        return out


def tap(p: Pointer, now_ms: int, x: int = 120, y: int = 120, hold_ms: int = 120) -> list[str]:
    """Toque quieto con 4 muestras, suficiente para no caer en el filtro de fantasmas."""
    ev: list[str] = []
    for i in range(4):
        ev += p.step(now_ms + i * (hold_ms // 4), True, x, y)
    ev += p.step(now_ms + hold_ms, False, x, y)
    return ev


def swipe(p: Pointer, now_ms: int, x0: int, y0: int, x1: int, y1: int, dur_ms: int = 200) -> list[str]:
    ev: list[str] = []
    n = 6
    for i in range(n):
        t = i / (n - 1)
        ev += p.step(now_ms + int(dur_ms * t), True, round(x0 + (x1 - x0) * t), round(y0 + (y1 - y0) * t))
    ev += p.step(now_ms + dur_ms, False, x1, y1)
    return ev
