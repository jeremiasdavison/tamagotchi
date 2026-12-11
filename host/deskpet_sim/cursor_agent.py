"""Cliente lógico de la Cloud Agents API, sin red.

Documentado en https://cursor.com/docs/cloud-agent/api/endpoints (v1, beta)
y https://cursor.com/docs/cloud-agent/api/webhooks.
La placa no llama a api.cursor.com: arma el cuerpo el bridge, en la Mac.
"""

from __future__ import annotations

import hashlib
import hmac
from typing import Any

API_BASE = "https://api.cursor.com"

# POST /v1/agents no documenta un campo webhook (al 2026-12-11).
# El estado se lee con GET /v1/agents/{id}/runs/{runId}.
# Los project chats sí aceptan webhook en POST /v1/projects/{id}/chats.
CREATE_AGENT = "/v1/agents"
FOLLOWUP = "/v1/agents/{agent_id}/runs"
GET_RUN = "/v1/agents/{agent_id}/runs/{run_id}"
STREAM_RUN = "/v1/agents/{agent_id}/runs/{run_id}/stream"
PROJECT_CHAT = "/v1/projects/{project_id}/chats"

TERMINAL = frozenset({"FINISHED", "ERROR", "CANCELLED", "EXPIRED"})
ACTIVE = frozenset({"CREATING", "RUNNING", "WAITING_FOR_BACKGROUND_WORK"})


def create_body(prompt: str, repo_url: str, ref: str = "main", *, auto_create_pr: bool = True) -> dict[str, Any]:
    """Cuerpo de POST /v1/agents. No incluye la API key ni workOnCurrentBranch."""
    if not prompt.strip():
        raise ValueError("prompt vacío")
    if not repo_url.startswith("https://"):
        raise ValueError("repo_url tiene que ser https")
    return {
        "prompt": {"text": prompt.strip()},
        "repos": [{"url": repo_url, "startingRef": ref}],
        "autoCreatePR": auto_create_pr,
        "workOnCurrentBranch": False,
    }


def project_chat_body(prompt: str, *, conversation_key: str, webhook_url: str, webhook_secret: str) -> dict[str, Any]:
    if len(webhook_secret) < 32:
        raise ValueError("el secreto del webhook tiene que tener al menos 32 caracteres")
    if not webhook_url.startswith("https://"):
        raise ValueError("webhook_url tiene que ser https")
    return {
        "prompt": {"text": prompt.strip()},
        "conversationKey": conversation_key,
        "webhook": {"url": webhook_url, "secret": webhook_secret},
    }


def verify_webhook(secret: str, raw_body: bytes, signature: str | None) -> bool:
    """HMAC-SHA256 del cuerpo crudo. Header X-Webhook-Signature: sha256=<hex>."""
    if not signature or not raw_body:
        return False
    expected = "sha256=" + hmac.new(secret.encode(), raw_body, hashlib.sha256).hexdigest()
    return hmac.compare_digest(expected, signature)


def summarize_for_device(run: dict[str, Any], agent_url: str = "") -> dict[str, Any]:
    """Tarjeta corta para el poll del bridge. Nada de logs ni diff."""
    status = run.get("status") or "UNKNOWN"
    git = run.get("git") or {}
    branches = git.get("branches") or []
    pr = ""
    branch = ""
    if branches:
        pr = branches[0].get("prUrl") or ""
        branch = branches[0].get("branch") or ""
    result = (run.get("result") or "").strip().replace("\n", " ")
    if len(result) > 140:
        result = result[:137] + "..."
    expr = "happy" if status == "FINISHED" else ("sad" if status in ("ERROR", "EXPIRED", "CANCELLED") else "thinking")
    say = ""
    if status == "FINISHED":
        say = "El agente terminó."
    elif status in ("ERROR", "EXPIRED"):
        say = "El agente se frenó."
    elif status == "CANCELLED":
        say = "Cancelé el agente."
    card = {
        "kind": "cursor",
        "status": status,
        "branch": branch,
        "pr": pr,
        "summary": result,
        "url": agent_url,
    }
    out: dict[str, Any] = {"expression": expr, "card": card, "wake": status in TERMINAL}
    if say:
        out["say"] = say
    return out
