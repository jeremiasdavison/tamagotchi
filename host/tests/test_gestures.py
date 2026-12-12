from deskpet_sim.gestures import Pointer, swipe, tap


def test_tap_is_a_pat():
    p = Pointer()
    ev = tap(p, 5000)
    assert ev == ["pat"]


def test_boot_garbage_is_ignored():
    p = Pointer()
    ev = tap(p, 1000)
    assert ev == []


def test_ghost_touch_is_dropped():
    p = Pointer()
    ev = p.step(5000, True, 120, 120)
    ev += p.step(5020, False, 120, 120)
    assert ev == ["ghost"]


def test_swipe_down_from_the_top_opens_the_panel():
    p = Pointer()
    ev = swipe(p, 5000, 120, 30, 120, 140)
    assert "panel_open" in ev
    assert "pat" not in ev


def test_swipe_up_from_the_bottom_opens_usage():
    p = Pointer()
    ev = swipe(p, 5000, 120, 200, 120, 80)
    assert "usage_open" in ev


def test_upward_swipe_outside_the_usage_zone_does_not_wake():
    # El firmware tiene un wake() para dy < -60 que nunca corre:
    # el return de "otros deslizamientos" está antes y |dy| > 40 ya salió.
    p = Pointer()
    ev = swipe(p, 5000, 120, 140, 120, 60)
    assert ev[-1] == "swipe_ignored"
    assert "usage_open" not in ev


def test_long_press_listens_and_release_stops():
    p = Pointer()
    ev = []
    for i in range(8):
        ev += p.step(5000 + i * 80, True, 120, 120)
    assert "listen_start" in ev
    ev += p.step(5800, False, 120, 120)
    assert ev[-1] == "listen_stop"


def test_long_press_with_mic_off_does_not_listen():
    p = Pointer(mic_enabled=False)
    ev = []
    for i in range(8):
        ev += p.step(5000 + i * 80, True, 100, 100)
    assert "mic_blocked" in ev
    assert "listen_start" not in ev


def test_panel_closes_with_an_upward_swipe_from_below():
    p = Pointer(panel_open=True)
    ev = swipe(p, 5000, 120, 200, 120, 80)
    assert ev == ["panel_close"] or ev[-1] == "panel_close"


def test_tap_while_panel_is_open_does_not_pat():
    p = Pointer(panel_open=True)
    assert tap(p, 5000) == []


def test_swipe_right_opens_info():
    p = Pointer()
    ev = swipe(p, 5000, 30, 120, 180, 130)
    assert ev[-1] == "info_open"
    assert "pat" not in ev


def test_swipe_left_or_tap_closes_info():
    p = Pointer(info_open=True)
    assert swipe(p, 5000, 200, 120, 40, 120)[-1] == "info_close"
    p2 = Pointer(info_open=True)
    assert tap(p2, 5000) == ["info_close"]


def test_long_press_does_not_listen_while_info_is_open():
    p = Pointer(info_open=True)
    ev = []
    for i in range(8):
        ev += p.step(5000 + i * 80, True, 120, 120)
    assert "listen_start" not in ev
