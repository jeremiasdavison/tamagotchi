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
    poll = bridge.split('if self.path.startswith("/poll")', 1)[1].split('if self.path == "/control"', 1)[0]
    assert "with_voice" not in poll


def test_swipe_right_opens_info_and_https_bridge_is_supported():
    assert "setInfo(true)" in MAIN
    assert "infoOpen" in MAIN
    assert 'cfgBridge.startsWith("https://")' in MAIN
    assert "secureClient->setCACert(DESKPET_CA_ROOTS)" in MAIN  # un cliente TLS nuevo por pedido
    assert 'Authorization", String("Bearer ")' in MAIN


def test_usage_panel_is_gone_and_control_panel_replaces_it():
    assert "setUsage" not in MAIN and "usageWanted" not in MAIN and "/usage" not in MAIN
    for needle in ("setControl(true)", '"/control"', '"/agenda"', "ctlOpen", "agendaWanted"):
        assert needle in MAIN, needle


def test_power_policy_scales_work_down_when_idle():
    # radio: ahorro máximo solo en reposo; despierta, mínimo (el máximo hacía tardar ~2,5 s cada conexión TLS)
    assert "wifiPsMax = p >= PW_DIM" in MAIN
    assert "WiFi.setSleep(wifiPsMax ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM)" in MAIN
    assert "setCpuFrequencyMhz(80)" in MAIN and "setCpuFrequencyMhz(240)" in MAIN
    assert "frameMs" in MAIN and "imuMs" in MAIN and "pollMs" in MAIN
    assert "if (!screenOff && !frozen && now - lastFrame >= frameMs)" in MAIN


def test_rest_state_is_static_and_makes_no_requests():
    assert "bool frozen = pw == PW_DIM" in MAIN and "!frozen" in MAIN
    assert "pollMs = 0; infoMs = 0" in MAIN and "else if (pollMs && " in MAIN
    assert "WiFi.mode(WIFI_OFF)" in MAIN and "pollNow" in MAIN
    assert "wifiSleep = (p == PW_OFF) && (!charging || forceOff)" in MAIN


def test_worker_connection_is_reused_and_tls_uses_psram():
    # una sola conexión TLS al Worker, reutilizada (con reintento si estaba cerrada) y con sus buffers en PSRAM
    assert "HTTPClient httpB;" in MAIN and "HTTPClient http;" not in MAIN
    assert "http.setReuse(true)" in MAIN and "if (code < 0 && tlsReusado)" in MAIN
    assert "mbedtls_platform_set_calloc_free(tlsCalloc, heap_caps_free)" in MAIN


def test_wifi_boot_fast_path():
    # al arrancar: intento inmediato a la última red buena (canal y router guardados, sin escanear)
    assert "bool wifiRapido()" in MAIN and "WiFi.begin(ssid.c_str(), pass.c_str(), ch, bssid)" in MAIN
    assert "if (primera) { primera = false; if (wifiRapido())" in MAIN and "wifiRecordar();" in MAIN
    assert "bleDeferred" in MAIN
