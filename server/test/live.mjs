// A quick check of the real server: one room, start to finish.  node test/live.mjs
const base = "https://conviction-link.gw2pcplus.workers.dev/v1/";
let fails = 0;
const check = (ok, what) => (console.log(ok ? "ok  " : "FAIL", what), (fails += !ok));
const api = async (method, path, key, body) => {
  const r = await fetch(base + path, { method, body, headers: key ? { authorization: `Bearer ${key}` } : {} });
  return { s: r.status, l: (await r.text()).split("\n") };
};
const OFFER = "SCC-HOST-" + "A+b-9".repeat(20), ANSWER = "SCC-JOIN-" + "B+b-9".repeat(20);
const h = await api("POST", "host");
const room = `rooms/${h.l[0]}`;
check(h.s === 200 && /^[A-Z]{3,6}-\d{4}$/.test(h.l[0]), "gives a code");
check((await api("PUT", `${room}/offer`, h.l[1], OFFER)).s === 204, "host ready");
const j = await api("POST", `${room}/join`);
check(j.s === 200 && j.l[0] === OFFER, "a joiner finds the host");
console.log("    relay:", j.l[2] ? "on" : "off");
check((await api("POST", `${room}/join`)).s === 409, "the code works once");
check((await api("PUT", `${room}/answer`, j.l[1], ANSWER)).s === 204, "joiner answers");
check((await api("GET", `${room}/answer`, h.l[1])).l[0] === ANSWER, "the host gets it");
check((await api("GET", `${room}/answer`, h.l[1])).s === 404, "and the room is gone");
console.log(fails ? `${fails} FAILED` : "ALL PASSED");
process.exitCode = fails ? 1 : 0;
