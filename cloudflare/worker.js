// Log collector for the Kyas Hub plugin. The player sends a log on purpose; it is kept for 14 days.
// Bindings: DB (D1), LIMITER. No address is stored. Logs cannot be read through this Worker.
const KEEP_MS = 14 * 24 * 3600 * 1000, KEEP_COUNT = 500, MAX_BYTES = 96 * 1024;
const HEADERS = { "content-type": "text/plain; charset=utf-8", "cache-control": "no-store", "x-content-type-options": "nosniff" };
const answer = (status, text) => new Response(text + "\n", { status, headers: HEADERS });

export default {
  async fetch(request, env) {
    if (request.method === "GET") return answer(200, "Kyas Hub log collector is running");
    if (request.method !== "POST") return answer(405, "not allowed");
    const length = Number(request.headers.get("content-length"));
    if (!length) return answer(411, "length required");
    if (length > MAX_BYTES) return answer(413, "too large");
    const { success } = await env.LIMITER.limit({ key: request.headers.get("cf-connecting-ip") ?? "none" });
    if (!success) return answer(429, "slow down");
    const body = await request.text();
    if (!body.startsWith("Kyas Hub v") || body.includes("\0")) return answer(400, "not a kyas log");
    const now = Date.now();
    const [added] = await env.DB.batch([
      env.DB.prepare("INSERT INTO logs (at, body) VALUES (?, ?) RETURNING id").bind(now, body),
      env.DB.prepare("DELETE FROM logs WHERE at < ? OR id <= (SELECT max(id) FROM logs) - ?").bind(now - KEEP_MS, KEEP_COUNT),
    ]);
    return answer(200, String(added.results[0].id));
  },
};
