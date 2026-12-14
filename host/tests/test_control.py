"""Centro de control (conectores, charla, privado), agenda de hoy y escritura segura al vault.

El vault real nunca se toca: las pruebas usan un remoto local y dos clones temporales.
"""
import json, subprocess, sys, time
from datetime import datetime, timedelta, timezone
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "bridge"))
import control as C  # noqa: E402
import vault_write as V  # noqa: E402


# ------------------------------------------------------------------ conectores
def test_toolkit_slugs_map_to_connectors():
    assert C.toolkit_of("GMAIL_FETCH_EMAILS") == "gmail"
    assert C.toolkit_of("googlecalendar_events_list") == "calendario"
    assert C.toolkit_of("GRANOLA_MCP_LIST_MEETINGS") == "granola"
    assert C.toolkit_of("NOTION_CREATE_PAGE") == "apps"
    assert C.toolkit_of("GITHUB_CREATE_ISSUE") == "apps"


def test_off_connector_hides_tools_and_blocks_composio():
    c = C.Control()
    assert c.tool_allowed("buscar_en_vault") and c.tool_allowed("guardar_en_vault")
    c.set("vault", False)
    assert not c.tool_allowed("buscar_en_vault") and not c.tool_allowed("guardar_en_vault")
    assert c.tool_allowed("hora_y_fecha") and c.tool_allowed("cara") and c.tool_allowed("recordatorio")
    c.set("gmail", False)
    call = {"tools": [{"tool_slug": "GMAIL_FETCH_EMAILS", "arguments": {}}, {"tool_slug": "NOTION_CREATE_PAGE", "arguments": {}}]}
    assert "Gmail" in c.composio_check("COMPOSIO_MULTI_EXECUTE_TOOL", call)
    ok = {"tools": [{"tool_slug": "NOTION_CREATE_PAGE", "arguments": {}}]}
    assert c.composio_check("COMPOSIO_MULTI_EXECUTE_TOOL", ok) is None
    assert c.composio_check("COMPOSIO_SEARCH_TOOLS", {}) is None
    assert "Vault" in c.state_note() and "Gmail" in c.state_note()


def test_all_apps_off_removes_composio_and_free_tools():
    c = C.Control()
    assert c.composio_visible()
    for i in C.COMPOSIO_IDS:
        c.set(i, False)
    assert not c.composio_visible()
    c2 = C.Control(); c2.set("apps", False)
    assert c2.composio_check("COMPOSIO_REMOTE_BASH_TOOL", {}) and c2.composio_check("COMPOSIO_PROXY_EXECUTE", {})


def test_reenabled_connector_is_announced_once_so_old_refusals_do_not_stick():
    c = C.Control()
    c.set("vault", False)
    assert "Vault" in c.state_note()
    c.set("vault", True)
    note = c.state_note()
    assert "ahora SÍ" in note and "Vault" in note
    assert c.state_note() == ""  # se avisa una sola vez


def test_private_mode_blocks_everything_and_new_chat_resets():
    c = C.Control()
    c.set("web", False)
    assert c.apply({"privado": True}) is True
    assert not c.tool_allowed("hora_y_fecha") and not c.composio_visible()
    assert "privado" in c.state_note()
    assert c.composio_check("COMPOSIO_MULTI_EXECUTE_TOOL", {"tools": []})
    assert c.apply({"accion": "nueva"}) is True
    assert not c.privado and c.is_on("web") and c.state_note() == ""


def test_fixed_connectors_survive_new_chat_and_are_saved():
    saved = []
    c = C.Control(save=saved.append)
    c.set("gmail", False, fijo=True)
    c.set("web", False)
    assert saved[-1] == ["gmail"]
    c.apply({"accion": "nueva"})
    assert not c.is_on("gmail") and c.is_on("web")
    c.set("gmail", True)
    assert saved[-1] == [] and c.is_on("gmail")
    assert not C.Control(fixed_off=["web", "nada"]).is_on("web")


def test_idle_chat_expires_only_when_there_is_something_temporary():
    c = C.Control()
    c.last = time.time() - C.IDLE_RESET - 5
    assert not c.expired()  # nada que reiniciar
    c.set("web", False); c.last = time.time() - C.IDLE_RESET - 5
    assert c.expired()
    c.reset()
    assert not c.expired() and c.is_on("web")


def test_profiles_and_snapshot():
    c = C.Control()
    assert c.apply({"perfil": "foco"}) is True
    snap = c.snapshot()
    on = {x["id"]: x["on"] for x in snap["conectores"]}
    assert on["vault"] and not on["gmail"] and not on["web"] and snap["perfil"] == "foco"
    c.apply({"perfil": "todo"})
    assert all(x["on"] for x in c.snapshot()["conectores"])
    assert c.apply({"perfil": "inexistente"}) is False
    assert [x["id"] for x in C.Control().snapshot({"vault", "mac"})["conectores"]] == ["vault", "mac"]


# ------------------------------------------------------------------ agenda de hoy
AR = timezone(timedelta(hours=-3))
HOY = datetime(2026, 12, 14, 9, 0, tzinfo=AR)


def ev(titulo, ini, fin, **extra):
    return {"summary": titulo, "start": {"dateTime": ini}, "end": {"dateTime": fin}, **extra}


def test_agenda_keeps_today_sorted_and_all_day_first():
    items = [
        ev("Cena", "2026-12-14T21:00:00-03:00", "2026-12-14T22:30:00-03:00", location="Palermo"),
        ev("Daily", "2026-12-14T10:00:00-03:00", "2026-12-14T10:15:00-03:00"),
        ev("Ayer", "2026-12-13T10:00:00-03:00", "2026-12-13T11:00:00-03:00"),
        ev("Mañana", "2026-12-15T10:00:00-03:00", "2026-12-15T11:00:00-03:00"),
        ev("Cancelada", "2026-12-14T12:00:00-03:00", "2026-12-14T13:00:00-03:00", status="cancelled"),
        ev("Rechazada", "2026-12-14T15:00:00-03:00", "2026-12-14T16:00:00-03:00", attendees=[{"self": True, "responseStatus": "declined"}]),
        {"summary": "Feriado", "start": {"date": "2026-12-14"}, "end": {"date": "2026-12-15"}},
        {"summary": "Viaje", "start": {"date": "2026-12-12"}, "end": {"date": "2026-12-14"}},  # terminó ayer
        ev("UTC", "2026-12-14T18:00:00Z", "2026-12-14T19:00:00Z"),  # 15:00 en Argentina
    ]
    # Composio lo envuelve a su manera: la búsqueda tiene que encontrarlo igual
    raw = {"successful": True, "data": {"results": [{"response": {"data": {"response_data": {"items": items}}}}]}}
    got = C.parse_agenda(json.dumps(raw), HOY)
    assert [e["t"] for e in got] == ["Feriado", "Daily", "UTC", "Cena"]
    assert got[0]["dia"] and got[0]["h"] == ""
    assert (got[1]["h"], got[1]["f"]) == ("10:00", "10:15")
    assert got[2]["h"] == "15:00"
    assert got[3]["l"] == "Palermo"


def test_agenda_tolerates_garbage():
    assert C.parse_agenda("no es json", HOY) == []
    assert C.parse_agenda({"data": {}}, HOY) == []
    assert C.parse_agenda({"items": [{"summary": "sin fecha"}]}, HOY) == []
    many = [ev(f"E{i}", f"2026-12-14T{i:02d}:00:00-03:00", f"2026-12-14T{i:02d}:30:00-03:00") for i in range(20)]
    assert len(C.parse_agenda({"items": many}, HOY, limit=12)) == 12


# ------------------------------------------------------------------ vault
def sh(*args, cwd=None):
    return subprocess.run(args, cwd=cwd, check=True, capture_output=True, text=True).stdout


@pytest.fixture
def vaults(tmp_path):
    remoto = tmp_path / "remoto.git"
    sh("git", "init", "-q", "--bare", "-b", "main", str(remoto))
    semilla = tmp_path / "semilla"
    sh("git", "clone", "-q", str(remoto), str(semilla))
    for k, v in (("user.email", "t@example.com"), ("user.name", "Test")):
        sh("git", "config", k, v, cwd=semilla)
    (semilla / "Áreas" / "Daily Report").mkdir(parents=True)
    (semilla / "Projects").mkdir()
    (semilla / "CLAUDE.md").write_text("reglas\n")
    (semilla / "Projects" / "Idea.md").write_text("---\ntags: [x]\nfecha_creacion: 2026-01-01\nultima_revision: 2026-01-01\n---\n# Idea\n\nTexto.\n")
    (semilla / "Áreas" / "Daily Report" / "2026-12-14.md").write_text("# Daily Report - 2026-12-14\n\n## Notas\n- Primera\n\n## Decisiones\n- Algo\n")
    sh("git", "add", "-A", cwd=semilla); sh("git", "commit", "-q", "-m", "semilla", cwd=semilla); sh("git", "push", "-q", "-u", "origin", "main", cwd=semilla)
    mio = tmp_path / "mio"; otro = tmp_path / "otro"
    for d in (mio, otro):
        sh("git", "clone", "-q", str(remoto), str(d))
        for k, v in (("user.email", "t@example.com"), ("user.name", "Test")):
            sh("git", "config", k, v, cwd=d)
    return mio, otro


AHORA = datetime(2026, 12, 14, 11, 0)


def test_daily_note_is_appended_inside_the_notes_section_and_pushed(vaults):
    mio, otro = vaults
    msg = V.guardar(mio, "hoy", "Llamar a Positivo\npor el contrato", ahora=AHORA)
    assert "subido a GitHub" in msg
    sh("git", "pull", "-q", cwd=otro)
    t = (otro / "Áreas" / "Daily Report" / "2026-12-14.md").read_text()
    assert t.index("- Primera") < t.index("- Llamar a Positivo por el contrato") < t.index("## Decisiones")
    assert t.endswith("- Algo\n")
    assert "AI Square" in sh("git", "log", "-1", "--format=%s", cwd=otro)


def test_daily_note_is_created_when_missing_and_pull_brings_remote_changes(vaults):
    mio, otro = vaults
    V.guardar(otro, "", "Desde otro dispositivo", ahora=AHORA)
    V.guardar(mio, "hoy", "Primera del día siguiente", ahora=datetime(2026, 12, 15, 8, 0))
    t = (mio / "Áreas" / "Daily Report" / "2026-12-15.md").read_text()
    assert t == "# Daily Report - 2026-12-15\n\n## Notas\n- Primera del día siguiente\n"
    assert "Desde otro dispositivo" in (mio / "Áreas" / "Daily Report" / "2026-12-14.md").read_text()


def test_new_note_has_frontmatter_and_existing_note_gets_appended(vaults):
    mio, otro = vaults
    V.guardar(mio, "Projects/Nueva Idea.md", "Una idea.", modo="nueva", ahora=AHORA)
    t = (mio / "Projects" / "Nueva Idea.md").read_text()
    assert t.startswith("---\ntags: [ai-square]\nfecha_creacion: 2026-12-14\nultima_revision: 2026-12-14\n---\n# Nueva Idea\n")
    V.guardar(mio, "Projects/Idea.md", "Más texto.", ahora=AHORA)
    t = (mio / "Projects" / "Idea.md").read_text()
    assert "ultima_revision: 2026-12-14" in t and "fecha_creacion: 2026-01-01" in t and t.rstrip().endswith("Más texto.")
    with pytest.raises(V.VaultError, match="ya existe"):
        V.guardar(mio, "Projects/Idea.md", "otra vez", modo="nueva", ahora=AHORA)


@pytest.mark.parametrize("ruta", ["../fuera.md", "/etc/passwd.md", "Projects/../../x.md", ".obsidian/app.md", "CLAUDE.md", "Projects/AGENTS.md", "nota.txt", "Projects/x.canvas", ".git/config.md"])
def test_unsafe_paths_are_rejected(vaults, ruta):
    mio, _ = vaults
    with pytest.raises(V.VaultError):
        V.guardar(mio, ruta, "x", ahora=AHORA)
    assert sh("git", "status", "--porcelain", cwd=mio) == ""


def test_no_new_folders_empty_text_and_limits(vaults):
    mio, _ = vaults
    with pytest.raises(V.VaultError, match="no existe"):
        V.guardar(mio, "CarpetaNueva/Nota.md", "x", ahora=AHORA)
    assert not (mio / "CarpetaNueva").exists()
    with pytest.raises(V.VaultError):
        V.guardar(mio, "hoy", "   ", ahora=AHORA)
    with pytest.raises(V.VaultError):
        V.guardar(mio, "hoy", "x" * 5000, ahora=AHORA)
    with pytest.raises(V.VaultError):
        V.guardar(mio, "hoy", "x", modo="borrar", ahora=AHORA)


def test_push_failure_is_reported_but_the_note_is_kept(vaults):
    mio, _ = vaults
    sh("git", "remote", "set-url", "--push", "origin", "/no/existe.git", cwd=mio)
    msg = V.guardar(mio, "hoy", "Se queda en la Mac", ahora=AHORA)
    assert "no pude subirla" in msg
    assert "Se queda en la Mac" in (mio / "Áreas" / "Daily Report" / "2026-12-14.md").read_text()


def test_unrelated_local_changes_are_not_committed(vaults):
    mio, _ = vaults
    (mio / "Projects" / "Borrador.md").write_text("sin terminar")
    V.guardar(mio, "hoy", "algo", ahora=AHORA)
    assert "Borrador.md" in sh("git", "status", "--porcelain", cwd=mio)
    assert "Borrador" not in sh("git", "show", "--stat", "HEAD", cwd=mio)
