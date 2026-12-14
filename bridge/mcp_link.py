"""Conexión persistente a un servidor MCP remoto (ej. Composio) para usar sus herramientas desde el bridge."""
import asyncio, json, threading

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client


class McpLink:
    def __init__(self, name: str, url: str, headers: dict | None = None):
        self.name, self.url, self.headers = name, url, headers or {}
        self.tools, self.session, self.error = [], None, None
        self.ready = threading.Event()
        self.loop = asyncio.new_event_loop()
        threading.Thread(target=self.loop.run_forever, daemon=True).start()
        self._start()

    def _start(self):
        self.ready.clear(); self.error = None; self.session = None
        asyncio.run_coroutine_threadsafe(self._run(), self.loop)

    async def _run(self):
        try:
            async with httpx2.AsyncClient(headers=self.headers, timeout=120) as hc:
                async with streamable_http_client(self.url, http_client=hc) as streams:
                    async with ClientSession(streams[0], streams[1]) as s:
                        await s.initialize()
                        self.tools = (await s.list_tools()).tools
                        self.session = s
                        self.ready.set()
                        await asyncio.Event().wait()
        except Exception as e:  # noqa: BLE001
            self.error = e
            self.session = None
            self.ready.set()

    def wait(self, timeout=30) -> bool:
        self.ready.wait(timeout)
        return self.session is not None

    def function_specs(self, prefix: str) -> list[dict]:
        out = []
        for t in self.tools:
            schema = getattr(t, "inputSchema", None) or getattr(t, "input_schema", None) or {"type": "object", "properties": {}}
            out.append({"type": "function", "function": {
                "name": (prefix + t.name)[:64],
                "description": (t.description or t.name)[:1000],
                "parameters": schema}})
        return out

    def call(self, tool: str, args: dict, limit: int = 12000) -> str:
        if not self.wait(5):
            self._start()
            if not self.wait(30):
                return f"No me pude conectar a {self.name}: {self.error}"
        fut = asyncio.run_coroutine_threadsafe(self.session.call_tool(tool, args), self.loop)
        try:
            r = fut.result(timeout=180)
        except Exception as e:  # noqa: BLE001
            self._start()
            return f"Falló {tool}: {e}"
        parts = []
        for c in r.content:
            parts.append(getattr(c, "text", None) or json.dumps(getattr(c, "model_dump", lambda: str(c))(), ensure_ascii=False, default=str))
        return "\n".join(parts)[:limit]
