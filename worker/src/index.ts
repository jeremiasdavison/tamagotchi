import { json, requestAuthorized } from "./contract";
import { DeskpetHub } from "./deskpet";

export { DeskpetHub };

function stub(env: Env): DurableObjectStub {
  return env.DESKPET.get(env.DESKPET.idFromName("deskpet"));
}

export default {
  async fetch(req: Request, env: Env): Promise<Response> {
    if (!env.DESKPET_TOKEN) {
      return json(500, { reply: "DESKPET_TOKEN no configurado", expression: "sad" });
    }
    const url = new URL(req.url);
    if (!(await requestAuthorized(req, env.DESKPET_TOKEN))) {
      return json(401, { reply: "Token incorrecto", expression: "angry" });
    }
    if (url.pathname.startsWith("/audio/")) {
      const id = url.pathname.split("/").pop() || "";
      if (!/^[a-zA-Z0-9_-]{4,40}$/.test(id)) return json(404, {});
      const pcm = await env.AUDIO.get(`pcm:${id}`, "arrayBuffer");
      if (!pcm) return json(404, {});
      return new Response(pcm, { headers: { "content-type": "audio/pcm" } });
    }
    if (url.pathname === "/cron") return json(404, {});
    return stub(env).fetch(req);
  },

  async scheduled(_event: ScheduledController, env: Env, ctx: ExecutionContext): Promise<void> {
    const id = env.DESKPET.idFromName("deskpet");
    ctx.waitUntil(env.DESKPET.get(id).fetch("https://deskpet.internal/cron", { method: "POST" }));
  },
} satisfies ExportedHandler<Env>;
