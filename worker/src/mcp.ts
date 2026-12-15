// Respuesta de Composio por MCP (JSON o SSE) -> { data, successful, error } de la primera herramienta ejecutada.
export function unwrapMcp(raw: string): unknown {
  let msg: any = null;
  const t = raw.trim();
  if (t.startsWith("{")) msg = JSON.parse(t);
  else {
    for (const line of t.split("\n")) {
      if (!line.startsWith("data:")) continue;
      try { const j = JSON.parse(line.slice(5).trim()); if (j && (j.result || j.error)) msg = j; } catch { /* siguiente */ }
    }
  }
  if (!msg) throw new Error("composio sin respuesta");
  if (msg.error) throw new Error(`composio ${String(msg.error.message || "error").slice(0, 80)}`);
  const text = (msg.result?.content || []).map((c: { text?: string }) => c.text || "").join("");
  let d: any;
  try { d = JSON.parse(text); } catch { throw new Error("composio respuesta ilegible"); }
  const r0 = d?.data?.results?.[0];
  if (!r0) return { successful: d?.successful !== false, error: d?.error || null, data: d?.data ?? d };
  const resp = r0.response ?? r0;
  if (r0.error && !resp.error) return { ...resp, successful: false, error: r0.error };
  // las respuestas grandes (p. ej. GITHUB_SEARCH_CODE) vienen en data_preview en vez de data
  if (resp && resp.data === undefined && resp.data_preview !== undefined) return { ...resp, data: resp.data_preview };
  return resp;
}
