export interface Provider {
  name: "openai" | "xai";
  base: string;
  key: string;
  model: string;
}

export function pickProvider(env: {
  OPENAI_API_KEY?: string;
  XAI_API_KEY?: string;
  LLM_MODEL?: string;
}): Provider | null {
  if (env.OPENAI_API_KEY) {
    const model = env.LLM_MODEL && env.LLM_MODEL.startsWith("gpt") ? env.LLM_MODEL : "gpt-4o-mini";
    return { name: "openai", base: "https://api.openai.com", key: env.OPENAI_API_KEY, model };
  }
  if (env.XAI_API_KEY) {
    return { name: "xai", base: "https://api.x.ai", key: env.XAI_API_KEY, model: env.LLM_MODEL || "grok-4.7" };
  }
  return null;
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

export const SYSTEM = `Sos Deskpet, un asistente de escritorio con pantalla de 240 px. Respondé SOLO un JSON {"reply":"...","expression":"happy"}.
reply es lo que se dice en voz alta porque la persona acaba de preguntar. Una o dos oraciones, menos de 200 caracteres, español, sin markdown.
expression es una de: ${EXPRESSIONS.join(", ")}.
No anuncies mails, calendario ni agentes por tu cuenta: eso llega mudo a la pantalla.`;

export interface Turn {
  reply: string;
  expression: string;
}

export function parseTurn(raw: string): Turn {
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

export async function completeTurn(
  fetcher: typeof fetch,
  provider: Provider,
  history: { role: string; content: string }[],
  user: string,
): Promise<Turn> {
  const res = await fetcher(`${provider.base}/v1/chat/completions`, {
    method: "POST",
    headers: { authorization: `Bearer ${provider.key}`, "content-type": "application/json" },
    body: JSON.stringify({
      model: provider.model,
      messages: [{ role: "system", content: SYSTEM }, ...history, { role: "user", content: user }],
      response_format: { type: "json_object" },
    }),
  });
  if (!res.ok) throw new Error(`llm ${res.status}`);
  const data = (await res.json()) as { choices?: { message?: { content?: string } }[] };
  return parseTurn(data.choices?.[0]?.message?.content || "");
}
