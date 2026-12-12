from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MAIN = (ROOT / "firmware" / "src" / "main.cpp").read_text()
FACE = (ROOT / "firmware" / "src" / "bolsillo.cpp").read_text()


def test_mesh_is_the_default_and_bolsillo_stays_available():
    # La malla wireframe es la cara que eligió Jeremías (sin ojos); Bolsillo queda con "ui bolsillo".
    assert 'prefs.getString("ui", "mesh")' in MAIN
    assert "UiMode uiMode = UI_MESH" in MAIN
    assert 'arg == "bolsillo"' in MAIN
    assert "bolsilloPaint" in MAIN
    assert "lv_obj_invalidate_area" in MAIN
    assert "EN CALMA" in FACE


def test_poll_is_silent_and_keeps_a_standalone_card():
    assert 'deliver(d, true)' in MAIN
    assert "if (proactive) return" in MAIN
    assert 'd["card"].is<JsonObject>()' in MAIN
    assert "pushInfo" in MAIN


def test_mac_bridge_poll_does_not_attach_voice():
    bridge = (ROOT / "bridge" / "bridge.py").read_text()
    poll = bridge.split('if self.path.startswith("/poll")', 1)[1].split('if self.path == "/usage"', 1)[0]
    assert "with_voice" not in poll


def test_swipe_right_opens_info_and_https_bridge_is_supported():
    assert "setInfo(true)" in MAIN
    assert "infoOpen" in MAIN
    assert 'cfgBridge.startsWith("https://")' in MAIN
    assert "secureClient.setCACert" in MAIN
    assert 'Authorization", String("Bearer ")' in MAIN
