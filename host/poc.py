#!/usr/bin/env python3
"""Prueba de concepto sin la placa.

Arma la malla actual, cuenta primitivas, dibuja un frame a PNG y renderiza
las tres propuestas a 240x240 más una hoja de comparación.

Uso (desde host/):
    python3 -m pip install -r requirements.txt
    python3 -m pytest -q
    python3 poc.py
"""

from __future__ import annotations

import json
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from deskpet_sim.designs import Scene, cost_of, render
from deskpet_sim.expressions import Director
from deskpet_sim.gestures import Pointer, swipe, tap
from deskpet_sim.mesh import build_mesh, project_stats, render as render_mesh

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "docs" / "previews"
MODES = ("idle", "listening", "thinking", "alert")
NAMES = ("bolsillo", "modulo", "cristal")


def _save(arr: np.ndarray, path: Path) -> None:
    Image.fromarray(arr, "RGB").save(path)


def _script() -> list[str]:
    """Una sesión corta: basura de arranque, toque, panel, escucha."""
    p = Pointer()
    d = Director(base="sleep")
    log = []
    log.append("boot " + ",".join(tap(p, 500)) )
    d.base = "idle"
    ev = tap(p, 5000)
    if "pat" in ev:
        d.react("happy", 5000, 1500)
    log.append(f"tap -> {ev} cara={d.shown(5200)}")
    ev = swipe(p, 8000, 120, 40, 120, 160)
    log.append(f"swipe panel -> {ev}")
    p.panel_open = "panel_open" in ev
    closed = swipe(p, 10_000, 120, 200, 120, 90)
    log.append(f"cerrar panel -> {closed}")
    p.panel_open = False
    # En la cara, mantener el dedo quieto pasa el umbral de 450 ms.
    ev = []
    for i in range(8):
        ev += p.step(12_000 + i * 80, True, 120, 140)
    ev += p.step(13_000, False, 120, 140)
    listening = "listen_start" in ev
    log.append(f"long press -> {ev} cara={d.shown(12_600, listening=listening)}")
    return log


def _sheet(cells: list[tuple[str, np.ndarray]]) -> Image.Image:
    scale = 2
    label_h = 28
    cell = 240 * scale
    cols = 4
    rows = 3
    sheet = Image.new("RGB", (cols * cell, rows * (cell + label_h)), (20, 20, 20))
    draw = ImageDraw.Draw(sheet)
    for i, (caption, arr) in enumerate(cells):
        im = Image.fromarray(arr, "RGB").resize((cell, cell), Image.Resampling.NEAREST)
        c, r = i % cols, i // cols
        x, y = c * cell, r * (cell + label_h)
        sheet.paste(im, (x, y + label_h))
        draw.text((x + 8, y + 6), caption, fill=(230, 230, 230))
    return sheet


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    t0 = time.perf_counter()
    mesh = build_mesh(seed=1)
    build_s = time.perf_counter() - t0
    stats = project_stats(mesh)

    frames = {}
    host_render_s = {}
    for mode, kwargs in (
        ("idle", {}),
        ("listening", {"listening": True}),
        ("thinking", {"thinking": True}),
    ):
        t1 = time.perf_counter()
        img = render_mesh(mesh, **kwargs)
        host_render_s[mode] = round(time.perf_counter() - t1, 3)
        frames[("actual", mode)] = img
        _save(img, OUT / f"actual-{mode}.png")

    scenes = {}
    for name in NAMES:
        cost = cost_of(name)
        for mode in MODES:
            sc = Scene(
                name=name,
                mode=mode,
                mail_count=3 if mode == "alert" else 0,
                mail_title="factura",
                blink=False,
            )
            img = render(name, sc)
            scenes[(name, mode)] = img
            _save(img, OUT / f"{name}-{mode}.png")
        # un parpadeo, para mostrar que el reposo no redibuja la cara entera
        _save(render(name, Scene(name=name, mode="idle", blink=True)), OUT / f"{name}-blink.png")

    order = []
    for mode, label in (("idle", "reposo"), ("listening", "escucha"), ("thinking", "piensa")):
        order.append((f"actual · {label}", frames[("actual", mode)]))
        for name in NAMES:
            order.append((f"{name} · {label}", scenes[(name, mode)]))
    # la hoja es 4 columnas: actual + 3 diseños, 3 filas
    _sheet(order).save(OUT / "comparacion.png")

    report = {
        "display": {"width": 240, "height": 240, "color": "RGB565", "controller": "ST7789"},
        "mesh": {
            "seed": 1,
            "points": stats.points,
            "edges": stats.edges,
            "feature_edges": mesh.feature_edges,
            "fills_5x5": stats.fills,
            "lines": stats.lines,
            "gfx_calls": stats.gfx_calls,
            "clear_px": stats.clear_px,
            "spi_bytes_full_canvas": stats.spi_bytes,
            "trig_calls": stats.trig_calls,
            "strand_pair_checks": stats.strand_pair_checks,
            "budget_ms_if_5us_per_gfx_call": round(stats.budget_ms(5.0), 2),
            "budget_ms_if_30us_per_gfx_call": round(stats.budget_ms(30.0), 2),
            "frame_budget_ms_30fps": 33.33,
            "host_build_s": round(build_s, 3),
            "host_render_s": host_render_s,
            "note": "host_render_s es CPython, no la ESP32. El presupuesto en ms es un modelo: 0,05 µs/px de clear, N µs por fillRect o drawLine, 0,12 µs/byte de SPI.",
        },
        "designs": {
            name: {
                "shapes": cost_of(name).shapes,
                "dirty_spi_bytes": cost_of(name).dirty_spi_bytes,
                "full_spi_bytes": cost_of(name).full_spi_bytes,
                "budget_ms_dirty": round(cost_of(name).budget_ms(dirty=True), 2),
                "budget_ms_full_flush": round(cost_of(name).budget_ms(dirty=False), 2),
            }
            for name in NAMES
        },
        "session": _script(),
    }
    (OUT / "poc-report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2))
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
