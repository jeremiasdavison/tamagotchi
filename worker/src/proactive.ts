export interface CronState {
  lastGmail: number;
  lastGranola: number;
  lastUnread: number | null;
  agentId: string;
  runId: string;
  notifiedRun: string;
}

export interface CronPlan {
  gmail: boolean;
  granola: boolean;
  cursor: boolean;
}

export function quietHour(hourLocal: number): boolean {
  return hourLocal >= 23 || hourLocal < 7;
}

/** Misma ventana que petTick y que host/deskpet_sim/composio_plan.py. Nunca pide hablar. */
export function cronPlan(nowSec: number, hourLocal: number, state: CronState): CronPlan {
  if (quietHour(hourLocal)) return { gmail: false, granola: false, cursor: false };
  return {
    gmail: nowSec - state.lastGmail >= 5 * 60,
    granola: nowSec - state.lastGranola >= 15 * 60,
    cursor: Boolean(state.agentId && state.runId && state.notifiedRun !== state.runId),
  };
}

export function shouldFetchLatestMail(previous: number | null, unread: number): boolean {
  return previous === null || previous !== unread;
}

export interface RunSnap {
  status?: string;
  result?: string;
  git?: { branches?: { branch?: string; prUrl?: string }[] };
}

export function cursorCard(run: RunSnap): { card: { kind: string; status: string; title: string; pr: string } } {
  const status = run.status || "UNKNOWN";
  const summary = (run.result || status).replace(/\s+/g, " ").trim().slice(0, 140);
  const pr = run.git?.branches?.[0]?.prUrl || "";
  return { card: { kind: "cursor", status, title: summary.slice(0, 48), pr } };
}
