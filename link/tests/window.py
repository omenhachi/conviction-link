"""Uses ConvictionLink the way a player does: keys and clipboard, in a hidden window.  python -I link/tests/window.py"""
import ctypes as C, os, subprocess, sys, time
from ctypes import wintypes as W

exe = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "out", "link-console.exe")
k, u = C.WinDLL("kernel32", use_last_error=True), C.WinDLL("user32")
for f in (k.GlobalLock, k.GlobalAlloc, u.GetClipboardData, k.CreateFileW):
    f.restype = C.c_void_p
k.GlobalLock.argtypes = k.GlobalUnlock.argtypes = [C.c_void_p]
k.GlobalAlloc.argtypes = [W.UINT, C.c_size_t]
u.SetClipboardData.argtypes = [W.UINT, C.c_void_p]


def clip(new=None):
    while not u.OpenClipboard(None):
        time.sleep(0.02)
    h = u.GetClipboardData(13)
    old = C.wstring_at(k.GlobalLock(h)) if h else None
    if h:
        k.GlobalUnlock(h)
    if new is not None:
        u.EmptyClipboard()
        b = C.create_unicode_buffer(new)
        m = k.GlobalAlloc(2, C.sizeof(b))
        C.memmove(k.GlobalLock(m), b, C.sizeof(b))
        k.GlobalUnlock(m)
        u.SetClipboardData(13, m)
    u.CloseClipboard()
    return old


if u.CountClipboardFormats() and not u.IsClipboardFormatAvailable(13):
    sys.exit("The clipboard holds something other than text; not touching it.")
saved = clip()
si = subprocess.STARTUPINFO(dwFlags=1, wShowWindow=0)
p = subprocess.Popen([exe], creationflags=0x10, startupinfo=si)  # its own console, hidden
fails = 0


class Key(C.Structure):
    _fields_ = [("type", W.WORD), ("pad", W.WORD), ("down", W.BOOL), ("rep", W.WORD), ("vk", W.WORD), ("sc", W.WORD), ("ch", W.WCHAR), ("ctl", W.DWORD)]


def check(ok, what):
    global fails
    print("ok  " if ok else "FAIL", what)
    sys.stdout.flush()
    fails += not ok


try:
    time.sleep(1)
    k.FreeConsole()
    assert k.AttachConsole(p.pid), C.get_last_error()
    con = lambda n: C.c_void_p(k.CreateFileW(n, 0xC0000000, 3, None, 3, 0, None))
    cin, cout = con("CONIN$"), con("CONOUT$")

    def press(ch):
        n = W.DWORD()
        for down in (1, 0):
            e = Key(1, 0, down, 1, 0, 0, ch, 0)
            k.WriteConsoleInputW(cin, C.byref(e), 1, C.byref(n))

    def screen():
        b, n = C.create_unicode_buffer(120 * 80), W.DWORD()
        k.ReadConsoleOutputCharacterW(cout, b, 120 * 80 - 1, W.DWORD(0), C.byref(n))
        return b.value

    def until(text, secs=30):
        end = time.time() + secs
        while time.time() < end and text not in screen():
            time.sleep(0.1)
        return text in screen()

    check(until("H (hosting) or J (joining)", 5), "asks host or join")
    press("\x03")
    press("h")
    check(until("already copied"), "Ctrl+C is ignored, H gives a code and copies it")
    check((clip() or "").startswith("SCC-HOST-"), "the code is on the clipboard")
    press("\r")
    check(until("That's a host's code", 5), "pasting your own code back is explained")
    clip("no code here, sorry")
    press("\r")
    check(until("There's no code in that", 5), "text without a code is explained")
    check(p.poll() is None, "still running")
finally:
    p.kill()
    clip(saved if saved is not None else "")
print("ALL PASSED" if not fails else f"{fails} FAILED")
sys.exit(fails != 0)
