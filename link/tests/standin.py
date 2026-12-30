"""A stand-in partner for the real game, behind its own ConvictionLink.  python -I standin.py <work folder>

Writes everything the game sends to packets.jsonl. The word in mode.txt says what else it does:
  listen    nothing
  search    repeats the game's own recorded LAN search, so a hosting game answers it
  answer    replies to the game's searches with the recorded lobby announcement (see pick.txt)
  knock     sends the game's own recorded join packets back to it while it hosts
"""
import json, os, socket, subprocess, sys, time

work = os.path.abspath(sys.argv[1])
os.makedirs(work, exist_ok=True)
P = lambda n: os.path.join(work, n)
exe = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "out", "link-console.exe")
LIFE = int(sys.argv[2]) if len(sys.argv) > 2 else 1500
links = []
for role, peer, game, o, i in (("--host", "127.77.0.2", "127.0.0.1", "a", "b"), ("--join", "127.77.0.3", "127.0.0.9", "b", "a")):
    links.append(subprocess.Popen([exe, role, "--no-stun", "--out", P(o), "--in", P(i), "--peer-ip", peer, "--game-ip", game,
                                   "--seconds", str(LIFE)], stdout=open(P(f"link-{o}.txt"), "w")))
ports = (46000, 9103, 9113, 9100, 10196, 26000)
socks = {}
for p in ports:
    s = socks[p] = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.9", p))
    s.setblocking(False)
GAME = "127.77.0.3"
log = open(P("packets.jsonl"), "a", buffering=1)
start, last, sent = time.time(), 0, 0


def read(name, default=""):
    try:
        return open(P(name)).read().strip()
    except OSError:
        return default


def recorded(port):
    out = []
    for line in open(P("packets.jsonl")):
        r = json.loads(line)
        if r["to"] == port and r["dir"] == "game":
            out.append(bytes.fromhex(r["hex"]))
    return out


def send(port, to, data, why):
    socks[port].sendto(data, (GAME, to))
    log.write(json.dumps({"t": round(time.time() - start, 2), "dir": "standin", "from": port, "to": to, "why": why, "hex": data.hex()}) + "\n")


try:
    while time.time() - start < LIFE and all(p.poll() is None for p in links):
        mode = read("mode.txt", "listen")
        for port, s in socks.items():
            for _ in range(200):
                try:
                    data, addr = s.recvfrom(65535)
                except ConnectionResetError:
                    continue
                except BlockingIOError:
                    break
                log.write(json.dumps({"t": round(time.time() - start, 2), "dir": "game", "from": addr[1], "to": port,
                                      "len": len(data), "mode": mode, "hex": data.hex()}) + "\n")
                if mode == "answer" and port == 46000:
                    b = bytearray.fromhex(read("reply.hex"))
                    b[44:46] = data[44:46]  # each search has a ticket number that its answer must repeat
                    send(46000, addr[1], bytes(b), "lobby")
        if time.time() - last > 1:
            last = time.time()
            if mode == "search":
                send(46000, 46000, bytes.fromhex(read("search.hex")), "search")
            if mode == "knock":
                send(9103, 9103, bytes.fromhex(read("knock.hex")), "knock")
        time.sleep(0.005)
finally:
    for p in links:
        if p.poll() is None:
            p.kill()
