"""The failures a tester is likeliest to meet, caused on purpose.  python -I link/tests/trouble.py  (about 50 s)"""
import atexit, os, shutil, subprocess, sys, tempfile, time

exe = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "out", "link-console.exe")
tmp = tempfile.mkdtemp()
P = lambda n: os.path.join(tmp, n)
procs, fails = [], 0
atexit.register(lambda: [p.kill() for p in procs if p.poll() is None])


def check(ok, what):
    global fails
    print("ok  " if ok else "FAIL", what)
    fails += not ok


def run(role, n, out, into, secs=60):
    p = subprocess.Popen([exe, role, "--no-stun", "--out", P(out), "--in", P(into), "--peer-ip", f"127.77.0.{n}",
                          "--game-ip", f"127.0.0.{n}", "--seconds", str(secs)], stdout=subprocess.PIPE, text=True)
    procs.append(p)
    return p


def wait(name):
    end = time.time() + 10
    while not os.path.exists(P(name)) and time.time() < end:
        time.sleep(0.05)


run("--host", 31, "host1", "never")
wait("host1")
j = run("--join", 32, "join1", "host1")
wait("join1")
h2 = run("--host", 33, "host2", "join1")  # a second try, answered with the first try's code
out = h2.communicate(timeout=15)[0]
check(h2.returncode == 3 and "older code" in out, "an old code is refused straight away")

run_h = run("--host", 34, "host3", "late", 49)
wait("host3")
j3 = run("--join", 35, "join3", "host3")
wait("join3")
j3.kill()  # nobody at the other end, which is what a blocking router looks like
shutil.copy(P("join3"), P("late"))
out = run_h.communicate(timeout=70)[0]
check("Still trying" in out and "CONNECTED" not in out, "a blocked connection says so after 45 s")
check("0:10" in out, "and shows the time meanwhile")
print("ALL PASSED" if not fails else f"{fails} FAILED")
sys.exit(fails != 0)
