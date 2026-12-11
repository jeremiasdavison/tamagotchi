from datetime import datetime

from deskpet_sim.protocol import Bridge, authorized, firmware_will_deliver


def test_localhost_skips_the_token_and_a_wrong_token_does_not():
    assert authorized("127.0.0.1", None, "secreto")
    assert authorized("10.0.0.8", "secreto", "secreto")
    assert not authorized("10.0.0.8", "otro", "secreto")


def test_poll_returns_one_item_and_then_empty():
    b = Bridge()
    b.say("hola", "happy")
    b.say("chau", "sleepy")
    assert b.poll()["say"] == "hola"
    assert b.poll()["say"] == "chau"
    assert b.poll() == {}


def test_reminder_lands_in_the_outbox_when_due():
    b = Bridge()
    b.reminders.append({"cuando": datetime(2026, 12, 11, 9, 0), "texto": "llamar"})
    msg = b.poll(datetime(2026, 12, 11, 9, 1))
    assert msg["say"] == "Le recuerdo: llamar"
    assert msg["wake"] is True
    assert b.reminders == []


def test_card_only_payload_is_dropped_by_current_firmware():
    msg = {"card": {"kind": "mail", "count": 3}, "wake": False}
    assert firmware_will_deliver(msg) is False
    # Con expresión, la cara cambia, pero la tarjeta sigue sin dibujarse.
    msg["expression"] = "curious"
    assert firmware_will_deliver(msg) is True


def test_voice_reply_is_delivered():
    assert firmware_will_deliver({"say": "listo", "expression": "happy", "wake": True})
