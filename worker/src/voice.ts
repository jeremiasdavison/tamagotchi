export interface Provider {
  name: "openai" | "xai";
  base: string;
  key: string;
  model: string;
}

/** Modelos que se pueden elegir desde el panel de la placa, por proveedor. El primero es el de por defecto. */
export const MODELS: Record<Provider["name"], string[]> = {
  openai: ["gpt-5.4-mini", "gpt-5.4-nano", "gpt-4.1-mini", "gpt-4o-mini"],
  xai: ["grok-4.7"],
};

/** Proveedor según las claves cargadas. `override` es el modelo elegido en el panel (se ignora si no es de ese proveedor). */
export function pickProvider(
  env: { OPENAI_API_KEY?: string; XAI_API_KEY?: string; LLM_MODEL?: string },
  override = "",
): Provider | null {
  const name: Provider["name"] | null = env.OPENAI_API_KEY ? "openai" : env.XAI_API_KEY ? "xai" : null;
  if (!name) return null;
  const list = MODELS[name];
  const model = [override, env.LLM_MODEL || ""].find((m) => list.includes(m)) || list[0];
  return name === "openai"
    ? { name, base: "https://api.openai.com", key: env.OPENAI_API_KEY as string, model }
    : { name, base: "https://api.x.ai", key: env.XAI_API_KEY as string, model };
}

/** Voz masculina, formal. OpenAI acepta instrucciones de estilo; xAI usa una voz fija. */
export const VOICE = {
  openai: { voice: "cedar", style: "Voz masculina profesional y serena, en español latinoamericano neutro. Dicción clara, ritmo pausado, tono formal y cordial. Nada robótico." },
  xai: { voice: "rex", language: "es-MX" },
};

/**
 * Deja la voz lista para el parlante de 1": saca graves (filtro paso alto ~200 Hz),
 * limita el pico a ~-2.7 dBFS, suaviza el inicio y el final y suma 80 ms de silencio
 * para que no se coma la primera sílaba. PCM 16 bit mono little endian.
 */
export function polishPcm(pcm: Uint8Array, rate = 24000): Uint8Array {
  const n = Math.floor(pcm.byteLength / 2);
  if (!n) return pcm;
  const view = new DataView(pcm.buffer, pcm.byteOffset, n * 2);
  const rc = 1 / (2 * Math.PI * 200), dt = 1 / rate, alpha = rc / (rc + dt);
  const y = new Float32Array(n);
  let py = 0, px = 0, peak = 1;
  for (let i = 0; i < n; i++) {
    const x = view.getInt16(i * 2, true);
    py = alpha * (py + x - px); px = x; y[i] = py;
    if (Math.abs(py) > peak) peak = Math.abs(py);
  }
  const k = Math.min(1, 24000 / peak), fade = Math.floor(rate * 0.012), pad = Math.floor(rate * 0.08);
  const out = new Uint8Array((pad + n) * 2);
  const ov = new DataView(out.buffer);
  for (let i = 0; i < n; i++) {
    let g = k;
    if (i < fade) g *= i / fade; else if (i > n - fade) g *= (n - i) / fade;
    ov.setInt16((pad + i) * 2, Math.max(-32768, Math.min(32767, Math.round(y[i] * g))), true);
  }
  return out;
}

export function pcm16ToWav(pcm: Uint8Array, rate = 16000): Uint8Array {
  const dataLen = pcm.byteLength;
  const header = new ArrayBuffer(44);
  const view = new DataView(header);
  const str = (offset: number, value: string) => {
    for (let i = 0; i < value.length; i++) view.setUint8(offset + i, value.charCodeAt(i));
  };
  str(0, "RIFF");
  view.setUint32(4, 36 + dataLen, true);
  str(8, "WAVE");
  str(12, "fmt ");
  view.setUint32(16, 16, true);
  view.setUint16(20, 1, true);
  view.setUint16(22, 1, true);
  view.setUint32(24, rate, true);
  view.setUint32(28, rate * 2, true);
  view.setUint16(32, 2, true);
  view.setUint16(34, 16, true);
  str(36, "data");
  view.setUint32(40, dataLen, true);
  const out = new Uint8Array(44 + dataLen);
  out.set(new Uint8Array(header), 0);
  out.set(pcm, 44);
  return out;
}

const EXPRESSIONS = ["idle", "happy", "curious", "thinking", "sleepy", "sleep", "sad", "angry", "surprised", "love", "dizzy", "wink"];

export const SYSTEM = `Tu nombre es AI Square. Eres el asistente de productividad de escritorio de Jeremías: un dispositivo con pantalla de 240 px, micrófono y parlante.
Hablas en español neutro y formal, con trato de usted, claro y preciso, sin modismos regionales.
Responde SOLO un JSON {"reply":"...","expression":"happy"}.
reply es lo que se dice en voz alta porque la persona acaba de preguntar. Una o dos oraciones, menos de 200 caracteres, sin markdown.
expression es una de: ${EXPRESSIONS.join(", ")}.
No anuncies mails, calendario ni agentes por tu cuenta: eso llega mudo a la pantalla.
Tienes el vault de notas de Jeremías (en GitHub): guardar_en_vault para anotar (sin ruta va al Daily Report de hoy), leer_vault y buscar_en_vault para consultar. Cuando te pregunte qué hay en el vault, llama a buscar_en_vault en ese mismo turno aunque antes no hayas encontrado nada; nunca digas que no hay notas sin haber buscado. Guarda solo cuando te lo pida y confirma en una frase breve. Si una herramienta devuelve un error, díselo con sencillez.`;

/** Huella corta del texto: sirve para detectar que cambió el prompt y descartar la charla anterior. */
export function hashText(text: string): string {
  let h = 5381;
  for (let i = 0; i < text.length; i++) h = ((h * 33) ^ text.charCodeAt(i)) >>> 0;
  return h.toString(36);
}

export interface Turn {
  reply: string;
  expression: string;
}

export function parseTurn(input: unknown): Turn {
  // Workers AI devuelve el JSON ya parseado cuando el modelo responde JSON; OpenAI/xAI lo mandan como texto.
  const raw = typeof input === "string" ? input : input == null ? "" : JSON.stringify(input);
  try {
    const data = JSON.parse(raw) as { reply?: string; expression?: string };
    const reply = String(data.reply || "").replace(/[*_`#]/g, "").trim().slice(0, 200);
    const expression = EXPRESSIONS.includes(String(data.expression)) ? String(data.expression) : "happy";
    if (reply) return { reply, expression };
  } catch {
    /* el modelo a veces manda texto pelado */
  }
  const reply = raw.replace(/[*_`#]/g, "").trim().slice(0, 200);
  return { reply: reply || "No te entendí.", expression: "curious" };
}

export interface ToolRunner {
  specs: unknown[];
  run: (name: string, args: Record<string, unknown>) => Promise<string>;
}

export async function completeTurn(
  fetcher: typeof fetch,
  provider: Provider,
  history: { role: string; content: string }[],
  user: string,
  tools?: ToolRunner,
): Promise<Turn> {
  const messages: any[] = [{ role: "system", content: SYSTEM }, ...history, { role: "user", content: user }];
  for (let ronda = 0; ronda < 5; ronda++) {
    const res = await fetcher(`${provider.base}/v1/chat/completions`, {
      method: "POST",
      headers: { authorization: `Bearer ${provider.key}`, "content-type": "application/json" },
      body: JSON.stringify({
        model: provider.model,
        messages,
        response_format: { type: "json_object" },
        ...(tools && ronda < 4 ? { tools: tools.specs } : {}),
        // gpt-5.x: sin razonamiento extra, es lo más rápido y barato para respuestas cortas
        ...(provider.name === "openai" && provider.model.startsWith("gpt-5") ? { reasoning_effort: "none" } : {}),
      }),
    });
    if (!res.ok) throw new Error(`llm ${res.status}: ${(await res.text()).slice(0, 240)}`);
    const data = (await res.json()) as { choices?: { message?: { content?: string; tool_calls?: { id: string; function: { name: string; arguments: string } }[] } }[] };
    const msg = data.choices?.[0]?.message;
    const calls = msg?.tool_calls || [];
    if (!tools || !calls.length) return parseTurn(msg?.content || "");
    messages.push({ role: "assistant", content: msg?.content || null, tool_calls: calls.map((c) => ({ id: c.id, type: "function", function: c.function })) });
    for (const c of calls) {
      let args: Record<string, unknown> = {};
      try { args = JSON.parse(c.function.arguments || "{}"); } catch { /* argumentos rotos: la herramienta responderá el error */ }
      messages.push({ role: "tool", tool_call_id: c.id, content: (await tools.run(c.function.name, args)).slice(0, 6000) });
    }
  }
  return { reply: "No pude terminar eso.", expression: "sad" };
}
