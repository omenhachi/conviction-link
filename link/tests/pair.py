"""Two ConvictionLinks on this PC, with a stand-in game behind each.  python -I link/tests/pair.py [--stun | --relay]"""
import atexit, os, random, socket, subprocess, sys, tempfile, time

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
exe = os.path.join(root, "out", "link-console.exe")
extra = [] if "--stun" in sys.argv else ["--no-stun"]
relay, only = None, []
if "--relay" in sys.argv:  # the joiner can only use its relay; the host has none
    lan = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    lan.connect(("192.0.2.1", 9))  # sends nothing; just asks Windows which address it would use
    lan = lan.getsockname()[0]
    relay = subprocess.Popen([os.path.join(root, "out", "test-relay.exe"), lan], stdout=subprocess.PIPE, text=True)
    atexit.register(relay.kill)
    relay.stdout.readline()
    extra += ["--relay-only"]
    only = ["--relay", f"{lan}:3479 u p"]
fails = 0


def check(ok, what):
    global fails
    print("ok  " if ok else "FAIL", what)
    fails += not ok


def sock(ip, port, timeout=2):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((ip, port))
    s.settimeout(timeout)
    return s


def get(s):
    while True:
        try:
            return s.recvfrom(65535)
        except ConnectionResetError:  # "nobody listens there" for a packet sent before the link was up
            pass
        except (TimeoutError, BlockingIOError):
            return None, None


with tempfile.TemporaryDirectory() as tmp:
    a, b = os.path.join(tmp, "a.txt"), os.path.join(tmp, "b.txt")
    # Not the real 127.77.0.2, so this can run beside a real link. Game A is 127.0.0.8, game B 127.0.0.9.
    run = lambda *args: subprocess.Popen([exe, *args, *extra, "--seconds", "25"], stdout=subprocess.PIPE, text=True)
    pa = run("--host", "--out", a, "--in", b, "--peer-ip", "127.77.0.4", "--game-ip", "127.0.0.8")
    pb = run(*only, "--join", "--out", b, "--in", a, "--peer-ip", "127.77.0.3", "--game-ip", "127.0.0.9")
    atexit.register(lambda: [p.kill() for p in (pa, pb) if p.poll() is None])
    ga, gb = sock("127.0.0.8", 9103), sock("127.0.0.9", 9103)
    PA, PB = "127.77.0.4", "127.77.0.3"  # where A sees B, where B sees A
    ga.settimeout(0.3)
    gb.settimeout(0.3)
    t = time.time()
    ok = False
    while time.time() - t < 12 and not ok:
        ga.sendto(b"hello", (PA, 9103))
        ok = get(gb)[0] == b"hello"
    check(ok, f"linked after {time.time() - t:.1f} s")
    time.sleep(0.5)
    while get(gb)[0]:
        pass
    ga.settimeout(2)
    gb.settimeout(2)

    gb.sendto(b"reply", (PB, 9103))
    check(get(ga) == (b"reply", (PA, 9103)), "the answer comes from the partner's address and the same port")
    for n in (0, 1, 1100, 1101, 1400, 9000, 60000):
        data = random.randbytes(n)
        ga.sendto(data, (PA, 9103))
        check(get(gb)[0] == data, f"{n} bytes arrive unchanged")

    search, host = sock("127.0.0.8", 0), sock("127.0.0.9", 46000)
    search.sendto(b"who's there", (PA, 46000))
    data, addr = get(host)
    check(data == b"who's there" and addr[1] == search.getsockname()[1], "a search from a random port arrives")
    host.sendto(b"me", addr)
    check(get(search)[0] == b"me", "and its answer finds the way back")

    private = sock("127.0.0.9", 50505, 0.7)
    ga.sendto(b"x", (PA, 50505))
    ga.sendto(b"x", (PA, 9100))
    check(get(private)[0] is None, "other programs on the partner's PC can't be reached")

    # A match: both sides 30 packets a second for 6 seconds, timing the trips.
    ga.setblocking(False)
    gb.setblocking(False)
    got, late, n, start = [0, 0], [], 0, time.perf_counter()
    while time.perf_counter() - start < 6.3:
        if n < 180 and time.perf_counter() - start >= n / 30:
            msg = b"%f" % time.perf_counter() + bytes(200)
            ga.sendto(msg, (PA, 9103))
            gb.sendto(msg, (PB, 9103))
            n += 1
        for i, s in enumerate((ga, gb)):
            try:
                late.append(time.perf_counter() - float(s.recvfrom(4096)[0].rstrip(b"\0")))
                got[i] += 1
            except (BlockingIOError, ConnectionResetError):
                pass
        time.sleep(0.0005)
    late.sort()
    check(got == [180, 180], f"match traffic: {got} of 180 each way, added delay typically "
          f"{late[len(late) // 2] * 1000:.1f} ms, worst {late[-1] * 1000:.1f} ms")
    if relay:
        relay.kill()
        time.sleep(0.3)
        for i in range(20):
            ga.sendto(b"after", (PA, 9103))
            time.sleep(0.02)
        gb.setblocking(True)
        gb.settimeout(0.5)
        check(get(gb)[0] is None, "and stops when the relay does, so nothing went around it")
    outs = [p.communicate(timeout=30)[0] for p in (pa, pb)]
    for o in outs:
        print("   ", o.strip().splitlines()[-1])
    check(all("CONNECTED" in o for o in outs) and "unreadable 0" in outs[0] and "unreadable 0" in outs[1], "both sides say connected")
    way = "through the relay" if relay else "directly"
    check(all(way in o for o in outs), "and it went " + way)
print("ALL PASSED" if not fails else f"{fails} FAILED")
sys.exit(fails != 0)
