import assert from "node:assert/strict";
import { test } from "node:test";
import { cardFromLegacySay, requestAuthorized, shapePoll } from "../src/contract.ts";
import { cronPlan, cursorCard, quietHour, shouldFetchLatestMail } from "../src/proactive.ts";
import { hashText, MODELS, parseTurn, pcm16ToWav, pickProvider, polishPcm, SYSTEM } from "../src/voice.ts";

test("poll shape never carries speech fields", () => {
  const body = shapePoll({ kind: "mail", title: "Factura de la luz que es bastante larga", count: 3 });
  assert.deepEqual(Object.keys(body), ["card"]);
  const card = body.card as { title: string; count: number };
  assert.equal(card.count, 3);
  assert.ok(card.title.length <= 48);
  assert.deepEqual(shapePoll(null), {});
});

test("legacy say becomes a silent card", () => {
  const card = cardFromLegacySay("  El agente\nterminó.  ");
  assert.equal(card.kind, "note");
  assert.equal(card.title, "El agente terminó.");
});

test("token accepts bearer and the deskpet header, and rejects a mismatch", async () => {
  const token = "secreto-largo";
  const ok = new Request("https://deskpet.example/", { headers: { authorization: `Bearer ${token}` } });
  const header = new Request("https://deskpet.example/", { headers: { "x-deskpet-token": token } });
  const bad = new Request("https://deskpet.example/", { headers: { authorization: "Bearer otro" } });
  assert.equal(await requestAuthorized(ok, token), true);
  assert.equal(await requestAuthorized(header, token), true);
  assert.equal(await requestAuthorized(bad, token), false);
  assert.equal(await requestAuthorized(ok, ""), false);
});

test("cron stays quiet at night and never asks to speak", () => {
  assert.equal(quietHour(23), true);
  assert.equal(quietHour(9), false);
  const night = cronPlan(10_000, 1, {
    lastGmail: 0,
    lastGranola: 0,
    lastUnread: null,
    agentId: "bc-1",
    runId: "run-1",
    notifiedRun: "",
  });
  assert.deepEqual(night, { gmail: false, granola: false, cursor: false });
  const day = cronPlan(10_000, 10, {
    lastGmail: 0,
    lastGranola: 0,
    lastUnread: 2,
    agentId: "bc-1",
    runId: "run-1",
    notifiedRun: "run-1",
  });
  assert.equal(day.gmail, true);
  assert.equal(day.granola, true);
  assert.equal(day.cursor, false);
  assert.equal(shouldFetchLatestMail(2, 2), false);
  assert.equal(shouldFetchLatestMail(2, 3), true);
});

test("cursor status is a card without say", () => {
  const body = cursorCard({ status: "FINISHED", result: "Listo.", git: { branches: [{ prUrl: "https://github.com/x/y/pull/3" }] } });
  assert.equal("say" in body, false);
  assert.equal(body.card.pr.endsWith("/pull/3"), true);
  assert.equal(body.card.kind, "cursor");
});

test("wav header and provider selection", () => {
  const wav = pcm16ToWav(new Uint8Array([1, 2, 3, 4]), 16000);
  assert.equal(String.fromCharCode(...wav.slice(0, 4)), "RIFF");
  assert.equal(wav.length, 48);
  assert.equal(pickProvider({ XAI_API_KEY: "x" })?.name, "xai");
  assert.equal(pickProvider({ OPENAI_API_KEY: "o", XAI_API_KEY: "x" })?.name, "openai");
  assert.equal(pickProvider({}) , null);
});

test("model json becomes a short spoken turn", () => {
  const turn = parseTurn('{"reply":"Son las nueve.","expression":"happy"}');
  assert.equal(turn.reply, "Son las nueve.");
  assert.equal(turn.expression, "happy");
  const fallback = parseTurn("texto pelado");
  assert.equal(fallback.reply, "texto pelado");
  assert.equal(fallback.expression, "curious");
});

test("the model picked on the panel is used, and unknown ones are ignored", () => {
  const env = { OPENAI_API_KEY: "o" };
  assert.equal(pickProvider(env)?.model, MODELS.openai[0]);
  assert.equal(pickProvider(env, "gpt-5.4-nano")?.model, "gpt-5.4-nano");
  assert.equal(pickProvider(env, "grok-4.7")?.model, MODELS.openai[0]);
  assert.equal(pickProvider({ XAI_API_KEY: "x" }, "gpt-5.4-nano")?.model, "grok-4.7");
});

test("system prompt names AI Square and asks for formal Spanish", () => {
  assert.ok(SYSTEM.startsWith("Tu nombre es AI Square."));
  assert.ok(!SYSTEM.includes("Sos Deskpet") && !SYSTEM.includes("Deskpet"));
  assert.ok(SYSTEM.includes("usted"));
});

test("polished voice never clips and starts with silence", () => {
  const n = 2400, raw = new Uint8Array(n * 2), v = new DataView(raw.buffer);
  for (let i = 0; i < n; i++) v.setInt16(i * 2, i % 2 ? 32767 : -32768, true);
  const out = polishPcm(raw, 24000), ov = new DataView(out.buffer);
  const pad = Math.floor(24000 * 0.08);
  assert.equal(out.length, (pad + n) * 2);
  for (let i = 0; i < pad; i++) assert.equal(ov.getInt16(i * 2, true), 0);
  let peak = 0;
  for (let i = 0; i < out.length / 2; i++) peak = Math.max(peak, Math.abs(ov.getInt16(i * 2, true)));
  assert.ok(peak <= 24001, `pico ${peak}`);
});

test("a reply that already comes parsed as an object (Workers AI) still works", () => {
  const turn = parseTurn({ reply: "Buenas noches.", expression: "happy" });
  assert.equal(turn.reply, "Buenas noches.");
  assert.equal(turn.expression, "happy");
  assert.equal(parseTurn(undefined).reply, "No te entendí.");
});

test("prompt fingerprint changes when the identity changes", () => {
  assert.equal(hashText(SYSTEM), hashText(SYSTEM));
  assert.notEqual(hashText(SYSTEM), hashText(SYSTEM.replace("AI Square", "Deskpet")));
});
