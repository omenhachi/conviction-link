// Runs the real server locally, with a pretend relay service.  npm test
import { spawn, execSync } from "node:child_process";
import { createServer } from "node:http";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

let fails = 0, relayUp = true, relayAsked = 0;
const check = (ok, what) => (console.log(ok ? "ok  " : "FAIL", what), (fails += !ok));
const turn = createServer((q, r) => {
  relayAsked++;
  const good = relayUp && q.headers.authorization === "Bearer test-secret" && q.url.startsWith("/v1/turn/keys/test-id/");
  r.writeHead(good ? 201 : 500, { "content-type": "application/json" });
  r.end(good ? '{"iceServers":[{"urls":["stun:x"]},{"urls":["turn:x"],"username":"u","credential":"p"}]}' : "no");
}).listen(8798);
const dir = mkdtempSync(join(tmpdir(), "link-"));
const vars = { TURN_KEY_ID: "test-id", TURN_KEY_SECRET: "test-secret", TURN_API: "http://127.0.0.1:8798", RELAYS_PER_DAY: "3", ROOMS_PER_DAY: "12" };
const dev = spawn(process.execPath, ["node_modules/wrangler/bin/wrangler.js", "dev", "--port", "8797", "--persist-to", dir,
  ...Object.entries(vars).flatMap(([k, v]) => ["--var", `${k}:${v}`])], { stdio: ["ignore", "pipe", "pipe"], env: { ...process.env, WRANGLER_SEND_METRICS: "false" } });
let log = "";
dev.stdout.on("data", (d) => (log += d));
dev.stderr.on("data", (d) => (log += d));
const api = async (method, path, { key, body, ip = "1.1.1.1" } = {}) => {
  const r = await fetch(`http://127.0.0.1:8797/v1/${path}`, { method, body, headers: { "cf-connecting-ip": ip, ...(key && { authorization: `Bearer ${key}` }) } });
  const t = await r.text();
  return { s: r.status, t, l: t.split("\n") };
};
try {
  for (let i = 0; !log.includes("Ready on") && i < 300; i++) await new Promise((r) => setTimeout(r, 100));
  const OFFER = "SCC-HOST-" + "A+b-9".repeat(20), ANSWER = "SCC-JOIN-" + "B+b-9".repeat(20);
  const h = await api("POST", "host");
  const [code, key] = h.l;
  check(h.s === 200 && /^[A-Z]{3,6}-\d{4}$/.test(code), `a host gets a short code (${code})`);
  check((await api("POST", `rooms/${code}/join`)).s === 404, "nobody can join before the host is ready");
  check((await api("PUT", `rooms/${code}/offer`, { key: "wrong", body: OFFER })).s === 403, "only the host can fill the room");
  check((await api("PUT", `rooms/${code}/offer`, { key, body: "<script>" })).s === 400, "junk is refused");
  check((await api("PUT", `rooms/${code}/offer`, { key, body: OFFER })).s === 204, "host ready");
  check((await api("GET", `rooms/${code}/answer`, { key })).s === 204, "no answer yet");
  const j = await api("POST", `rooms/${code}/join`, { ip: "2.2.2.2" });
  check(j.s === 200 && j.l[0] === OFFER && j.l[1] !== key, "the joiner gets the host's details");
  check(j.l[2] === "turn.cloudflare.com:3478 u p", "and relay details");
  check((await api("POST", `rooms/${code}/join`, { ip: "3.3.3.3" })).s === 409, "a code works once");
  check((await api("DELETE", `rooms/${code}`, { key: j.l[1] })).s === 204, "a joiner can give up");
  const j2 = await api("POST", `rooms/${code}/join`, { ip: "2.2.2.2" });
  check(j2.s === 200 && j2.l[1] !== j.l[1], "and the code can be used again");
  check((await api("PUT", `rooms/${code}/answer`, { key: j.l[1], body: ANSWER })).s === 403, "but not with the old pass");
  j.l = j2.l;
  check((await api("GET", `rooms/${code}/answer`, { key: j.l[1] })).s === 403, "the joiner can't read the host's side");
  check((await api("PUT", `rooms/${code}/answer`, { key, body: ANSWER })).s === 403, "the host can't answer itself");
  check((await api("PUT", `rooms/${code}/answer`, { key: j.l[1], body: ANSWER })).s === 204, "joiner answers");
  await api("DELETE", `rooms/${code}`, { key: j.l[1] });
  const a = await api("GET", `rooms/${code}/answer`, { key });
  check(a.s === 200 && a.t === ANSWER, "the host gets the answer");
  check((await api("GET", `rooms/${code}/answer`, { key })).s === 404, "and the room is deleted");

  let blocked = 0;
  for (let i = 0; i < 15; i++) blocked += (await api("POST", "rooms/TIGER-0001/join", { ip: "4.4.4.4" })).s === 429;
  check(blocked === 5, "guessing codes is limited to 10 a minute");
  check((await api("POST", "rooms/TIGER-0001/join", { ip: "5.5.5.5" })).s === 404, "without blocking anyone else");
  const down = await api("POST", "host", { ip: "6.6.6.6" });
  await api("PUT", `rooms/${down.l[0]}/offer`, { key: down.l[1], body: OFFER });
  relayUp = false;
  const without = await api("POST", `rooms/${down.l[0]}/join`, { ip: "6.6.6.7" });
  check(without.s === 200 && without.l[2] === "", "the relay being down doesn't stop anyone");
  relayUp = true;
  await api("DELETE", `rooms/${down.l[0]}`, { key: without.l[1] });
  const spent = await api("POST", `rooms/${down.l[0]}/join`, { ip: "6.6.6.8" });
  check(spent.s === 200 && spent.l[2] === "" && relayAsked === 3, "relay use stops at its daily limit, joining carries on");
  check((await api("DELETE", `rooms/${down.l[0]}`, { key: down.l[1] })).s === 204, "a host can cancel");
  const more = [];
  for (let i = 0; i < 12; i++) more.push(await api("POST", "host", { ip: `7.7.7.${i}` }));
  check(more.filter((x) => x.s === 200).length === 10 && more[11].s === 429, "12 rooms a day here, then no more");
  check(new Set(more.filter((x) => x.s === 200).map((x) => x.l[0])).size === 10, "codes differ");
  check((await api("GET", "../nothing")).s === 404, "nothing else is served");
} catch (e) {
  check(false, `${e}\n${log.slice(-1500)}`);
}
turn.close();
try { execSync(`taskkill /PID ${dev.pid} /T /F`, { stdio: "ignore" }); } catch {}
await new Promise((r) => setTimeout(r, 300));
rmSync(dir, { recursive: true, force: true, maxRetries: 5 });
console.log(fails ? `${fails} FAILED` : "ALL PASSED");
process.exit(fails ? 1 : 0);
