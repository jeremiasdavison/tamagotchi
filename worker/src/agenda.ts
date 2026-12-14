/** Agenda de hoy: arma la ventana del día en hora de Buenos Aires y deja solo lo que sirve de la respuesta del calendario. */
const TZ = "America/Argentina/Buenos_Aires";

export interface AgendaEvent {
  h: string; // hora de inicio HH:MM ("" si es de todo el día)
  f: string; // hora de fin
  t: string; // título
  l: string; // lugar
  dia: boolean;
}

export function ymd(d: Date): string {
  return d.toLocaleDateString("en-CA", { timeZone: TZ });
}

function hm(d: Date): string {
  return d.toLocaleTimeString("en-GB", { timeZone: TZ, hour: "2-digit", minute: "2-digit", hour12: false });
}

/** Argentina no tiene horario de verano: el día local siempre va de 00:00-03:00 a 00:00-03:00. */
export function dayWindow(now: Date): { fecha: string; min: string; max: string } {
  const fecha = ymd(now);
  const next = ymd(new Date(new Date(`${fecha}T12:00:00-03:00`).getTime() + 86400000));
  return { fecha, min: `${fecha}T00:00:00-03:00`, max: `${next}T00:00:00-03:00` };
}

function findItems(x: unknown): Record<string, unknown>[] | null {
  if (Array.isArray(x)) {
    for (const v of x) {
      const r = findItems(v);
      if (r) return r;
    }
  } else if (x && typeof x === "object") {
    const rec = x as Record<string, unknown>;
    for (const k of ["items", "events"]) {
      const v = rec[k];
      if (Array.isArray(v) && v.some((e) => e && typeof e === "object" && "start" in (e as object))) return v as Record<string, unknown>[];
    }
    for (const v of Object.values(rec)) {
      const r = findItems(v);
      if (r) return r;
    }
  }
  return null;
}

export function parseAgenda(raw: unknown, now: Date, limit = 12): AgendaEvent[] {
  const hoy = ymd(now);
  const out: (AgendaEvent & { o: string })[] = [];
  for (const e of findItems(raw) || []) {
    if (!e || typeof e !== "object" || e.status === "cancelled") continue;
    const attendees = (Array.isArray(e.attendees) ? e.attendees : []) as { self?: boolean; responseStatus?: string }[];
    if (attendees.some((a) => a.self && a.responseStatus === "declined")) continue;
    const s = (e.start || {}) as { dateTime?: string; date?: string };
    const f = (e.end || {}) as { dateTime?: string; date?: string };
    const title = String(e.summary || "(sin título)").trim().slice(0, 80);
    const l = String(e.location || "").trim().slice(0, 60);
    if (s.dateTime) {
      const ini = new Date(s.dateTime);
      if (Number.isNaN(ini.getTime()) || ymd(ini) !== hoy) continue;
      const fin = f.dateTime ? new Date(f.dateTime) : null;
      out.push({ h: hm(ini), f: fin && !Number.isNaN(fin.getTime()) ? hm(fin) : "", t: title, l, dia: false, o: `1${ini.toISOString()}` });
    } else if (s.date) {
      const hasta = f.date || s.date; // el fin de un evento de todo el día es exclusivo
      if (!(s.date <= hoy && (hoy < hasta || s.date === hoy))) continue;
      out.push({ h: "", f: "", t: title, l, dia: true, o: "0" });
    }
  }
  out.sort((a, b) => (a.o < b.o ? -1 : a.o > b.o ? 1 : 0));
  return out.slice(0, limit).map(({ o: _o, ...rest }) => rest);
}
