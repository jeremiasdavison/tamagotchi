import { DurableObject } from "cloudflare:workers";
import { dayWindow, parseAgenda } from "./agenda";
import { unwrapMcp } from "./mcp";
import { VAULT_TOOLS, ejecutarHerramienta } from "./vault";
import { cardFromLegacySay, json, shapePoll, type Card } from "./contract";
import { cronPlan, cursorCard, shouldFetchLatestMail, type CronState } from "./proactive";
import { completeTurn, hashText, MODELS, parseTurn, pcm16ToWav, pickProvider, polishPcm, SYSTEM, VOICE, type Provider, type Turn } from "./voice";

interface ChatMsg {
  role: "user" | "assistant";
  content: string;
}

function num(value: unknown, fallback = 0): number {
  const n = Number(value);
  return Number.isFinite(n) ? n : fallback;
}

export class DeskpetHub extends DurableObject<Env> {
  private mcpSesion: { extra: Record<string, string>; hasta: number } | null = null;
  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    ctx.blockConcurrencyWhile(async () => {
      this.ctx.storage.sql.exec(`CREATE TABLE IF NOT EXISTS cards (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        kind TEXT NOT NULL,
        title TEXT NOT NULL,
        count INTEGER NOT NULL DEFAULT 0,
        created INTEGER NOT NULL
      )`);
      this.ctx.storage.sql.exec(`CREATE TABLE IF NOT EXISTS meta (
        key TEXT PRIMARY KEY,
        value TEXT NOT NULL
      )`);
    });
  }

  async fetch(req: Request): Promise<Response> {
    const url = new URL(req.url);
    try {
      if (req.method === "GET" && url.pathname === "/poll") return await this.poll();
      if (req.method === "POST" && url.pathname === "/say") return await this.say(await req.json().catch(() => ({})));
      if (req.method === "POST" && url.pathname === "/brain") return await this.brain(await req.json().catch(() => ({})));
      if (req.method === "POST" && url.pathname === "/listen") return await this.listen(req);
      if (req.method === "POST" && url.pathname === "/config") return await this.config(await req.json().catch(() => ({})));
      if (req.method === "GET" && url.pathname === "/control") return this.control({});
      if (req.method === "POST" && url.pathname === "/control") return this.control(await req.json().catch(() => ({})));
      if (req.method === "GET" && url.pathname === "/agenda") return await this.agenda();
      if (req.method === "GET" && (url.pathname === "/" || url.pathname === "")) return await this.status();
      if (req.method === "POST" && url.pathname === "/cron") return await this.cron();
      if (req.method === "POST" && url.pathname === "/agent") return await this.launchAgent(await req.json().catch(() => ({})));
      return json(404, {});
    } catch (err) {
      console.error(JSON.stringify({ event: "deskpet_error", message: err instanceof Error ? err.message : "error" }));
      return json(200, { reply: "Se me trabó el cerebro.", expression: "dizzy", error: err instanceof Error ? err.message.slice(0, 300) : "error" });
    }
  }

  /** Proveedor con el modelo elegido desde el panel de la placa. */
  private provider(): Provider | null {
    return pickProvider(this.env, this.meta("model"));
  }

  private meta(key: string): string {
    const row = this.ctx.storage.sql.exec("SELECT value FROM meta WHERE key = ?", key).toArray()[0] as
      | { value: string }
      | undefined;
    return row?.value ?? "";
  }

  private setMeta(key: string, value: string) {
    this.ctx.storage.sql.exec(
      "INSERT INTO meta (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value",
      key,
      value,
    );
  }

  private pushCard(card: Card) {
    this.ctx.storage.sql.exec(
      "INSERT INTO cards (kind, title, count, created) VALUES (?, ?, ?, ?)",
      card.kind,
      card.title.slice(0, 48),
      card.count || 0,
      Date.now(),
    );
  }

  private poll(): Response {
    const row = this.ctx.storage.sql.exec("SELECT id, kind, title, count FROM cards ORDER BY id ASC LIMIT 1").toArray()[0] as
      | { id: number; kind: string; title: string; count: number }
      | undefined;
    if (!row) return json(200, shapePoll(null));
    this.ctx.storage.sql.exec("DELETE FROM cards WHERE id = ?", row.id);
    return json(200, shapePoll({ kind: row.kind, title: row.title, count: row.count }));
  }

  private say(body: unknown): Response {
    const text = typeof body === "object" && body && "text" in body ? String((body as { text: unknown }).text) : "";
    if (text.trim()) this.pushCard(cardFromLegacySay(text));
    return json(200, { ok: true, speech: false });
  }

  private history(): ChatMsg[] {
    // si cambió el prompt (nombre, tono...), la charla vieja se descarta: el modelo imitaría la identidad anterior
    const ver = hashText(SYSTEM);
    if (this.meta("sysver") !== ver) {
      this.setMeta("sysver", ver);
      this.setMeta("history", "[]");
      return [];
    }
    const raw = this.meta("history");
    if (!raw) return [];
    try {
      const parsed = JSON.parse(raw) as ChatMsg[];
      return Array.isArray(parsed) ? parsed.slice(-12) : [];
    } catch {
      return [];
    }
  }

  private remember(user: string, reply: string) {
    const next = [...this.history(), { role: "user" as const, content: user }, { role: "assistant" as const, content: reply }].slice(-12);
    this.setMeta("history", JSON.stringify(next));
  }

  private async brain(body: unknown): Promise<Response> {
    const text = typeof body === "object" && body && "text" in body ? String((body as { text: unknown }).text) : "";
    const t0 = Date.now();
    const turn = await this.replyTo(text || "(sin texto)");
    const t1 = Date.now();
    const audio = await this.maybeSpeak(turn);
    console.log(JSON.stringify({ event: "tiempos", ruta: "brain", modelo_ms: t1 - t0, voz_ms: Date.now() - t1, modelo: this.provider()?.model }));
    return json(200, audio ? { ...turn, ...audio, speech: true } : { ...turn, speech: true });
  }

  private async listen(req: Request): Promise<Response> {
    const provider = this.provider();
    if (!provider) return json(200, { reply: "Falta la clave de voz en el worker.", expression: "sad", speech: false });
    const pcm = new Uint8Array(await req.arrayBuffer());
    if (pcm.byteLength < 16000 / 3) return json(200, { reply: "No te escuché.", expression: "curious" });
    const t0 = Date.now();
    const heard = await this.transcribe(provider, pcm);
    const t1 = Date.now();
    if (!heard) return json(200, { reply: "¿Qué dijiste?", expression: "curious" });
    const turn = await this.replyTo(heard);
    const t2 = Date.now();
    const audio = await this.maybeSpeak(turn);
    console.log(JSON.stringify({ event: "tiempos", ruta: "listen", stt_ms: t1 - t0, modelo_ms: t2 - t1, voz_ms: Date.now() - t2, modelo: provider.model, seg_audio: +(pcm.byteLength / 32000).toFixed(1) }));
    return json(200, { ...turn, heard, ...(audio || {}), speech: true });
  }

  private async replyTo(question: string): Promise<Turn> {
    // el modelo no sabe la fecha: se la damos en cada turno (hora de Buenos Aires)
    const now = new Date().toLocaleString("es-AR", { timeZone: "America/Argentina/Buenos_Aires", weekday: "long", day: "numeric", month: "long", year: "numeric", hour: "2-digit", minute: "2-digit" });
    const user = `[ahora: ${now}]\n${question}`;
    const provider = this.provider();
    if (provider) {
      const usaVault = Boolean(this.env.COMPOSIO_API_KEY) && this.meta("privado") !== "1" && !this.offSet().has("vault");
      const tools = usaVault
        ? { specs: VAULT_TOOLS, run: (name: string, args: Record<string, unknown>) => ejecutarHerramienta((slug, a) => this.composio(slug, a), name, args) }
        : undefined;
      const turn = await completeTurn(fetch, provider, this.history(), user, tools);
      this.remember(user, turn.reply);
      return turn;
    }
    const ai = (this.env as Env & { AI?: { run: (model: string, input: unknown) => Promise<unknown> } }).AI;
    if (ai) {
      const out = (await ai.run("@cf/meta/llama-3.3-70b-instruct-fp8-fast", {
        messages: [{ role: "system", content: SYSTEM }, ...this.history(), { role: "user", content: user }],
      })) as { response?: unknown };
      const turn = parseTurn(out.response ?? "");
      this.remember(user, turn.reply);
      return turn;
    }
    return { reply: "No tengo cerebro configurado.", expression: "sad" };
  }

  private async transcribe(provider: Provider, pcm: Uint8Array): Promise<string> {
    const wav = pcm16ToWav(pcm, 16000);
    const form = new FormData();
    form.set("file", new File([wav], "voz.wav", { type: "audio/wav" }));
    form.set("language", "es");
    form.set("model", provider.name === "openai" ? "gpt-4o-mini-transcribe" : "grok-voice-transcribe-2.0");
    const path = provider.name === "openai" ? "/v1/audio/transcriptions" : "/v1/stt";
    const res = await fetch(`${provider.base}${path}`, {
      method: "POST",
      headers: { authorization: `Bearer ${provider.key}` },
      body: form,
    });
    if (!res.ok) throw new Error(`stt ${res.status}`);
    const data = (await res.json()) as { text?: string };
    return (data.text || "").trim();
  }

  private async maybeSpeak(turn: Turn): Promise<{ audio: string; audio_rate: number } | null> {
    const provider = this.provider();
    if (!provider || !turn.reply) return null;
    const body =
      provider.name === "openai"
        ? { model: "gpt-4o-mini-tts", voice: VOICE.openai.voice, input: turn.reply, instructions: VOICE.openai.style, response_format: "pcm" }
        : { text: turn.reply, voice_id: VOICE.xai.voice, language: VOICE.xai.language, output_format: { codec: "pcm", sample_rate: 24000 } };
    const path = provider.name === "openai" ? "/v1/audio/speech" : "/v1/tts";
    const res = await fetch(`${provider.base}${path}`, {
      method: "POST",
      headers: { authorization: `Bearer ${provider.key}`, "content-type": "application/json" },
      body: JSON.stringify(body),
    });
    if (!res.ok) return null;
    const raw = new Uint8Array(await res.arrayBuffer());
    if (!raw.byteLength || raw.byteLength > 1_500_000) return null;
    const pcm = polishPcm(raw, 24000);
    const id = crypto.randomUUID().replace(/-/g, "").slice(0, 12);
    await this.env.AUDIO.put(`pcm:${id}`, pcm, { expirationTtl: 600 });
    return { audio: `/audio/${id}`, audio_rate: 24000 };
  }

  private config(body: unknown): Response {
    const model = typeof body === "object" && body && "modelo" in body ? String((body as { modelo: unknown }).modelo) : "";
    const provider = this.provider();
    if (model && provider && MODELS[provider.name].includes(model)) this.setMeta("model", model);
    const now = this.provider();
    return json(200, { modelo: now?.model || "-", modelos: now ? MODELS[now.name] : [] });
  }

  /** Avisos que se pueden silenciar desde el panel de la placa. Acá no hay herramientas: el cerebro solo conversa. */
  private static readonly AVISOS = [
    { id: "vault", n: "Vault", d: "tus notas en GitHub" },
    { id: "gmail", n: "Gmail", d: "avisos de mail" },
    { id: "granola", n: "Granola", d: "avisos de reuniones" },
    { id: "cursor", n: "Cursor", d: "avisos del agente" },
  ];

  private offSet(): Set<string> {
    try {
      return new Set(JSON.parse(this.meta("off") || "[]") as string[]);
    } catch {
      return new Set();
    }
  }

  private control(body: unknown): Response {
    const b = (body && typeof body === "object" ? body : {}) as { set?: string; on?: boolean; accion?: string; privado?: boolean; perfil?: string };
    const off = this.offSet();
    if (b.accion === "nueva" || b.perfil === "todo") {
      this.setMeta("history", "[]");
      this.setMeta("privado", "0");
    }
    if (typeof b.privado === "boolean") {
      this.setMeta("privado", b.privado ? "1" : "0");
      this.setMeta("history", "[]");
    }
    if (b.set && DeskpetHub.AVISOS.some((a) => a.id === b.set)) {
      if (b.on === false) off.add(b.set);
      else off.delete(b.set);
      this.setMeta("off", JSON.stringify([...off]));
    }
    return json(200, {
      conectores: DeskpetHub.AVISOS.map((a) => ({ ...a, on: !off.has(a.id), fijo: true })),
      privado: this.meta("privado") === "1",
      perfil: this.meta("privado") === "1" ? "privado" : "",
      expira_min: 0,
      charla: Math.floor(this.history().length / 2),
      modelo: this.provider()?.model || "-",
    });
  }

  private async agenda(): Promise<Response> {
    const now = new Date();
    const { fecha, min, max } = dayWindow(now);
    const base = { fecha, eventos: [] as unknown[], estado: "ok", act: now.toLocaleTimeString("en-GB", { timeZone: "America/Argentina/Buenos_Aires", hour: "2-digit", minute: "2-digit" }) };
    if (!this.env.COMPOSIO_API_KEY) return json(200, { ...base, estado: "sin_composio" });
    try {
      const data = await this.composio("GOOGLECALENDAR_EVENTS_LIST", {
        calendarId: "primary", timeMin: min, timeMax: max, singleEvents: true, orderBy: "startTime", maxResults: 30,
      });
      const rec = data as { successful?: boolean; error?: string };
      if (rec && rec.successful === false) {
        const msg = String(rec.error || "").slice(0, 120);
        return json(200, { ...base, estado: /connection|connected/i.test(msg) ? "sin_conexion" : "error", msg });
      }
      return json(200, { ...base, eventos: parseAgenda(data, now) });
    } catch (err) {
      return json(200, { ...base, estado: "error", msg: err instanceof Error ? err.message.slice(0, 120) : "error" });
    }
  }

  private status(): Response {
    const provider = this.provider();
    return json(200, {
      ok: true,
      modelo: provider?.model || ((this.env as Env & { AI?: unknown }).AI ? "workers-ai" : "-"),
      modelos: provider ? MODELS[provider.name] : [],
      voz: Boolean(provider),
      vault: false,
      composio: Boolean(this.env.COMPOSIO_API_KEY),
      herramientas_composio: 0,
      speech_on_poll: false,
      // solo si cada clave está cargada y no vacía (nunca el valor)
      claves: {
        openai: Boolean((this.env.OPENAI_API_KEY || "").trim()),
        xai: Boolean((this.env.XAI_API_KEY || "").trim()),
        composio: Boolean((this.env.COMPOSIO_API_KEY || "").trim()),
        cursor: Boolean((this.env.CURSOR_API_KEY || "").trim()),
      },
    });
  }

  private async launchAgent(body: unknown): Promise<Response> {
    if (!this.env.CURSOR_API_KEY) return json(200, { reply: "Falta CURSOR_API_KEY.", expression: "sad" });
    const prompt = typeof body === "object" && body && "prompt" in body ? String((body as { prompt: unknown }).prompt) : "";
    const repo =
      typeof body === "object" && body && "repo" in body
        ? String((body as { repo: unknown }).repo)
        : "https://github.com/jeremiasdavison/tamagotchi";
    if (!prompt.trim()) return json(400, { reply: "Falta el prompt.", expression: "curious" });
    const res = await fetch("https://api.cursor.com/v1/agents", {
      method: "POST",
      headers: {
        authorization: `Basic ${btoa(`${this.env.CURSOR_API_KEY}:`)}`,
        "content-type": "application/json",
      },
      body: JSON.stringify({
        prompt: { text: prompt },
        repos: [{ url: repo, startingRef: "main" }],
        autoCreatePR: true,
        workOnCurrentBranch: false,
      }),
    });
    if (!res.ok) return json(200, { reply: "No pude abrir el agente.", expression: "sad" });
    const data = (await res.json()) as { agent?: { id?: string }; run?: { id?: string } };
    if (data.agent?.id) this.setMeta("agentId", data.agent.id);
    if (data.run?.id) this.setMeta("runId", data.run.id);
    this.setMeta("notifiedRun", "");
    this.pushCard({ kind: "cursor", title: "Agente en marcha", count: 0 });
    return json(200, { ok: true, speech: false, agent: data.agent?.id || "", run: data.run?.id || "" });
  }

  private cronState(): CronState {
    return {
      lastGmail: num(this.meta("lastGmail")),
      lastGranola: num(this.meta("lastGranola")),
      lastUnread: this.meta("lastUnread") === "" ? null : num(this.meta("lastUnread")),
      agentId: this.meta("agentId"),
      runId: this.meta("runId"),
      notifiedRun: this.meta("notifiedRun"),
    };
  }

  private async cron(): Promise<Response> {
    const hour = Number(new Date().toLocaleString("en-US", { hour: "numeric", hour12: false, timeZone: "America/Argentina/Buenos_Aires" }));
    const off = this.offSet();
    const plan = cronPlan(Math.floor(Date.now() / 1000), hour, this.cronState());
    plan.gmail &&= !off.has("gmail");
    plan.granola &&= !off.has("granola");
    plan.cursor &&= !off.has("cursor");
    const done: string[] = [];
    if (plan.gmail && this.env.COMPOSIO_API_KEY) {
      const unread = await this.gmailUnread();
      this.setMeta("lastGmail", String(Date.now() / 1000));
      if (unread !== null && shouldFetchLatestMail(this.cronState().lastUnread, unread)) {
        const title = unread ? await this.gmailLatest(unread) : "";
        if (unread) this.pushCard({ kind: "mail", title: title || "mails sin leer", count: unread });
        this.setMeta("lastUnread", String(unread));
      }
      done.push("gmail");
    }
    if (plan.granola && this.env.COMPOSIO_API_KEY) {
      this.setMeta("lastGranola", String(Date.now() / 1000));
      try {
        const data = await this.composio("GRANOLA_MCP_LIST_MEETINGS", {});
        const title = findString(data, ["title", "name"]);
        if (title) this.pushCard({ kind: "granola", title: title.slice(0, 48), count: 0 });
      } catch (err) {
        console.error(JSON.stringify({ event: "granola", message: err instanceof Error ? err.message : "error" }));
      }
      done.push("granola");
    }
    if (plan.cursor && this.env.CURSOR_API_KEY) {
      await this.pollCursor();
      done.push("cursor");
    }
    console.log(JSON.stringify({ event: "cron", done, speech: false }));
    return json(200, { ok: true, speech: false, done });
  }

  // Composio por MCP (la misma clave y URL que usa el bridge del Mac): initialize -> tools/call COMPOSIO_MULTI_EXECUTE_TOOL.
  // Devuelve lo mismo que daba la API REST: { data, successful, error }.
  private async composio(tool: string, args: Record<string, unknown>): Promise<unknown> {
    const url = ((this.env as unknown as { COMPOSIO_MCP_URL?: string }).COMPOSIO_MCP_URL || "https://connect.composio.dev/mcp").trim();
    const key = this.env.COMPOSIO_API_KEY.trim();
    const base: Record<string, string> = {
      authorization: `Bearer ${key}`, "x-consumer-api-key": key,
      "content-type": "application/json", accept: "application/json, text/event-stream",
    };
    const rpc = async (body: unknown, extra: Record<string, string> = {}) => {
      const res = await fetch(url, { method: "POST", headers: { ...base, ...extra }, body: JSON.stringify(body) });
      if (!res.ok) throw new Error(`composio ${tool} ${res.status}`);
      return res;
    };
    // la sesión MCP se reutiliza unos minutos: abrir una nueva son dos viajes más (~0,7 s) en cada herramienta
    const abrir = async () => {
      const init = await rpc({ jsonrpc: "2.0", id: 1, method: "initialize", params: { protocolVersion: "2025-03-26", capabilities: {}, clientInfo: { name: "ai-square", version: "1" } } });
      const sid = init.headers.get("mcp-session-id") || "";
      const extra: Record<string, string> = sid ? { "mcp-session-id": sid } : {};
      await init.text();
      await rpc({ jsonrpc: "2.0", method: "notifications/initialized" }, extra).then((r) => r.text()).catch(() => "");
      this.mcpSesion = { extra, hasta: Date.now() + 5 * 60_000 };
      return extra;
    };
    const llamar = async (extra: Record<string, string>) => unwrapMcp(await (await rpc({
      jsonrpc: "2.0", id: 2, method: "tools/call",
      params: { name: "COMPOSIO_MULTI_EXECUTE_TOOL", arguments: { tools: [{ tool_slug: tool, arguments: args }], sync_response_to_workbench: false, thought: "aviso de la placa", current_step: "FETCHING" } },
    }, extra)).text());
    const s = this.mcpSesion;
    if (s && s.hasta > Date.now()) {
      try { return await llamar(s.extra); } catch { this.mcpSesion = null; }  // sesión vencida en Composio: se abre otra
    }
    return await llamar(await abrir());
  }

  private async gmailUnread(): Promise<number | null> {
    try {
      const data = await this.composio("GMAIL_GET_LABEL", { id: "UNREAD", user_id: "me" });
      const found = findNumber(data, ["messagesUnread", "messagesTotal"]);
      return found;
    } catch (err) {
      console.error(JSON.stringify({ event: "gmail_unread", message: err instanceof Error ? err.message : "error" }));
      return null;
    }
  }

  private async gmailLatest(count: number): Promise<string> {
    try {
      const data = await this.composio("GMAIL_FETCH_EMAILS", {
        query: "is:unread",
        user_id: "me",
        verbose: false,
        include_payload: false,
        max_results: 1,
      });
      const subject = findString(data, ["subject"]) || "";
      return subject ? subject.slice(0, 48) : `${count} sin leer`;
    } catch {
      return `${count} sin leer`;
    }
  }

  private async pollCursor(): Promise<void> {
    const state = this.cronState();
    const res = await fetch(`https://api.cursor.com/v1/agents/${state.agentId}/runs/${state.runId}`, {
      headers: { authorization: `Basic ${btoa(`${this.env.CURSOR_API_KEY}:`)}` },
    });
    if (!res.ok) return;
    const run = (await res.json()) as { status?: string; result?: string; git?: { branches?: { prUrl?: string }[] } };
    if (!run.status || !["FINISHED", "ERROR", "CANCELLED", "EXPIRED"].includes(run.status)) return;
    const card = cursorCard(run).card;
    this.pushCard({ kind: "cursor", title: card.title, count: 0 });
    this.setMeta("notifiedRun", state.runId);
  }
}

function findNumber(value: unknown, keys: string[]): number | null {
  if (!value || typeof value !== "object") return null;
  const rec = value as Record<string, unknown>;
  for (const key of keys) {
    if (typeof rec[key] === "number") return rec[key] as number;
  }
  for (const child of Object.values(rec)) {
    const found = findNumber(child, keys);
    if (found !== null) return found;
  }
  return null;
}

function findString(value: unknown, keys: string[]): string | null {
  if (!value || typeof value !== "object") return null;
  const rec = value as Record<string, unknown>;
  for (const key of keys) {
    if (typeof rec[key] === "string" && (rec[key] as string).trim()) return rec[key] as string;
  }
  for (const child of Object.values(rec)) {
    const found = findString(child, keys);
    if (found) return found;
  }
  return null;
}
