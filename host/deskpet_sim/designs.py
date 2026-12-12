"""Tres caras de reemplazo, dibujadas a 240x240 sin antialiasing.

Cada una declara cuántos bytes del framebuffer cambia en un frame quieto
(parpadeo o punto de estado), que es el dato que importa para el SPI.
"""

from __future__ import annotations

from dataclasses import dataclass

import numpy as np

SW = SH = 240

# 5x7, ancho variable. Solo mayúsculas, dígitos y unos signos.
_G = {
    " ": ["000", "000", "000", "000", "000", "000", "000"],
    ":": ["0", "1", "0", "0", "1", "0", "0"],
    ".": ["00", "00", "00", "00", "00", "11", "11"],
    "-": ["00000", "00000", "00000", "11111", "00000", "00000", "00000"],
    "0": ["01110", "10001", "10011", "10101", "11001", "10001", "01110"],
    "1": ["00100", "01100", "00100", "00100", "00100", "00100", "01110"],
    "2": ["01110", "10001", "00001", "00110", "01000", "10000", "11111"],
    "3": ["11110", "00001", "00001", "01110", "00001", "00001", "11110"],
    "4": ["00010", "00110", "01010", "10010", "11111", "00010", "00010"],
    "5": ["11111", "10000", "11110", "00001", "00001", "10001", "01110"],
    "6": ["01110", "10000", "10000", "11110", "10001", "10001", "01110"],
    "7": ["11111", "00001", "00010", "00100", "01000", "01000", "01000"],
    "8": ["01110", "10001", "10001", "01110", "10001", "10001", "01110"],
    "9": ["01110", "10001", "10001", "01111", "00001", "00001", "01110"],
    "A": ["01110", "10001", "10001", "11111", "10001", "10001", "10001"],
    "B": ["11110", "10001", "10001", "11110", "10001", "10001", "11110"],
    "C": ["01111", "10000", "10000", "10000", "10000", "10000", "01111"],
    "D": ["11110", "10001", "10001", "10001", "10001", "10001", "11110"],
    "E": ["11111", "10000", "10000", "11110", "10000", "10000", "11111"],
    "F": ["11111", "10000", "10000", "11110", "10000", "10000", "10000"],
    "G": ["01111", "10000", "10000", "10111", "10001", "10001", "01111"],
    "H": ["10001", "10001", "10001", "11111", "10001", "10001", "10001"],
    "I": ["111", "010", "010", "010", "010", "010", "111"],
    "J": ["00111", "00010", "00010", "00010", "00010", "10010", "01100"],
    "K": ["10001", "10010", "10100", "11000", "10100", "10010", "10001"],
    "L": ["10000", "10000", "10000", "10000", "10000", "10000", "11111"],
    "M": ["10001", "11011", "10101", "10101", "10001", "10001", "10001"],
    "N": ["10001", "11001", "10101", "10011", "10001", "10001", "10001"],
    "O": ["01110", "10001", "10001", "10001", "10001", "10001", "01110"],
    "P": ["11110", "10001", "10001", "11110", "10000", "10000", "10000"],
    "R": ["11110", "10001", "10001", "11110", "10100", "10010", "10001"],
    "S": ["01111", "10000", "10000", "01110", "00001", "00001", "11110"],
    "T": ["11111", "00100", "00100", "00100", "00100", "00100", "00100"],
    "U": ["10001", "10001", "10001", "10001", "10001", "10001", "01110"],
    "V": ["10001", "10001", "10001", "10001", "01010", "01010", "00100"],
    "W": ["10001", "10001", "10001", "10101", "10101", "10101", "01010"],
    "Y": ["10001", "10001", "01010", "00100", "00100", "00100", "00100"],
    "Z": ["11111", "00001", "00010", "00100", "01000", "10000", "11111"],
}


def blank(rgb: tuple[int, int, int]) -> np.ndarray:
    img = np.empty((SH, SW, 3), np.uint8)
    img[:] = rgb
    return img


def rect(img: np.ndarray, x: int, y: int, w: int, h: int, rgb: tuple[int, int, int]) -> None:
    if w <= 0 or h <= 0:
        return
    x0, y0 = max(0, x), max(0, y)
    x1, y1 = min(SW, x + w), min(SH, y + h)
    if x0 < x1 and y0 < y1:
        img[y0:y1, x0:x1] = rgb


def circle(img: np.ndarray, cx: int, cy: int, r: int, rgb: tuple[int, int, int]) -> None:
    r2 = r * r
    y0, y1 = max(0, cy - r), min(SH, cy + r + 1)
    x0, x1 = max(0, cx - r), min(SW, cx + r + 1)
    yy, xx = np.ogrid[y0:y1, x0:x1]
    mask = (xx - cx) ** 2 + (yy - cy) ** 2 <= r2
    img[y0:y1, x0:x1][mask] = rgb


def text(img: np.ndarray, x: int, y: int, s: str, rgb: tuple[int, int, int], scale: int = 1) -> int:
    cursor = x
    for ch in s:
        g = _G.get(ch, _G.get(ch.upper(), _G[" "]))
        h = len(g)
        w = len(g[0])
        for row, bits in enumerate(g):
            for col, bit in enumerate(bits):
                if bit == "1":
                    rect(img, cursor + col * scale, y + row * scale, scale, scale, rgb)
        cursor += (w + 1) * scale
    return cursor


def text_width(s: str, scale: int = 1) -> int:
    w = 0
    for ch in s:
        g = _G.get(ch, _G.get(ch.upper(), _G[" "]))
        w += (len(g[0]) + 1) * scale
    return max(0, w - scale)


@dataclass
class Scene:
    name: str
    mode: str  # idle | listening | thinking | alert
    hour: int = 9
    minute: int = 41
    battery: int = 76
    wifi: bool = True
    bridge: bool = True
    volume: int = 75
    mic: bool = True
    blink: bool = False
    mail_count: int = 0
    mail_title: str = ""
    unread: int = 0

    @property
    def clock(self) -> str:
        return f"{self.hour:02d}:{self.minute:02d}"


@dataclass
class DesignCost:
    name: str
    # Bytes SPI si se manda toda la pantalla, como hace hoy lv_obj_invalidate del canvas.
    full_spi_bytes: int
    # Bytes si solo se manda el rectángulo que realmente cambió (parpadeo / un dígito).
    dirty_spi_bytes: int
    # Primitivas grandes (rects, círculos, glifos). Cero líneas de malla.
    shapes: int
    trig_calls: int = 0

    def budget_ms(self, us_per_shape: float = 8.0, spi_us_per_byte: float = 0.12, *, dirty: bool = True) -> float:
        spi = self.dirty_spi_bytes if dirty else self.full_spi_bytes
        return (self.shapes * us_per_shape + spi * spi_us_per_byte) / 1000.0


def _brackets(img, color, inset=8, arm=16, t=2):
    # cuatro esquinas, como el modo escucha actual, pero de un trazo
    rect(img, inset, inset, arm, t, color)
    rect(img, inset, inset, t, arm, color)
    rect(img, SW - inset - arm, inset, arm, t, color)
    rect(img, SW - inset - t, inset, t, arm, color)
    rect(img, inset, SH - inset - t, arm, t, color)
    rect(img, inset, SH - inset - arm, t, arm, color)
    rect(img, SW - inset - arm, SH - inset - t, arm, t, color)
    rect(img, SW - inset - t, SH - inset - arm, t, arm, color)


def render_bolsillo(sc: Scene) -> np.ndarray:
    """Playdate (1 bit, márgenes grandes) + un solo acento naranja de Flipper."""
    paper = (244, 241, 232)
    ink = (12, 12, 12)
    orange = (255, 106, 0)
    img = blank(paper)
    # barra de estado: hora y batería, sin íconos de fuente proporcional
    text(img, 8, 8, sc.clock, ink, 2)
    # pila de 4 barras, estilo barra de estado de Flipper
    bx = SW - 28
    rect(img, bx, 10, 16, 8, ink)
    rect(img, bx + 1, 11, 14, 6, paper)
    rect(img, bx + 16, 12, 2, 4, ink)
    filled = max(1, round(12 * sc.battery / 100))
    rect(img, bx + 2, 12, filled, 4, ink)
    rect(img, bx - 10, 11, 6, 6, orange if sc.bridge else ink)
    if sc.unread:
        rect(img, 188, 10, 8, 8, orange)

    cx, cy, r = 120, 122, 58
    listening = sc.mode == "listening"
    thinking = sc.mode == "thinking"
    body = ink if not listening else orange
    hole = paper
    circle(img, cx, cy, r, body)
    circle(img, cx, cy, r - 3, paper if not listening else (20, 16, 12))

    eye_y = cy - 8
    if sc.blink and sc.mode == "idle":
        rect(img, cx - 28, eye_y, 16, 3, body)
        rect(img, cx + 12, eye_y, 16, 3, body)
    elif thinking:
        rect(img, cx - 28, eye_y - 6, 16, 10, body)
        rect(img, cx + 14, eye_y - 2, 14, 10, body)
    elif sc.mode == "alert":
        circle(img, cx - 18, eye_y, 8, body)
        circle(img, cx + 18, eye_y, 8, body)
    else:
        rect(img, cx - 28, eye_y - 8, 16, 18, body)
        rect(img, cx + 12, eye_y - 8, 16, 18, body)
        if not listening:
            rect(img, cx - 24, eye_y - 4, 6, 6, hole)
            rect(img, cx + 16, eye_y - 4, 6, 6, hole)

    if sc.mode == "alert":
        rect(img, cx - 10, cy + 16, 20, 8, body)
    elif listening:
        circle(img, cx, cy + 18, 6, body)
    else:
        rect(img, cx - 14, cy + 18, 28, 4, body)

    if thinking:
        # Tres puntos siempre visibles. El activo es un pixel más grande.
        for i, dx in enumerate((-18, 0, 18)):
            s = 5 if i == (sc.minute % 3) else 3
            rect(img, cx + dx - s // 2, cy + r + 12, s, s, ink)

    if sc.mode == "listening":
        _brackets(img, orange, inset=6, arm=14, t=3)
    if sc.mode == "alert" and sc.mail_count:
        # Franja abajo, fuera de la cara. No tapa la boca.
        banner = f"{sc.mail_count} MAILS"
        rect(img, 20, 200, 200, 24, ink)
        bw = text_width(banner, 2)
        text(img, (SW - bw) // 2, 206, banner, paper, 2)
    else:
        label = {"idle": "EN CALMA", "listening": "ESCUCHA", "thinking": "PIENSA", "alert": "AVISO"}[sc.mode]
        tw = text_width(label, 2)
        text(img, (SW - tw) // 2, 206, label, ink, 2)
    return img


def render_modulo(sc: Scene) -> np.ndarray:
    """Grilla de puntos al estilo OP-1 / Nothing. Un acento, el amarillo de Deskpet."""
    bg = (14, 14, 14)
    dot = (38, 38, 38)
    ink = (236, 236, 232)
    amber = (245, 196, 24)
    img = blank(bg)
    # matriz de puntos apagados: el "papel" del aparato
    ys = np.arange(6, SH, 8)
    xs = np.arange(6, SW, 8)
    img[np.ix_(ys, xs)] = dot

    text(img, 10, 8, "DESKPET", amber, 1)
    side = "WIFI" if sc.wifi else "----"
    text(img, SW - 10 - text_width(side, 1), 8, side, ink, 1)

    # hora grande, alineada a la grilla
    clk = sc.clock
    cw = text_width(clk, 4)
    text(img, (SW - cw) // 2, 28, clk, ink, 4)

    # cara: solo se prenden puntos de la matriz
    def lamp(gx: int, gy: int, color):
        # 3x3 sobre la grilla de 8: se lee como un punto, no como un píxel suelto
        x = 6 + gx * 8 - 1
        y = 6 + gy * 8 - 1
        rect(img, x, y, 3, 3, color)

    eye = amber if sc.mode == "listening" else ink
    eye_rows = (12, 13, 14) if not (sc.blink and sc.mode == "idle") else (14,)
    for gy in eye_rows:
        for gx in (9, 10, 11, 17, 18, 19):
            lamp(gx, gy, eye)
    if sc.mode == "thinking":
        for gx in (9, 10):
            lamp(gx, 12, bg)  # mira hacia un lado: apaga media pupila izquierda ya dibujada
        lamp(8, 11, eye)
    mouth_y = 18
    span = range(11, 18) if sc.mode != "alert" else range(12, 17)
    for gx in span:
        lamp(gx, mouth_y, amber if sc.mode == "alert" else ink)
    if sc.mode == "listening":
        lamp(14, 17, amber)
        lamp(14, 19, amber)
    if sc.mode == "thinking":
        for i, gx in enumerate((12, 14, 16)):
            lamp(gx, 20, amber if i == 1 else ink)

    # tres datos, una línea. Nada de tarjetas.
    mic = "MIC" if sc.mic else "MIC-"
    foot = f"{mic}  VOL {sc.volume}"
    text(img, 10, 214, foot, amber if sc.mode == "listening" else ink, 1)
    if sc.battery >= 0:
        b = f"{sc.battery}%"
        text(img, SW - 10 - text_width(b, 1), 214, b, ink, 1)
    if sc.mode == "alert" and sc.mail_count:
        msg = f"{sc.mail_count} SIN LEER"
        rect(img, 0, 188, SW, 16, bg)
        text(img, 10, 191, msg, amber, 1)
    return img


# segmentos de un dígito de 7 segmentos: a b c d e f g
_SEG = {
    "0": "1111110",
    "1": "0110000",
    "2": "1101101",
    "3": "1111001",
    "4": "0110011",
    "5": "1011011",
    "6": "1011111",
    "7": "1110000",
    "8": "1111111",
    "9": "1111011",
    "-": "0000001",
}


def _hseg(img, x, y, length, t, rgb):
    # punta biselada, look de cristal líquido
    rect(img, x + t // 2, y, length - t, t, rgb)


def _vseg(img, x, y, length, t, rgb):
    rect(img, x, y + t // 2, t, length - t, rgb)


def seg_digit(img, x, y, ch: str, on, off, length=22, t=4):
    bits = _SEG.get(ch, "0000000")
    half = length

    def piece(bit, draw):
        draw(on, t) if bit == "1" else draw(off, max(1, t // 3))

    piece(bits[0], lambda c, th: _hseg(img, x, y, length, th, c))
    piece(bits[1], lambda c, th: _vseg(img, x + length - t, y, half, th, c))
    piece(bits[2], lambda c, th: _vseg(img, x + length - t, y + half, half, th, c))
    piece(bits[3], lambda c, th: _hseg(img, x, y + 2 * half - t, length, th, c))
    piece(bits[4], lambda c, th: _vseg(img, x, y + half, half, th, c))
    piece(bits[5], lambda c, th: _vseg(img, x, y, half, th, c))
    piece(bits[6], lambda c, th: _hseg(img, x, y + half - t // 2, length, th, c))


def render_cristal(sc: Scene) -> np.ndarray:
    """LCD STN tipo Casio, con la cara como estado (Pwnagotchi): cambia poco."""
    paper = (186, 199, 158)
    ink = (28, 40, 22)
    # Los segmentos apagados existen, pero mucho más finos: si tienen el mismo
    # grosor que los prendidos, cada dígito se lee como un 8.
    ghost = (168, 184, 146)
    img = blank(paper)
    rect(img, 0, 0, SW, 6, ghost)
    rect(img, 0, SH - 6, SW, 6, ghost)

    # reloj de segmentos. Los segmentos apagados se ven, como en un Casio.
    digits = sc.clock.replace(":", "")
    x = 28
    for i, ch in enumerate(digits):
        seg_digit(img, x, 18, ch, ink, ghost, length=28, t=5)
        x += 40
        if i == 1:
            rect(img, x - 6, 30, 4, 4, ink)
            rect(img, x - 6, 48, 4, 4, ink)
            x += 8

    # cara. Ojos grandes, pocos frames. No hay malla.
    def eye(cx, cy, wide: bool):
        if sc.blink and sc.mode == "idle":
            rect(img, cx - 16, cy, 32, 4, ink)
            return
        if sc.mode == "thinking":
            rect(img, cx - 18, cy - 4, 28, 8, ink)
            return
        if wide or sc.mode == "alert":
            circle(img, cx, cy, 14, ink)
            circle(img, cx, cy, 5, paper)
            return
        # reposo: párpado a media asta
        circle(img, cx, cy + 2, 12, ink)
        rect(img, cx - 14, cy - 16, 28, 14, paper)

    eye(78, 128, sc.mode == "listening")
    eye(162, 128, sc.mode == "listening")
    if sc.mode == "thinking":
        # los dos ojos miran al mismo lado
        rect(img, 64, 122, 10, 8, paper)
        rect(img, 148, 122, 10, 8, paper)

    if sc.mode == "listening":
        circle(img, 120, 168, 8, ink)
    elif sc.mode == "alert":
        rect(img, 96, 164, 48, 6, ink)
    elif sc.mode == "thinking":
        rect(img, 100, 166, 40, 4, ink)
    else:
        # sonrisa de tres segmentos
        rect(img, 100, 164, 10, 4, ink)
        rect(img, 110, 168, 20, 4, ink)
        rect(img, 130, 164, 10, 4, ink)

    cap = {"idle": "REPOSO", "listening": "OYENDO", "thinking": "EN ESO", "alert": "LLEGO ALGO"}[sc.mode]
    text(img, 10, 206, cap, ink, 2)
    if not sc.bridge:
        text(img, 150, 206, "SIN RED", ink, 1)
    elif sc.mail_count and sc.mode == "alert":
        note = f"{sc.mail_count}"
        text(img, 200, 206, note, ink, 2)
    return img


DESIGNS = {
    "bolsillo": render_bolsillo,
    "modulo": render_modulo,
    "cristal": render_cristal,
}


def cost_of(name: str) -> DesignCost:
    """Presupuesto del renderer propuesto, no del canvas LVGL actual.

    El parpadeo de Bolsillo cabe en una franja de ~40 px.
    Módulo prende o apaga un puñado de puntos de 1 px, más la hora una vez por minuto.
    Cristal redibuja los ojos (~40x30 x2) y deja el reloj quieto hasta el minuto.
    """
    full = SW * SH * 2
    if name == "bolsillo":
        return DesignCost(name, full, dirty_spi_bytes=40 * SW * 2, shapes=24)
    if name == "modulo":
        return DesignCost(name, full, dirty_spi_bytes=16 * 8 * 2, shapes=40)
    if name == "cristal":
        return DesignCost(name, full, dirty_spi_bytes=50 * 120 * 2, shapes=36)
    raise KeyError(name)


def render(name: str, sc: Scene) -> np.ndarray:
    return DESIGNS[name](sc)
