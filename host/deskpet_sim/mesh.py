"""Malla de la cara actual y el costo de dibujarla.

Es el mismo campo de distancia y la misma grilla que `buildMesh` /
`drawSilhouette` en firmware/src/main.cpp. La semilla fija el azar para
que el PNG sea repetible; en la placa `esp_random()` cambia la malla
en cada arranque.
"""

from __future__ import annotations

import math
import random
from dataclasses import dataclass, field

import numpy as np

SW = SH = 240
MP_MAX = 1150
E_MAX = 3600

W_BG_TOP = np.array([11, 19, 36], np.float32)
W_BG_BOT = np.array([4, 8, 17], np.float32)
W_LINE = np.array([120, 165, 225], np.float32)
W_HOT = np.array([225, 238, 255], np.float32)
K_ACC = np.array([245, 196, 24], np.float32)


def gau(du: float, dv: float, sx: float, sy: float) -> float:
    a = du / sx
    b = dv / sy
    q = a * a + b * b
    if q > 12:
        return 0.0
    return math.exp(-0.5 * q)


def head_z(u: float, v: float) -> tuple[float, float]:
    z = -1.0
    ell = 2.0
    A = 0.6 * (1 - 0.22 * max(0.0, v - 0.25))
    B = 0.86
    e = (u / A) * (u / A) + ((v + 0.02) / B) * ((v + 0.02) / B)
    if e < 1:
        ell = e
        z = math.sqrt(1 - e) * 0.55
        for s in (-1, 1):
            z -= gau(u - s * 0.25, v + 0.1, 0.12, 0.07) * 0.17
            z += gau(u - s * 0.25, v + 0.09, 0.085, 0.03) * 0.06
            z += gau(u - s * 0.24, v + 0.24, 0.16, 0.035) * 0.09
            z += gau(abs(u) - 0.31, v - 0.12, 0.12, 0.1) * 0.04
            z += gau(abs(u) - 0.33, v - 0.55, 0.12, 0.09) * 0.04
        z += gau(u, v - 0.02, 0.055, 0.16) * 0.21
        z += gau(u, v - 0.17, 0.08, 0.05) * 0.13
        z -= gau(abs(u) - 0.065, v - 0.21, 0.025, 0.02) * 0.05
        z += gau(u, v - 0.355, 0.12, 0.022) * 0.035
        z += gau(u, v - 0.43, 0.11, 0.026) * 0.04
        z -= gau(u, v - 0.39, 0.13, 0.01) * 0.07
        z += gau(u, v - 0.64, 0.16, 0.07) * 0.07
    if v > 0.45 and abs(u) < 0.32:
        zn = math.sqrt(max(0.0, 1 - (u / 0.32) * (u / 0.32))) * 0.28
        if zn > z:
            z = zn
            ell = max((u / 0.32) * (u / 0.32), (v - 0.45) / 0.75)
    return z, ell


@dataclass
class Mesh:
    u: list[float] = field(default_factory=list)
    v: list[float] = field(default_factory=list)
    z: list[float] = field(default_factory=list)
    nx: list[float] = field(default_factory=list)
    ny: list[float] = field(default_factory=list)
    nz: list[float] = field(default_factory=list)
    ell: list[float] = field(default_factory=list)
    edges: list[tuple[int, int]] = field(default_factory=list)
    feature_edges: int = 0

    @property
    def points(self) -> int:
        return len(self.u)


def _add_pt(mesh: Mesh, u: float, v: float) -> int:
    if mesh.points >= MP_MAX:
        return -1
    z, ell = head_z(u, v)
    if z < 0:
        return -1
    e1 = head_z(u + 0.01, v)[0]
    e2 = head_z(u - 0.01, v)[0]
    e3 = head_z(u, v + 0.01)[0]
    e4 = head_z(u, v - 0.01)[0]
    gx = e1 - e2
    gy = e3 - e4
    nx = -gx / 0.02
    ny = -gy / 0.02
    nn = math.sqrt(nx * nx + ny * ny + 1)
    mesh.u.append(u)
    mesh.v.append(v)
    mesh.z.append(z)
    mesh.nx.append(nx / nn)
    mesh.ny.append(ny / nn)
    mesh.nz.append(1 / nn)
    mesh.ell.append(ell)
    return mesh.points - 1


def _edge(mesh: Mesh, a: int, b: int) -> None:
    if a >= 0 and b >= 0 and len(mesh.edges) < E_MAX:
        mesh.edges.append((a, b))


def _stroke(mesh: Mesh, fn, p: float, n: int) -> None:
    prev = -1
    for i in range(n + 1):
        u, v = fn(i / n, p)
        k = _add_pt(mesh, u, v)
        if k >= 0:
            _edge(mesh, prev, k)
            prev = k


def _lid(t, s):
    x = t * 2 - 1
    return s * 0.25 + x * 0.095, -0.085 + 0.022 * (1 - x * x)


def _lash(t, s):
    x = t * 2 - 1
    return s * 0.25 + x * 0.085, -0.10 + 0.01 * (1 - x * x)


def _brow(t, s):
    x = t * 2 - 1
    return s * (0.25 + x * 0.12), -0.24 - 0.03 * (1 - x * x) + (0.01 if s * x < 0 else 0)


def _nose(t, s):
    return s * 0.035 * t, -0.08 + t * 0.27


def _nostril(t, s):
    a = t * 3.0
    return s * (0.045 + 0.035 * math.sin(a)), 0.2 + 0.02 * math.cos(a)


def _lip_u(t, s):
    x = t * 2 - 1
    return x * 0.13, 0.375 - 0.012 * math.cos(x * math.pi) + 0.01 * x * x


def _lip_l(t, s):
    x = t * 2 - 1
    return x * 0.11, 0.405 + 0.03 * (1 - x * x)


def _jaw(t, s):
    a = -2.6 + t * 2.2
    A = 0.6 * (1 - 0.22 * max(0.0, 0.86 * math.sin(a) - 0.25))
    return s * abs(math.cos(a)) * A * 0.985, 0.86 * math.sin(a) * 0.985 - 0.02


def build_mesh(seed: int = 1) -> Mesh:
    rng = random.Random(seed)
    mesh = Mesh()
    for s in (-1, 1):
        _stroke(mesh, _lid, s, 14)
        _stroke(mesh, _lash, s, 12)
        _stroke(mesh, _brow, s, 16)
        _stroke(mesh, _nose, s, 10)
        _stroke(mesh, _nostril, s, 8)
    _stroke(mesh, _lip_u, 0, 22)
    _stroke(mesh, _lip_l, 0, 18)
    for s in (-1, 1):
        _stroke(mesh, _jaw, s, 40)
    mesh.feature_edges = len(mesh.edges)
    sp = 0.046
    gc, gr = 32, 46
    gi = [[-1] * gc for _ in range(gr)]
    for r in range(gr):
        for c in range(gc):
            u = -0.72 + c * sp + rng.uniform(-0.3, 0.3) * sp
            v = -0.93 + r * sp + rng.uniform(-0.3, 0.3) * sp
            gi[r][c] = _add_pt(mesh, u, v)
    for r in range(gr):
        for c in range(gc):
            p0 = gi[r][c]
            if p0 < 0:
                continue
            if c + 1 < gc:
                _edge(mesh, p0, gi[r][c + 1])
            if r + 1 < gr:
                _edge(mesh, p0, gi[r + 1][c])
            if r + 1 < gr and c + 1 < gc:
                if rng.randrange(2):
                    _edge(mesh, p0, gi[r + 1][c + 1])
                elif gi[r][c + 1] >= 0:
                    _edge(mesh, gi[r][c + 1], gi[r + 1][c])
    return mesh


@dataclass
class FrameStats:
    points: int
    edges: int
    fills: int
    lines: int
    clear_px: int
    spi_bytes: int
    trig_calls: int
    strand_pair_checks: int

    @property
    def gfx_calls(self) -> int:
        return self.fills + self.lines

    def budget_ms(self, us_per_call: float, spi_us_per_byte: float = 0.12) -> float:
        """Modelo de presupuesto, no una medición en la placa.

        us_per_call es el costo supuesto de un fillRect o drawLine de Arduino_GFX.
        5 µs es optimista, 30 µs es conservador para llamadas virtuales cortas.
        El SPI asume ~0,12 µs/byte (80 MHz teóricos son 0,1 µs/byte, sin el overhead de transacción).
        """
        clear_us = self.clear_px * 0.05
        spi_us = self.spi_bytes * spi_us_per_byte
        return (clear_us + self.gfx_calls * us_per_call + spi_us) / 1000.0


def project_stats(mesh: Mesh) -> FrameStats:
    """Cuenta primitivas de un frame en reposo, sin rasterizar."""
    fills, lines = _shade(mesh, listening=False, thinking=False)
    return FrameStats(
        points=mesh.points,
        edges=len(mesh.edges),
        fills=fills,
        lines=lines,
        clear_px=SW * SH,
        spi_bytes=SW * SH * 2,
        trig_calls=6,
        strand_pair_checks=70 * 69 // 2,
    )


def _shade(mesh: Mesh, *, listening: bool, thinking: bool, phase: float = 0.4) -> tuple[int, int]:
    """Devuelve (fills, lines) aplicando los mismos umbrales que drawSilhouette."""
    yaw = math.sin(phase * 0.35) * 0.06
    pitch = 0.0
    roll = 0.0
    cyw, syw = math.cos(yaw), math.sin(yaw)
    cp, sp = math.cos(pitch), math.sin(pitch)
    crl, srl = math.cos(roll), math.sin(roll)
    lx, ly, lz = -0.25, -0.45, 0.86
    bright = 1.0
    R = 100.0
    psx = []
    psy = []
    pb = []
    for i in range(mesh.points):
        x = mesh.u[i] * R
        y = mesh.v[i] * R
        z = mesh.z[i] * R * 1.3
        x1 = x * cyw + z * syw
        z1 = -x * syw + z * cyw
        y1 = y * cp - z1 * sp
        z2 = y * sp + z1 * cp
        x2 = x1 * crl - y1 * srl
        y2 = x1 * srl + y1 * crl
        persp = 1 + z2 / 900.0
        psx.append(120 + x2 * persp)
        psy.append(112 + y2 * persp)
        nx = mesh.nx[i] * cyw + mesh.nz[i] * syw
        nz = -mesh.nx[i] * syw + mesh.nz[i] * cyw
        ny = mesh.ny[i] * cp - nz * sp
        nz = mesh.ny[i] * sp + nz * cp
        diff = max(0.0, nx * lx + ny * ly + nz * lz)
        rim = (mesh.ell[i] - 0.8) * 3.0 if mesh.ell[i] > 0.8 else 0.0
        pb.append(max(0.0, min(1.0, (0.05 + diff * diff + rim * 0.5) * bright)))
    fills = 0
    for i in range(mesh.points):
        f = max(0.0, min(1.0, (1.05 - mesh.v[i]) / 0.45)) * pb[i]
        if f > 0.12:
            fills += 1
    lines = 0
    feat = mesh.feature_edges
    for k, (a, b) in enumerate(mesh.edges):
        dx = psx[a] - psx[b]
        dy = psy[a] - psy[b]
        if dx * dx + dy * dy > 700:
            continue
        br = (pb[a] + pb[b]) * 0.5
        fade = max(0.0, min(1.0, (1.05 - max(mesh.v[a], mesh.v[b])) / 0.45))
        if k < feat:
            br = max(br, 0.62 + 0.3 * br)
        br *= fade
        if br < 0.04:
            continue
        lines += 1
    return fills, lines


def _mix(a, b, t):
    t = max(0.0, min(1.0, t))
    return a * (1 - t) + b * t


def render(mesh: Mesh, *, listening: bool = False, thinking: bool = False, phase: float = 1.2) -> np.ndarray:
    """Un frame RGB 240x240. Lento en CPython: es el costo del algoritmo, no el de la placa."""
    img = np.empty((SH, SW, 3), np.uint8)
    ys = np.linspace(0, 1, SH, dtype=np.float32)[:, None]
    grad = W_BG_TOP * (1 - ys) + W_BG_BOT * ys
    img[:] = grad.astype(np.uint8)

    yaw = math.sin(phase * 0.35) * 0.06
    cyw, syw = math.cos(yaw), math.sin(yaw)
    cp, sp = 1.0, 0.0
    crl, srl = 1.0, 0.0
    warm = 0.55 if listening else (0.0 if not thinking else 0.0)
    line_rgb = _mix(W_LINE, K_ACC, warm)
    lx, ly, lz = -0.25, -0.45, 0.86
    R = 100.0
    n = mesh.points
    psx = [0] * n
    psy = [0] * n
    pb = [0.0] * n
    bright = 1.0
    for i in range(n):
        x = mesh.u[i] * R
        y = mesh.v[i] * R
        z = mesh.z[i] * R * 1.3
        x1 = x * cyw + z * syw
        z1 = -x * syw + z * cyw
        y1 = y * cp - z1 * sp
        z2 = y * sp + z1 * cp
        x2 = x1 * crl - y1 * srl
        y2 = x1 * srl + y1 * crl
        persp = 1 + z2 / 900.0
        psx[i] = int(120 + x2 * persp)
        psy[i] = int(112 + y2 * persp)
        nx = mesh.nx[i] * cyw + mesh.nz[i] * syw
        nz = -mesh.nx[i] * syw + mesh.nz[i] * cyw
        ny = mesh.ny[i] * cp - nz * sp
        nz = mesh.ny[i] * sp + nz * cp
        diff = max(0.0, nx * lx + ny * ly + nz * lz)
        rim = (mesh.ell[i] - 0.8) * 3.0 if mesh.ell[i] > 0.8 else 0.0
        pb[i] = max(0.0, min(1.0, (0.05 + diff * diff + rim * 0.5) * bright))

    for i in range(n):
        f = max(0.0, min(1.0, (1.05 - mesh.v[i]) / 0.45)) * pb[i]
        if f <= 0.12:
            continue
        col = _mix(W_BG_BOT, line_rgb, f * f * 0.3)
        x0 = psx[i] - 2
        y0 = psy[i] - 2
        if x0 >= SW or y0 >= SH or x0 + 5 <= 0 or y0 + 5 <= 0:
            continue
        img[max(0, y0) : min(SH, y0 + 5), max(0, x0) : min(SW, x0 + 5)] = col.astype(np.uint8)

    feat = mesh.feature_edges
    t = phase
    for k, (a, b) in enumerate(mesh.edges):
        dx = psx[a] - psx[b]
        dy = psy[a] - psy[b]
        if dx * dx + dy * dy > 700:
            continue
        br = (pb[a] + pb[b]) * 0.5
        fade = max(0.0, min(1.0, (1.05 - max(mesh.v[a], mesh.v[b])) / 0.45))
        if k < feat:
            br = max(br, 0.62 + 0.3 * br)
        br *= fade
        if br < 0.04:
            continue
        if thinking:
            ph = math.sin(t * 4 - mesh.v[a] * 6)
            if ph > 0.85:
                br = min(1.0, br + 0.5)
        if br > 0.7:
            col = _mix(line_rgb, W_HOT, (br - 0.7) * 3.3)
        else:
            col = _mix(W_BG_BOT, line_rgb, 0.15 + br * 1.2)
        _line(img, psx[a], psy[a], psx[b], psy[b], col.astype(np.uint8))
    return img


def _line(img: np.ndarray, x0: int, y0: int, x1: int, y1: int, color: np.ndarray) -> None:
    dx = abs(x1 - x0)
    dy = abs(y1 - y0)
    sx = 1 if x0 < x1 else -1
    sy = 1 if y0 < y1 else -1
    err = dx - dy
    h, w = img.shape[:2]
    # Tope: las aristas largas ya se filtraron. Igual cortamos por las dudas.
    for _ in range(80):
        if 0 <= x0 < w and 0 <= y0 < h:
            img[y0, x0] = color
        if x0 == x1 and y0 == y1:
            return
        e2 = 2 * err
        if e2 > -dy:
            err -= dy
            x0 += sx
        if e2 < dx:
            err += dx
            y0 += sy
