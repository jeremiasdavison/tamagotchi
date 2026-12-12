export function json(status: number, body: unknown): Response {
  return new Response(JSON.stringify(body), {
    status,
    headers: { "content-type": "application/json; charset=utf-8" },
  });
}

export async function tokensEqual(a: string, b: string): Promise<boolean> {
  const enc = new TextEncoder();
  const [da, db] = await Promise.all([
    crypto.subtle.digest("SHA-256", enc.encode(a)),
    crypto.subtle.digest("SHA-256", enc.encode(b)),
  ]);
  const x = new Uint8Array(da);
  const y = new Uint8Array(db);
  let diff = 0;
  for (let i = 0; i < x.length; i++) diff |= x[i]! ^ y[i]!;
  return diff === 0;
}

export async function requestAuthorized(req: Request, token: string): Promise<boolean> {
  if (!token) return false;
  const header = req.headers.get("x-deskpet-token") || "";
  const auth = req.headers.get("authorization") || "";
  const bearer = auth.slice(0, 7).toLowerCase() === "bearer " ? auth.slice(7).trim() : "";
  if (header && (await tokensEqual(header, token))) return true;
  if (bearer && (await tokensEqual(bearer, token))) return true;
  return false;
}

export interface Card {
  kind: string;
  title: string;
  count: number;
}

/** Cuerpo de GET /poll. Nunca incluye say, audio, expression ni wake. */
export function shapePoll(card: Card | null): Record<string, unknown> {
  if (!card) return {};
  return {
    card: {
      kind: card.kind || "note",
      title: card.title.slice(0, 48),
      count: card.count || 0,
    },
  };
}

export function cardFromLegacySay(text: string): Card {
  return { kind: "note", title: text.replace(/\s+/g, " ").trim().slice(0, 48), count: 0 };
}
