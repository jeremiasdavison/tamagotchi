from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MAIN = (ROOT / "firmware" / "src" / "main.cpp").read_text()
FACE = (ROOT / "firmware" / "src" / "bolsillo.cpp").read_text()


def test_ring_is_the_default_and_other_faces_stay_available():
    # La imagen principal de AI Square es el anillo de partículas; la malla wireframe y Bolsillo siguen con "ui mesh|bolsillo".
    assert 'prefs.getString("ui", "ring")' in MAIN
    assert "UiMode uiMode = UI_RING" in MAIN
    assert 'arg == "ring"' in MAIN and 'arg == "mesh"' in MAIN and 'arg == "bolsillo"' in MAIN
    assert "bolsilloPaint" in MAIN
    assert "lv_obj_invalidate_area" in MAIN
    assert "EN CALMA" in FACE


def test_device_is_named_ai_square():
    assert 'NimBLEDevice::init("AI Square")' in MAIN
    assert 'WiFi.setHostname("ai-square")' in MAIN
    assert 'WiFi.softAP("AI-Square-Setup"' in MAIN
    # los identificadores del protocolo no se renombran: romperían la placa ya configurada
    assert 'prefs.begin("deskpet"' in MAIN
    assert "X-Deskpet-Token" in MAIN


def test_ring_core_has_no_hardware_dependencies():
    core = (ROOT / "firmware" / "src" / "ring.h").read_text()
    assert "Arduino" not in core and "esp_" not in core
    assert "ringRun" in core and "ringGenerate" in core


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
    assert "secureClient->setCACert(DESKPET_CA_ROOTS)" in MAIN  # un cliente TLS nuevo por pedido
    assert 'Authorization", String("Bearer ")' in MAIN
