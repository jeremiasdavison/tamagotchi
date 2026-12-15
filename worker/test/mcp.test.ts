import { test } from "node:test";
import assert from "node:assert/strict";
import { unwrapMcp } from "../src/mcp.ts";

const inner = { data: { results: [{ tool_slug: "X", response: { successful: true, data: { items: [{ id: 1 }] } } }] } };
const wrap = (o: unknown) => ({ jsonrpc: "2.0", id: 2, result: { content: [{ type: "text", text: JSON.stringify(o) }] } });

test("unwrapMcp lee JSON plano y devuelve la respuesta de la herramienta", () => {
  const r = unwrapMcp(JSON.stringify(wrap(inner))) as { successful: boolean; data: { items: unknown[] } };
  assert.equal(r.successful, true);
  assert.equal(r.data.items.length, 1);
});

test("unwrapMcp lee SSE", () => {
  const r = unwrapMcp(`event: message\ndata: ${JSON.stringify(wrap(inner))}\n\n`) as { successful: boolean };
  assert.equal(r.successful, true);
});

test("unwrapMcp marca error de la herramienta (sin conexion)", () => {
  const bad = { data: { results: [{ tool_slug: "X", error: "No active connection found", response: {} }] } };
  const r = unwrapMcp(JSON.stringify(wrap(bad))) as { successful: boolean; error: string };
  assert.equal(r.successful, false);
  assert.match(r.error, /connection/);
});

test("unwrapMcp usa data_preview cuando no viene data (búsqueda de código)", () => {
  const prev = { data: { results: [{ tool_slug: "GITHUB_SEARCH_CODE", response: { successful: true, data_preview: { items: [{ path: "Freelance/Positivo/Positivo-Project.md" }] } } }] } };
  const r = unwrapMcp(JSON.stringify(wrap(prev))) as { data: { items: { path: string }[] } };
  assert.equal(r.data.items[0].path, "Freelance/Positivo/Positivo-Project.md");
});
