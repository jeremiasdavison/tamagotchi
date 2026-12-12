from datetime import datetime

from deskpet_sim.protocol import Bridge, authorized, ingest_explicit, ingest_poll


def test_localhost_skips_the_token_and_a_wrong_token_does_not():
    assert authorized("127.0.0.1", None, "secreto")
    assert authorized("10.0.0.8", "secreto", "secreto")
    assert not authorized("10.0.0.8", "otro", "secreto")


def test_poll_returns_one_silent_card_and_then_empty():
    b = Bridge()
    b.say("hola")
    b.say("chau")
    first = ingest_poll(b.poll())
    assert first["speech"] is False
    assert first["audio"] is False
    assert first["cards"][0]["title"] == "hola"
    assert ingest_poll(b.poll())["cards"][0]["title"] == "chau"
    assert ingest_poll(b.poll())["cards"] == []


def test_reminder_is_a_silent_card():
    b = Bridge()
    b.reminders.append({"cuando": datetime(2026, 12, 11, 9, 0), "texto": "llamar"})
    effect = ingest_poll(b.poll(datetime(2026, 12, 11, 9, 1)))
    assert effect["speech"] is False
    assert effect["cards"][0] == {"kind": "reminder", "title": "llamar", "count": 0}
    assert b.reminders == []


def test_standalone_card_is_kept_and_never_spoken():
    effect = ingest_poll({"card": {"kind": "mail", "count": 3, "title": "factura"}})
    assert effect["speech"] is False
    assert effect["audio"] is False
    assert effect["badge"] is True
    assert effect["cards"][0]["count"] == 3


def test_legacy_poll_with_say_and_audio_does_not_speak():
    effect = ingest_poll({
        "say": "El agente terminó.",
        "expression": "happy",
        "wake": True,
        "audio": "/audio/abc",
        "audio_rate": 24000,
    })
    assert effect["speech"] is False
    assert effect["audio"] is False
    assert effect["cards"][0]["title"] == "El agente terminó."


def test_explicit_listen_can_speak():
    assert ingest_explicit({"reply": "son las nueve", "audio": "/audio/1"})["speech"] is True
    assert ingest_explicit({"reply": "son las nueve"})["audio"] is False
