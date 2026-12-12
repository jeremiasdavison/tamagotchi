import json
from pathlib import Path

from deskpet_sim.composio_plan import (
    CONNECTED,
    NOT_CONNECTED,
    ProactiveState,
    card_from_unread,
    plan,
    quiet_hour,
)
from deskpet_sim.cursor_agent import (
    create_body,
    project_chat_body,
    summarize_for_device,
    verify_webhook,
)

ROOT = Path(__file__).resolve().parents[2]


def test_create_agent_never_pushes_to_the_base_branch():
    body = create_body("arreglá el panel", "https://github.com/jeremiasdavison/tamagotchi", "main")
    assert body["workOnCurrentBranch"] is False
    assert body["autoCreatePR"] is True
    assert body["repos"][0]["startingRef"] == "main"
    assert "api_key" not in json.dumps(body).lower()


def test_webhook_secret_and_signature():
    secret = "s" * 32
    body = project_chat_body("hola", conversation_key="deskpet", webhook_url="https://bridge.example/hook", webhook_secret=secret)
    raw = json.dumps({"event": "statusChange", "status": "FINISHED"}).encode()
    import hashlib
    import hmac

    good = "sha256=" + hmac.new(secret.encode(), raw, hashlib.sha256).hexdigest()
    assert verify_webhook(secret, raw, good)
    assert not verify_webhook(secret, raw, "sha256=00")
    assert body["webhook"]["url"].startswith("https://")


def test_finished_run_becomes_a_short_card():
    card = summarize_for_device(
        {
            "status": "FINISHED",
            "result": "Listo el panel.",
            "git": {"branches": [{"branch": "cursor/panel", "prUrl": "https://github.com/jeremiasdavison/tamagotchi/pull/9"}]},
        },
        agent_url="https://cursor.com/agents/bc-1",
    )
    assert "say" not in card
    assert "audio" not in card
    assert card["card"]["pr"].endswith("/pull/9")
    assert card["card"]["status"] == "FINISHED"
    assert len(card["card"]["summary"]) <= 140


def test_running_run_does_not_speak():
    card = summarize_for_device({"status": "RUNNING"})
    assert "say" not in card
    assert card["card"]["status"] == "RUNNING"


def test_quiet_hours_match_the_firmware_night_window():
    assert quiet_hour(23) and quiet_hour(2) and quiet_hour(6)
    assert not quiet_hour(7) and not quiet_hour(22)


def test_proactive_plan_is_read_only_and_rate_limited():
    st = ProactiveState()
    first = plan(now_s=10_000, hour_local=10, state=st, unread_changed=True)
    tools = [r["tool"] for r in first.reads]
    assert "GMAIL_GET_LABEL" in tools
    assert "GMAIL_FETCH_EMAILS" in tools
    assert "GRANOLA_MCP_LIST_MEETINGS" in tools
    assert first.speak is False
    assert first.reason == "tarjeta muda"
    for r in first.reads:
        assert r["toolkit"] in CONNECTED
        assert r["toolkit"] not in NOT_CONNECTED
    st.last_gmail = 10_000
    st.last_granola = 10_000
    st.last_spoken = 10_000
    second = plan(now_s=10_100, hour_local=10, state=st, unread_changed=True)
    assert second.reads == []
    night = plan(now_s=99_000, hour_local=1, state=ProactiveState(), unread_changed=True)
    assert night.reads == []
    assert night.reason == "horario de sueño"


def test_mail_card_drops_the_body():
    card = card_from_unread(3, "  Factura\n de la luz  ")
    assert card == {"kind": "mail", "count": 3, "title": "Factura de la luz"}
    assert "\n" not in card["title"]


def test_composio_tools_are_only_injected_on_the_grok_path():
    src = (ROOT / "bridge" / "bridge.py").read_text()
    grok = src.split("def think_grok", 1)[1].split("def think(", 1)[0]
    think = src.split("def think(", 1)[1].split("def clean", 1)[0]
    assert "function_specs" in grok
    assert "composio.wait(0.1)" in grok
    assert "function_specs" not in think
    assert "tools=TOOLS" in think


def test_readme_mode_command_is_not_implemented():
    readme = (ROOT / "README.md").read_text()
    main = (ROOT / "firmware" / "src" / "main.cpp").read_text()
    assert "mode human|eyes" in readme
    assert 'w == "mode"' not in main
