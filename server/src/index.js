// Swaps two players' connection details for one short code. It never carries game traffic.
//
//   POST   /v1/host                 -> code, token               (one per line)
//   PUT    /v1/rooms/CODE/offer     host's token, body = details
//   POST   /v1/rooms/CODE/join      -> offer, token, relay       (works once; relay may be empty)
//   PUT    /v1/rooms/CODE/answer    joiner's token
//   GET    /v1/rooms/CODE/answer    host's token -> 200 answer, 204 not yet
//   DELETE /v1/rooms/CODE           host's token: gone. Joiner's token: someone else may use the code
import { DurableObject } from "cloudflare:workers";
import { WORDS } from "./words.js";

const LIFE = 15 * 60e3;
const CODE = /^[A-Z]{3,6}-\d{4}$/;
const DETAILS = /^SCC-(HOST|JOIN)-[A-Za-z0-9+-]{20,900}$/;
const text = (status, body = null) =>
  new Response(status === 204 ? null : body ?? "", { status, headers: { "content-type": "text/plain", "cache-control": "no-store" } });
const pick = (n) => {
  const limit = Math.floor(2 ** 32 / n) * n;
  for (;;) {
    const v = crypto.getRandomValues(new Uint32Array(1))[0];
    if (v < limit) return v % n;
  }
};
const token = () => [...crypto.getRandomValues(new Uint8Array(16))].map((b) => b.toString(16).padStart(2, "0")).join("");

export default {
  async fetch(request, env) {
    const { pathname } = new URL(request.url);
    if (!pathname.startsWith("/v1/")) return text(404);
    const size = request.headers.get("content-length");
    if (request.method === "PUT" && !size) return text(411);
    if (Number(size) > 1024) return text(413);
    return env.DOOR.get(env.DOOR.idFromName("door")).fetch(request);
  },
};

export class Door extends DurableObject {
  // Rooms hold internet addresses, so they are never written to disk. A waiting host asks every few seconds, which
  // keeps this object awake; if Cloudflare restarts it, waiting hosts simply need a new code.
  rooms = new Map(); // code -> { made, host, offer, guest, since, answer }
  tries = new Map(); // who asked how often this minute
  relays = new Map(); // relay passes per address today

  constructor(ctx, env) {
    super(ctx, env);
    this.sql = ctx.storage.sql;
    this.sql.exec("CREATE TABLE IF NOT EXISTS days (day TEXT, what TEXT, n INTEGER, PRIMARY KEY (day, what))");
  }

  tooMany(who, what, max) {
    const minute = Math.floor(Date.now() / 60e3);
    if (this.minute !== minute) {
      this.minute = minute;
      this.tries.clear();
    }
    const n = (this.tries.get(what + who) || 0) + 1;
    this.tries.set(what + who, n);
    return n > max;
  }

  // Counts one use today; false once the day's allowance is gone, or if none is set.
  spend(what, max) {
    const day = new Date().toISOString().slice(0, 10);
    const row = this.sql.exec("SELECT n FROM days WHERE day = ? AND what = ?", day, what).toArray()[0];
    if (!((row?.n || 0) < Number(max))) return false;
    this.sql.exec("DELETE FROM days WHERE day < ?", day);
    this.sql.exec("INSERT INTO days VALUES (?, ?, 1) ON CONFLICT DO UPDATE SET n = n + 1", day, what);
    return true;
  }

  // "host:port username password", or "" when the relay is off, used up or down. A match can still go direct.
  // Only joiners get one: a relay on one side is enough for both.
  async relay(who) {
    const { TURN_KEY_ID: id, TURN_KEY_SECRET: secret, RELAY, TURN_API } = this.env;
    if (!id || !secret) return "";
    const day = new Date().toISOString().slice(0, 10);
    if (this.day !== day) {
      this.day = day;
      this.relays.clear();
    }
    const mine = this.relays.get(who) || 0;
    if (mine >= 8 || !this.spend("relay", this.env.RELAYS_PER_DAY)) return "";
    this.relays.set(who, mine + 1);
    try {
      const r = await fetch(`${TURN_API || "https://rtc.live.cloudflare.com"}/v1/turn/keys/${id}/credentials/generate-ice-servers`, {
        method: "POST",
        headers: { authorization: `Bearer ${secret}`, "content-type": "application/json" },
        body: JSON.stringify({ ttl: 4 * 3600 }),
        signal: AbortSignal.timeout(4000),
      });
      const s = (await r.json()).iceServers.find((x) => x.username && x.credential);
      return `${RELAY} ${s.username} ${s.credential}`;
    } catch {
      return "";
    }
  }

  async fetch(request) {
    const { pathname } = new URL(request.url);
    const ip = request.headers.get("cf-connecting-ip") || "local";
    const who = ip.includes(":") ? ip.split(":").slice(0, 4).join(":") : ip; // an IPv6 home has a whole /64
    const key = (request.headers.get("authorization") || "").replace("Bearer ", "");
    const now = Date.now();
    for (const [c, r] of this.rooms) if (now - r.made > LIFE) this.rooms.delete(c);

    if (request.method === "POST" && pathname === "/v1/host") {
      if (this.tooMany(who, "host", 6) || !this.spend("rooms", this.env.ROOMS_PER_DAY)) return text(429);
      let code;
      do code = `${WORDS[pick(WORDS.length)]}-${String(pick(10000)).padStart(4, "0")}`;
      while (this.rooms.has(code));
      const host = token();
      this.rooms.set(code, { made: now, host });
      return text(200, `${code}\n${host}\n`);
    }

    const m = pathname.match(/^\/v1\/rooms\/([^/]+)(?:\/(offer|join|answer))?$/);
    if (!m || !CODE.test(m[1])) return text(404);
    const [, code, part] = m;
    const what = `${request.method} ${part || ""}`;
    if (what === "POST join" && this.tooMany(who, "join", 10)) return text(429);
    if (this.tooMany(who, "any", 120)) return text(429);
    const room = this.rooms.get(code);
    if (!room) return text(404);

    if (what === "POST join") {
      if (!room.offer) return text(404);
      // A joiner who vanished without answering doesn't use up the code.
      if (room.guest && (room.answer || now - room.since < 60e3)) return text(409);
      const guest = (room.guest = token());
      room.since = now;
      return text(200, `${room.offer}\n${guest}\n${await this.relay(who)}`);
    }
    if (what === "PUT offer" || what === "PUT answer") {
      const mine = part === "offer" ? room.host : room.guest;
      if (!mine || key !== mine) return text(403);
      const body = await request.text();
      if (!DETAILS.test(body) || body.startsWith("SCC-HOST-") !== (part === "offer")) return text(400);
      room[part] ??= body;
      return text(204);
    }
    if (what === "DELETE " && room.guest && key === room.guest) {
      if (!room.answer) room.guest = undefined;
      return text(204);
    }
    if (key !== room.host) return text(403);
    if (what === "GET answer") {
      if (!room.answer) return text(204);
      this.rooms.delete(code);
      return text(200, room.answer);
    }
    if (what === "DELETE ") {
      this.rooms.delete(code);
      return text(204);
    }
    return text(405);
  }
}
