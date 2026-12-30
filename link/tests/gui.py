"""Two real Conviction Link windows, the real server code and a relay, all on this PC.
python link/tests/gui.py [picture folder] [--relay | --live]   (needs Pillow; about 40 s)
--live uses the real server and the real internet address lookup."""
import atexit, ctypes as C, os, socket, subprocess, sys, tempfile, time
from ctypes import wintypes as W
from PIL import Image

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
exe = os.path.join(root, "out", "ConvictionLink.exe")
relayed, live = "--relay" in sys.argv, "--live" in sys.argv
shots = next((a for a in sys.argv[1:] if not a.startswith("--")), None)
u, g = C.WinDLL("user32"), C.WinDLL("gdi32")
u.SetProcessDpiAwarenessContext(C.c_void_p(-4))
for f in (u.GetDlgItem, u.GetDC, g.CreateCompatibleDC, g.CreateCompatibleBitmap, g.SelectObject):
    f.restype = C.c_void_p
u.GetDlgItem.argtypes = [C.c_void_p, C.c_int]
for f in (u.PostMessageW, u.SendMessageW):
    f.argtypes = [C.c_void_p, W.UINT, C.c_void_p, C.c_void_p]
u.IsWindowVisible.argtypes = u.IsWindowEnabled.argtypes = [C.c_void_p]
HOST, JOIN, CONNECT, BACK, COPY, PLAY, AGAIN, DETAILS, CODE = range(101, 110)
fails = 0


def check(ok, what):
    global fails
    print("ok  " if ok else "FAIL", what, flush=True)
    fails += not ok


class Win:
    def __init__(self, n, *extra):
        si = subprocess.STARTUPINFO(dwFlags=1, wShowWindow=4)  # shown without taking the keyboard
        self.p = subprocess.Popen([exe, "--no-clip", os.path.join(tmp, "clip.txt"), *([] if live else ["--no-stun", "--server", SERVER]), "--peer-ip", f"127.77.0.{n}", "--game-ip", f"127.0.0.{n}",
                                   *(["--relay-only"] if relayed else []), *extra], startupinfo=si)
        atexit.register(self.p.kill)
        self.h = None
        end = time.time() + 5
        while not self.h and time.time() < end:
            found = []

            @C.WINFUNCTYPE(W.BOOL, C.c_void_p, C.c_void_p)
            def each(h, _):
                pid, name = W.DWORD(), C.create_unicode_buffer(40)
                u.GetWindowThreadProcessId(C.c_void_p(h), C.byref(pid))
                u.GetClassNameW(C.c_void_p(h), name, 40)
                if pid.value == self.p.pid and name.value == "ConvictionLink":
                    found.append(h)
                return True

            u.EnumWindows(each, None)
            self.h = found[0] if found else None
            time.sleep(0.05)
        time.sleep(0.4)

    def press(self, b):
        u.PostMessageW(u.GetDlgItem(self.h, b), 0xF5, None, None)

    def type(self, text):
        u.SendMessageW(u.GetDlgItem(self.h, CODE), 0xC, None, C.cast(C.c_wchar_p(text), C.c_void_p))

    def label(self, b):
        t = C.create_unicode_buffer(40)
        c = u.GetDlgItem(self.h, b)
        u.GetWindowTextW(C.c_void_p(c), t, 40)
        return t.value if u.IsWindowVisible(c) else None

    def wait(self, b, secs=10):
        end = time.time() + secs
        while time.time() < end and not self.label(b):
            time.sleep(0.05)
        time.sleep(0.25)
        return bool(self.label(b))

    def shot(self, name):
        if not shots:
            return
        r = W.RECT()
        u.GetWindowRect(C.c_void_p(self.h), C.byref(r))
        w, h = r.right - r.left, r.bottom - r.top
        s = u.GetDC(None)
        dc = g.CreateCompatibleDC(C.c_void_p(s))
        bm = g.CreateCompatibleBitmap(C.c_void_p(s), w, h)
        g.SelectObject(C.c_void_p(dc), C.c_void_p(bm))
        u.PrintWindow(C.c_void_p(self.h), C.c_void_p(dc), 2)
        buf = C.create_string_buffer(w * h * 4)
        g.GetBitmapBits(C.c_void_p(bm), w * h * 4, buf)
        os.makedirs(shots, exist_ok=True)
        Image.frombuffer("RGB", (w, h), buf, "raw", "BGRX", 0, 1).save(os.path.join(shots, name + ".png"))


PORT = 8791 if relayed else 8790
SERVER = f"http://127.0.0.1:{PORT}"
tmp = tempfile.mkdtemp()
serve = os.path.join(os.path.dirname(root), "server")
logf = open(os.path.join(tmp, "log.txt"), "w+")
fake = subprocess.Popen([sys.executable, "-I", "-c", f'''
import http.server
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(s):
        s.rfile.read(int(s.headers.get("content-length",0)))
        b=b'{{"iceServers":[{{"urls":["turn:x"],"username":"u","credential":"p"}}]}}'
        s.send_response(201); s.send_header("content-length",str(len(b))); s.end_headers(); s.wfile.write(b)
    def log_message(s,*a): pass
http.server.HTTPServer(("127.0.0.1",{PORT + 5}),H).serve_forever()'''])
atexit.register(fake.kill)
lan = ""
if relayed:
    lan = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    lan.connect(("192.0.2.1", 9))  # sends nothing; just asks Windows which address it would use
    lan = lan.getsockname()[0]
    r = subprocess.Popen([os.path.join(root, "out", "test-relay.exe"), lan], stdout=subprocess.PIPE)
    atexit.register(r.kill)
dev = subprocess.Popen(["node", "-e", "0"] if live else ["node", "node_modules/wrangler/bin/wrangler.js", "dev", "--port", str(PORT), "--persist-to", tmp] +
                       sum((["--var", v] for v in ("TURN_KEY_ID:x", "TURN_KEY_SECRET:y", f"TURN_API:http://127.0.0.1:{PORT + 5}", f"RELAY:{lan}:3479")
                            if relayed), []), cwd=serve, stdout=logf, stderr=logf, env={**os.environ, "WRANGLER_SEND_METRICS": "false"})
atexit.register(lambda: subprocess.run(["taskkill", "/PID", str(dev.pid), "/T", "/F"], capture_output=True))
end = time.time() + 25
while not live and "Ready on" not in open(logf.name, encoding="utf-8", errors="replace").read() and time.time() < end:
    time.sleep(0.1)

n = 81 if live else 61 if relayed else 41
a, b = Win(n), Win(n + 1)
a.shot("1-home")
b.press(JOIN)
b.wait(CONNECT)
b.type("tiger")
b.press(CONNECT)
time.sleep(0.4)
b.shot("2-typo")
check(b.label(CONNECT) is not None, "a half-typed code stays on the page")
b.type("tiger 0000")
b.press(CONNECT)
check(b.wait(AGAIN), "a code nobody has is explained")
b.shot("3-wrong-code")
b.press(AGAIN)
b.wait(HOST)

a.press(HOST)
check(a.wait(COPY, 12), "the host gets a code")
a.shot("4-host-code")
# With --no-clip FILE, what would be copied goes to the file.
code = open(os.path.join(tmp, "clip.txt")).read()
b.press(JOIN)
b.wait(CONNECT)
b.type(code.lower().replace("-", " "))
b.shot("5-type")
b.press(CONNECT)
t = time.time()
check(a.wait(PLAY, 15) and b.wait(PLAY, 15), f"both connected {time.time() - t:.1f} s after the joiner pressed Connect, code typed in lower case")
time.sleep(1.5)
a.shot("6-connected-host")
b.shot("7-connected-join")

ga, gb = (socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in "ab")
ga.bind((f"127.0.0.{n}", 9103))
gb.bind((f"127.0.0.{n + 1}", 9103))
gb.settimeout(2)
ga.sendto(b"game", (f"127.77.0.{n}", 9103))
try:
    check(gb.recvfrom(100) == (b"game", (f"127.77.0.{n + 1}", 9103)), "game traffic flows between the windows")
except OSError as e:
    check(False, f"game traffic {e}")

a.press(BACK)
check(a.wait(HOST), "disconnecting goes back to the start")
check(b.wait(AGAIN, 2), "and the partner is told at once")
a.press(HOST)
check(a.wait(COPY, 12), "and hosting again works in the same window")
a.press(BACK)
check(a.wait(HOST), "a host can cancel")
if not relayed and not live:
    b.shot("8-lost")
    b.press(AGAIN)
    subprocess.run(["taskkill", "/PID", str(dev.pid), "/T", "/F"], capture_output=True)
    a.press(HOST)
    check(a.wait(AGAIN, 20), "a server that's down is explained")
    a.shot("9-no-server")
    a.press(DETAILS)
    time.sleep(0.3)
    d = open(os.path.join(tmp, "clip.txt")).read()
    check("host, stopped while preparing" in d, "copy details makes a report")
    # A server that answers the phone and says nothing.
    mute = socket.create_server(("127.0.0.1", PORT))
    a.press(AGAIN)
    a.wait(HOST)
    a.press(HOST)
    a.wait(BACK)
    time.sleep(1)
    t = time.time()
    a.press(BACK)
    check(a.wait(HOST, 5), f"cancelling doesn't hang on a silent server ({time.time() - t:.1f} s)")
    a.press(HOST)
    a.wait(BACK)
    time.sleep(1)
for w in (a, b):
    u.PostMessageW(w.h, 0x10, None, None)
time.sleep(2.5)
check(relayed or (a.p.poll() == 0 and b.p.poll() == 0), "both windows close cleanly")
print("ALL PASSED" if not fails else f"{fails} FAILED")
sys.stdout.flush()
sys.exit(fails != 0)
