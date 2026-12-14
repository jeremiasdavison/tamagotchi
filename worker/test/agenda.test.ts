import { test } from "node:test";
import assert from "node:assert/strict";
import { dayWindow, parseAgenda, ymd } from "../src/agenda.ts";

const NOW = new Date("2026-12-14T12:00:00Z"); // 09:00 en Buenos Aires

const ev = (summary: string, ini: string, fin: string, extra: object = {}) => ({ summary, start: { dateTime: ini }, end: { dateTime: fin }, ...extra });

test("the day window follows Buenos Aires, not UTC", () => {
  const late = new Date("2026-12-15T01:30:00Z"); // todavía es 14 a las 22:30 allá
  assert.equal(ymd(late), "2026-12-14");
  assert.deepEqual(dayWindow(late), { fecha: "2026-12-14", min: "2026-12-14T00:00:00-03:00", max: "2026-12-15T00:00:00-03:00" });
});

test("agenda keeps today's events sorted, all-day first, and drops cancelled or declined", () => {
  const items = [
    ev("Cena", "2026-12-14T21:00:00-03:00", "2026-12-14T22:30:00-03:00", { location: "Palermo" }),
    ev("Daily", "2026-12-14T10:00:00-03:00", "2026-12-14T10:15:00-03:00"),
    ev("Ayer", "2026-12-13T10:00:00-03:00", "2026-12-13T11:00:00-03:00"),
    ev("Cancelada", "2026-12-14T12:00:00-03:00", "2026-12-14T13:00:00-03:00", { status: "cancelled" }),
    ev("Rechazada", "2026-12-14T15:00:00-03:00", "2026-12-14T16:00:00-03:00", { attendees: [{ self: true, responseStatus: "declined" }] }),
    { summary: "Feriado", start: { date: "2026-12-14" }, end: { date: "2026-12-15" } },
    { summary: "Viaje", start: { date: "2026-12-12" }, end: { date: "2026-12-14" } },
    ev("UTC", "2026-12-14T18:00:00Z", "2026-12-14T19:00:00Z"),
  ];
  const raw = { successful: true, data: { response_data: { items } } };
  const got = parseAgenda(raw, NOW);
  assert.deepEqual(got.map((e) => e.t), ["Feriado", "Daily", "UTC", "Cena"]);
  assert.equal(got[0]!.dia, true);
  assert.deepEqual([got[1]!.h, got[1]!.f], ["10:00", "10:15"]);
  assert.equal(got[2]!.h, "15:00");
  assert.equal(got[3]!.l, "Palermo");
});

test("agenda tolerates garbage and caps the list", () => {
  assert.deepEqual(parseAgenda("no", NOW), []);
  assert.deepEqual(parseAgenda({ data: {} }, NOW), []);
  const many = Array.from({ length: 20 }, (_, i) => ev(`E${i}`, `2026-12-14T${String(i).padStart(2, "0")}:00:00-03:00`, `2026-12-14T${String(i).padStart(2, "0")}:30:00-03:00`));
  assert.equal(parseAgenda({ items: many }, NOW).length, 12);
});
