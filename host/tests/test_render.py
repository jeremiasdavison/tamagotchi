import numpy as np

from deskpet_sim.designs import cost_of, render, Scene
from deskpet_sim.mesh import build_mesh, project_stats, render as render_mesh

FRAME_MS = 33.0


def test_mesh_is_a_full_screen_primitive_storm():
    mesh = build_mesh(seed=1)
    stats = project_stats(mesh)
    assert stats.points > 500
    assert stats.edges > 1000
    assert stats.lines > 400
    assert stats.fills > 200
    assert stats.clear_px == 240 * 240
    assert stats.spi_bytes == 240 * 240 * 2
    assert stats.trig_calls == 6
    # 5 µs por primitiva es optimista; 30 µs es un drawLine/fillRect corto de Arduino_GFX.
    assert stats.budget_ms(5.0) < stats.budget_ms(30.0)
    assert stats.budget_ms(30.0) > FRAME_MS
    assert stats.gfx_calls > 1500


def test_proposed_designs_stay_inside_a_frame_when_dirty_rects_are_used():
    for name in ("bolsillo", "modulo", "cristal"):
        cost = cost_of(name)
        assert cost.trig_calls == 0
        assert cost.dirty_spi_bytes < (240 * 240 * 2) // 2
        assert cost.budget_ms(dirty=True) < FRAME_MS
        # Mandar la pantalla entera sigue siendo más caro, y es lo que hace el canvas de hoy.
        assert cost.budget_ms(dirty=False) > cost.budget_ms(dirty=True)


def test_designs_are_240_and_actually_different():
    idle = Scene(name="t", mode="idle")
    frames = {name: render(name, idle) for name in ("bolsillo", "modulo", "cristal")}
    for img in frames.values():
        assert img.shape == (240, 240, 3)
        assert img.dtype == np.uint8
    # Fondos distintos: papel, negro, LCD.
    assert not np.array_equal(frames["bolsillo"], frames["modulo"])
    assert not np.array_equal(frames["modulo"], frames["cristal"])
    assert frames["bolsillo"][0, 0].tolist() != frames["cristal"][0, 0].tolist()


def test_unread_badge_is_a_few_orange_pixels():
    from deskpet_sim.designs import render as render_design

    plain = render_design("bolsillo", Scene(name="b", mode="idle", unread=0))
    marked = render_design("bolsillo", Scene(name="b", mode="idle", unread=2))
    diff = (plain != marked).any(axis=2)
    assert int(diff.sum()) < 200
    assert marked[12, 190].tolist() == [255, 106, 0]


def test_listening_changes_pixels():
    for name in ("bolsillo", "modulo", "cristal"):
        a = render(name, Scene(name=name, mode="idle"))
        b = render(name, Scene(name=name, mode="listening"))
        assert np.any(a != b)


def test_mesh_frame_is_a_240_image():
    img = render_mesh(build_mesh(1), listening=False, thinking=False)
    assert img.shape == (240, 240, 3)
    # No es un plano: la malla escribe píxeles distintos del degradado.
    assert len(np.unique(img.reshape(-1, 3), axis=0)) > 8
