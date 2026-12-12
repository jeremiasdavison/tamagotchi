from deskpet_sim.expressions import Director


def test_priority_listening_over_thinking_over_reaction():
    d = Director(base="sleep")
    d.react("happy", now_ms=1000, duration_ms=4000)
    assert d.shown(2000) == "happy"
    assert d.shown(2000, thinking=True) == "thinking"
    assert d.shown(2000, thinking=True, listening=True) == "curious"
    # Mientras habla, thinking no pisa la reacción (thinking && !speaking).
    assert d.shown(2000, thinking=True, speaking=True) == "happy"


def test_temp_expression_expires_back_to_base():
    d = Director(base="idle")
    d.react("dizzy", now_ms=0, duration_ms=1000)
    assert d.shown(999) == "dizzy"
    assert d.shown(1000) == "idle"


def test_unknown_name_falls_back_to_idle():
    d = Director(base="idle")
    d.react("no-existe", now_ms=0, duration_ms=500)
    assert d.shown(100) == "idle"
