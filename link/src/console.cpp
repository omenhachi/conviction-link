// The same link in a plain console, with codes swapped by hand. No server needed; also what the tests drive.
#include "core.h"
#include <conio.h>

// ---------------------------------------------------------------------------------------------
// Clipboard, files, talking to the player
// ---------------------------------------------------------------------------------------------
bool OpenClip() {  // another program may be holding it for a moment
    for (int i = 0; i < 20; ++i) {
        if (OpenClipboard(nullptr)) return true;
        Sleep(50);
    }
    return false;
}

bool SetClip(const std::string& s) {
    if (!OpenClip()) return false;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, s.size() + 1);
    if (h) {
        memcpy(GlobalLock(h), s.c_str(), s.size() + 1);
        GlobalUnlock(h);
        if (!SetClipboardData(CF_TEXT, h)) GlobalFree(h);
    }
    CloseClipboard();
    return h != nullptr;
}

std::string GetClip() {
    std::string s;
    if (!OpenClip()) return s;
    if (HANDLE h = GetClipboardData(CF_TEXT))
        if (const char* p = (const char*)GlobalLock(h)) {
            s = p;
            GlobalUnlock(h);
        }
    CloseClipboard();
    return s;
}

std::string ReadAll(const char* path) {
    std::string s;
    if (FILE* f = fopen(path, "rb")) {
        char b[4096];
        size_t n;
        while ((n = fread(b, 1, sizeof(b), f)) > 0) s.append(b, n);
        fclose(f);
    }
    return s;
}

const char kOldCode[] = "That answers an older code of yours. Send your partner your newest one, then use what they send back.";

// mine: the host's own ufrag, which a joiner's code must answer.
Desc GetPartnerCode(const char* file, bool wantOffer, const std::string& mine) {
    Desc d;
    std::string why;
    if (file) {  // tests
        while (!ReadCode(ReadAll(file), d, why) || d.offer != wantOffer) Sleep(100);
        if (!wantOffer && d.answers != mine) {
            printf("%s\n", kOldCode);
            exit(3);
        }
        return d;
    }
    for (;;) {
        printf("\nCopy your partner's code from Discord, then press Enter here.\n");
        int c;
        while ((c = _getch()) != '\r' && c != EOF) {
        }
        if (!ReadCode(GetClip(), d, why)) printf("  %s\n", why.c_str());
        else if (d.offer != wantOffer)
            printf("  That's %s code. You need the one your partner sent you.\n", d.offer ? "a host's" : "a joiner's");
        else if (!wantOffer && d.answers != mine) printf("  %s\n", kOldCode);
        else return d;
    }
}

void GiveCode(const char* file, const std::string& code) {
    if (file) {
        std::string tmp = std::string(file) + ".tmp";
        if (FILE* f = fopen(tmp.c_str(), "wb")) {
            fwrite(code.data(), 1, code.size(), f);
            fclose(f);
        }
        MoveFileExA(tmp.c_str(), file, MOVEFILE_REPLACE_EXISTING);
        return;
    }
    bool ok = SetClip(code);
    printf("\nYour code%s:\n\n%s\n\nSend it to your partner in a PRIVATE message. It contains your internet address.\n",
           ok ? " (already copied)" : "", code.c_str());
}

// ---------------------------------------------------------------------------------------------
// Self test
// ---------------------------------------------------------------------------------------------
int g_fail = 0;
void Check(bool ok, const char* what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    g_fail += !ok;
}

int SelfTest() {
    const char* sdp =
        "a=ice-ufrag:ab+/\r\na=ice-pwd:0123456789abcdefghij+/\r\n"
        "a=candidate:1 1 UDP 2122317823 192.168.0.5 50000 typ host\r\n"
        "a=candidate:2 1 UDP 2122317567 2001:db8::7 50000 typ host\r\n"
        "a=candidate:3 1 UDP 2122317311 169.254.1.1 50000 typ host\r\n"
        "a=candidate:4 1 UDP 1686109951 203.0.113.9 61000 typ srflx raddr 0.0.0.0 rport 0\r\n"
        "a=candidate:5 1 UDP 100 198.51.100.4 62000 typ relay raddr 0.0.0.0 rport 0\r\n";
    Desc d = FromSdp(sdp, true), e;
    d.answers = "xy12";
    std::string why, code = MakeCode(d);
    Check(d.cands.size() == 4 && d.cands[3].relay, "reads addresses, leaves out unusable ones");
    std::string many = "a=ice-ufrag:abcd\r\n";
    for (int i = 1; i <= 25; ++i)
        many += "a=candidate:1 1 UDP 9 10.0.0." + std::to_string(i) + " 5000 typ " + (i < 25 ? "host\r\n" : "srflx\r\n");
    Desc lots = FromSdp(many.c_str(), true);
    Check(lots.cands.size() == 11 && lots.cands.back().reflexive, "the internet address survives a long list");
    Check(ReadCode("hey here you go: " + code + "\r\nhave fun", e, why) && ToSdp(e) == ToSdp(d) && e.offer && e.answers == "xy12",
          "code survives a round trip inside a message");
    bool caught = true;
    for (size_t i = 9; i < code.size(); ++i) {
        std::string t = code;
        t[i] = t[i] == 'A' ? 'B' : 'A';
        // The last letter can carry spare bits, so compare the meaning, not just the verdict.
        caught &= !ReadCode(t, e, why) || ToSdp(e) == ToSdp(d);
        caught &= !ReadCode(code.substr(0, i), e, why);
    }
    Check(caught, "changed or cut-off codes are refused");
    srand(1);
    for (int i = 0; i < 200000; ++i) {  // random bodies with a correct checksum must not crash the reader
        Bytes b(rand() % 60 + 1);
        for (auto& x : b) x = (uint8_t)rand();
        b[0] = 1;
        if (b.size() > 2) b[1] = (uint8_t)(rand() % 8);
        uint16_t c = Crc(b.data(), b.size());
        b.push_back((uint8_t)(c >> 8));
        b.push_back((uint8_t)c);
        ReadCode("SCC-HOST-" + B64(b), e, why);
    }
    Check(true, "200,000 nonsense codes handled");

    Crypt a, b, x;
    Check(a.Init("one", "two", true) && b.Init("two", "one", false) && x.Init("one", "other", false), "keys");
    Bytes msg(1200, 7), out, w = a.Seal(msg);
    Check(b.Open(w.data(), w.size(), out) && out == msg, "partner can read a packet");
    Check(!b.Open(w.data(), w.size(), out), "a repeated packet is refused");
    w = a.Seal(msg);
    Check(!x.Open(w.data(), w.size(), out), "someone without the codes can't read it");
    w[40] ^= 1;
    Check(!b.Open(w.data(), w.size(), out), "a changed packet is refused");
    Bytes w1 = a.Seal(msg), w2 = a.Seal(msg);
    Check(b.Open(w2.data(), w2.size(), out) && b.Open(w1.data(), w1.size(), out), "out of order is fine");

    bool all = true;
    Joiner j;
    for (size_t n : {0, 1, 1100, 1101, 5000, 65507}) {
        Bytes p(n);
        for (auto& y : p) y = (uint8_t)rand();
        auto parts = Split(9103, 9103, (uint16_t)n, p.data(), n);
        bool done = false;
        for (size_t i = parts.size(); i--;) done = j.Add(parts[i], out);
        all &= done && out == p;
    }
    Check(all, "split packets come back whole, up to 65,507 bytes");
    Bytes bad{DATA, 0, 0, 0, 0, 0, 0, 5, 2};
    Check(!j.Add(bad, out), "a nonsense part is refused");
    printf(g_fail ? "%d FAILED\n" : "ALL PASSED\n", g_fail);
    return g_fail != 0;
}

// ---------------------------------------------------------------------------------------------
int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const char *in = nullptr, *out = nullptr, *relay = "", *peer = "127.77.0.2", *game = "127.0.0.1";
    char role = 0;
    int seconds = 0;
    bool stun = true, relayOnly = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        bool more = i + 1 < argc;
        if (a == "--selftest") return SelfTest();
        else if (a == "--host") role = 'h';
        else if (a == "--join") role = 'j';
        else if (a == "--no-stun") stun = false;
        else if (a == "--relay-only") relayOnly = true;
        else if (a == "--relay" && more) relay = argv[++i];
        else if (a == "--in" && more) in = argv[++i];
        else if (a == "--out" && more) out = argv[++i];
        else if (a == "--peer-ip" && more) peer = argv[++i];
        else if (a == "--game-ip" && more) game = argv[++i];
        else if (a == "--seconds" && more) seconds = atoi(argv[++i]);
        else {
            printf("Unknown option %s\n", a.c_str());
            return 2;
        }
    }
    bool ask = !role;
    auto leave = [&](int code) {
        if (ask) {
            printf("\nPress any key to close.\n");
            _getch();
        }
        return code;
    };
    SetConsoleCtrlHandler(nullptr, TRUE);  // Ctrl+C is for copying here, not for quitting
    printf("CONVICTION LINK, swapping codes by hand\n"
           "Joins you and a partner directly, for Conviction's LAN mode. Start this BEFORE the game.\n");
    std::string note;
    bool ok = OpenPorts(peer, game, note);
    if (!note.empty()) printf("\n%s\n", note.c_str());
    if (!ok) return leave(1);
    if (ask) {
        while (GameRunning()) {  // the game picks its network when it starts
            printf("\nConviction is already running. Close it, then press any key here.\n");
            _getch();
        }
        printf("\nAre you H (hosting) or J (joining)? ");
        while (role != 'h' && role != 'j') {
            role = (char)tolower(_getch());
        }
        printf("%c\n", toupper(role));
    }
    bool host = role == 'h';
    Connection link;
    link.relayOnly = relayOnly;
    Desc theirs;
    if (!host) theirs = GetPartnerCode(in, true, "");
    if (!link.Open(host, stun, ReadRelay(relay), host ? nullptr : &theirs)) {
        printf("Couldn't start the connection.\n");
        return leave(1);
    }
    if (stun) printf("\nFinding your internet address...\n");
    link.Local(theirs.ufrag);
    if (stun && !link.Reachable())
        printf("\nCouldn't find your internet address, so only someone on your home network could join.\n");
    // The key needs both codes. The joiner has it now; the host gets it before connecting starts.
    if (!host && !link.Start(theirs)) return leave(1);
    GiveCode(out, MakeCode(link.mine));
    if (host) {
        theirs = GetPartnerCode(in, false, link.mine.ufrag);
        if (!link.Start(theirs)) return leave(1);
    }
    printf("\nConnecting... %s\n", host ? "" : "(waits up to 15 minutes for your partner to use your code)");

    ULONGLONG start = GetTickCount64(), said = 0, shown = 0;
    bool up = false, hinted = false;
    int result = 0;
    for (;;) {
        Sleep(50);
        ULONGLONG now = GetTickCount64();
        auto s = link.Poll();
        if (s == Connection::LOST) {
            printf(up ? "\nThe connection to your partner was lost. Close this and swap new codes to try again.\n"
                      : "\nCouldn't connect. One of your routers probably blocks it.\n");
            result = 1;
            break;
        }
        if (!up && !hinted && now - start >= (host ? 45000u : 120000u)) {
            hinted = true;
            printf(host ? "\r  Still trying. One of your routers probably blocks this, or your partner closed their window.\n"
                             "  Please tell us if it stays like this! You can both close this and start again with new codes.\n"
                           : "\r  Still waiting. Has your partner copied your code and pressed Enter? If so, one of your routers\n"
                             "  probably blocks this. Please tell us! You can both start again with new codes.\n");
        }
        if (!up && now - shown >= 1000) {
            shown = now;
            unsigned sec = (unsigned)((now - start) / 1000);
            printf("\r  %u:%02u ", sec / 60, sec % 60);
        }
        if (!up && s == Connection::UP) {
            up = true;
            said = now;
            printf("\nCONNECTED to your partner, %s. Ping %d ms.\n"
                   "Start Conviction, then Coop & Multiplayer > LAN. Keep this window open while you play.\n\n",
                   link.Relayed() ? "through the relay" : "directly", (int)g_ping);
        } else if (up && now - said >= 10000) {
            said = now;
            printf("\r  Ping %d ms, game packets sent %u, received %u        ", (int)g_ping, (unsigned)g_out, (unsigned)g_in);
        }
        if (seconds && now - start >= (ULONGLONG)seconds * 1000) break;
    }
    if (in) printf("\nstats: out %u in %u refused %u unreadable %u early %u ping %d\n", (unsigned)g_out, (unsigned)g_in,
                   (unsigned)g_refused, (unsigned)g_bad, (unsigned)g_early, (int)g_ping);
    return leave(result);
}
