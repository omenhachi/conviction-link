#pragma once
// ConvictionLink: joins two PCs directly so Conviction's LAN mode works over the internet.
//
//   game <-> 127.77.0.2 (this program) <== encrypted, direct ==> partner's copy <-> their game
//
// The partner's game appears at 127.77.0.2 on this PC. Whatever the game sends there goes to the
// partner's copy, which hands it to their game from the same port number, so both sides see an
// ordinary LAN. libjuice finds the way through both routers; the two codes are swapped by hand.
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "juice/juice.h"

extern "C" int juice_test_relay_only;  // our addition to libjuice

using Bytes = std::vector<uint8_t>;

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

// ---------------------------------------------------------------------------------------------
// Codes: everything the partner needs, as short text
// ---------------------------------------------------------------------------------------------
struct Cand {
    bool reflexive = false, relay = false;
    bool v6 = false;
    uint8_t addr[16] = {};
    uint16_t port = 0;
};
struct Desc {
    bool offer = false;
    std::string ufrag, pwd;
    std::string answers;  // in a joiner's code: the ufrag of the host's code it answers
    std::vector<Cand> cands;
};

const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-+";  // no _ * ~ ` |, which Discord treats as formatting

std::string B64(const Bytes& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        uint32_t v = in[i] << 16 | (i + 1 < in.size() ? in[i + 1] << 8 : 0) | (i + 2 < in.size() ? in[i + 2] : 0);
        size_t n = std::min<size_t>(3, in.size() - i) + 1;
        for (size_t k = 0; k < n; ++k) out += kB64[v >> (18 - 6 * k) & 63];
    }
    return out;
}

bool UnB64(const std::string& s, Bytes& out) {
    uint32_t v = 0;
    int bits = 0;
    for (char c : s) {
        const char* p = c ? strchr(kB64, c) : nullptr;
        if (!p) return false;
        v = v << 6 | (uint32_t)(p - kB64);
        if ((bits += 6) >= 8) out.push_back((uint8_t)(v >> (bits -= 8)));
    }
    return true;
}

uint16_t Crc(const uint8_t* p, size_t n) {
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= *p++ << 8;
        for (int i = 0; i < 8; ++i) c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x1021 : c << 1);
    }
    return c;
}

std::string MakeCode(const Desc& d) {
    Bytes b{1};
    for (const std::string* s : {&d.ufrag, &d.pwd, &d.answers}) {
        b.push_back((uint8_t)s->size());
        b.insert(b.end(), s->begin(), s->end());
    }
    b.push_back((uint8_t)d.cands.size());
    for (const Cand& c : d.cands) {
        b.push_back((uint8_t)((c.reflexive ? 1 : 0) | (c.v6 ? 2 : 0) | (c.relay ? 4 : 0)));
        b.insert(b.end(), c.addr, c.addr + (c.v6 ? 16 : 4));
        b.push_back((uint8_t)(c.port >> 8));
        b.push_back((uint8_t)c.port);
    }
    uint16_t crc = Crc(b.data(), b.size());
    b.push_back((uint8_t)(crc >> 8));
    b.push_back((uint8_t)crc);
    return (d.offer ? "SCC-HOST-" : "SCC-JOIN-") + B64(b);
}

// Finds a code anywhere in the text (a whole Discord message is fine).
bool ReadCode(const std::string& text, Desc& d, std::string& why) {
    d = Desc{};
    size_t at = text.find("SCC-HOST-");
    d.offer = at != std::string::npos;
    if (!d.offer) at = text.find("SCC-JOIN-");
    if (at == std::string::npos) {
        why = "There's no code in that.";
        return false;
    }
    why = "That code is incomplete or damaged. Ask for it again.";
    std::string s;
    for (size_t i = at + 9; i < text.size() && text[i] && strchr(kB64, text[i]); ++i) s += text[i];
    Bytes b;
    if (!UnB64(s, b) || b.size() < 8) return false;
    size_t end = b.size() - 2, i = 1;
    if (Crc(b.data(), end) != (b[end] << 8 | b[end + 1])) return false;
    if (b[0] != 1) {
        why = "That code is from a different version of ConvictionLink.";
        return false;
    }
    for (std::string* o : {&d.ufrag, &d.pwd, &d.answers}) {
        if (i >= end || i + 1 + b[i] > end) return false;
        o->assign(b.begin() + i + 1, b.begin() + i + 1 + b[i]);
        i += 1 + b[i];
        // These go into text lines for libjuice, so only the characters ICE allows.
        for (char c : *o)
            if (!isalnum((uint8_t)c) && c != '+' && c != '/') return false;
    }
    if (d.ufrag.size() < 4 || d.pwd.size() < 22 || i >= end) return false;
    int n = b[i++];
    if (!n || n > 30) return false;
    while (n--) {
        Cand c;
        if (i >= end) return false;
        c.reflexive = b[i] & 1;
        c.relay = b[i] & 4;
        c.v6 = b[i++] & 2;
        size_t len = c.v6 ? 16 : 4;
        if (i + len + 2 > end) return false;
        memcpy(c.addr, &b[i], len);
        i += len;
        c.port = (uint16_t)(b[i] << 8 | b[i + 1]);
        i += 2;
        d.cands.push_back(c);
    }
    return i == end;
}

Desc FromSdp(const char* sdp, bool offer) {
    Desc d;
    d.offer = offer;
    std::string all = sdp;
    int plain = 0, outside = 0;
    for (size_t p = 0; p < all.size();) {
        size_t e = all.find('\n', p);
        if (e == std::string::npos) e = all.size();
        std::string l = all.substr(p, e - p);
        p = e + 1;
        while (!l.empty() && l.back() == '\r') l.pop_back();
        char host[257], type[33];
        unsigned port;
        if (!l.compare(0, 12, "a=ice-ufrag:")) d.ufrag = l.substr(12);
        if (!l.compare(0, 10, "a=ice-pwd:")) d.pwd = l.substr(10);
        if (sscanf(l.c_str(), "a=candidate:%*s %*d UDP %*u %256s %u typ %32s", host, &port, type) != 3) continue;
        Cand c;
        c.reflexive = !strcmp(type, "srflx");
        c.relay = !strcmp(type, "relay");
        c.port = (uint16_t)port;
        if (inet_pton(AF_INET, host, c.addr) == 1) {
            if (!c.relay && (c.addr[0] == 127 || (c.addr[0] == 169 && c.addr[1] == 254))) continue;
        } else if (inet_pton(AF_INET6, host, c.addr) == 1) {
            c.v6 = true;
            if (c.addr[0] == 0xFE && (c.addr[1] & 0xC0) == 0x80) continue;
        } else {
            continue;
        }
        // Internet addresses come last, so they get their own room.
        if (c.reflexive || c.relay ? ++outside <= 4 : ++plain <= 10) d.cands.push_back(c);
    }
    return d;
}

std::string ToSdp(const Desc& d) {
    std::string s = "a=ice-ufrag:" + d.ufrag + "\r\na=ice-pwd:" + d.pwd + "\r\n";
    int i = 0;
    for (const Cand& c : d.cands) {
        char host[64], line[256];
        inet_ntop(c.v6 ? AF_INET6 : AF_INET, c.addr, host, sizeof(host));
        unsigned prio = (c.relay ? 0u : c.reflexive ? 100u : 126u) << 24 | (65535u - i) << 8 | 255u;
        ++i;
        snprintf(line, sizeof(line), "a=candidate:%d 1 UDP %u %s %u typ %s\r\n", i, prio, host, c.port,
                 c.relay ? "relay raddr 0.0.0.0 rport 0" : c.reflexive ? "srflx raddr 0.0.0.0 rport 0" : "host");
        s += line;
    }
    return s + "a=end-of-candidates\r\n";
}

// ---------------------------------------------------------------------------------------------
// Encryption: AES-256-GCM, key from both codes' secrets
// ---------------------------------------------------------------------------------------------
const size_t kHead = 9, kTag = 16;  // 0xC5, 8 byte counter; tag

struct Crypt {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    uint8_t mine = 0, theirs = 0;
    std::atomic<uint64_t> counter{0};
    std::mutex seenLock;
    uint64_t top = 0, seen = 0;  // replay window

    ~Crypt() {
        if (key) BCryptDestroyKey(key);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }

    bool Init(const std::string& a, const std::string& b, bool offer) {
        std::string s = "conviction-link-1|" + std::min(a, b) + "|" + std::max(a, b);
        BCRYPT_ALG_HANDLE sha;
        uint8_t k[32];
        if (BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) return false;
        NTSTATUS r = BCryptHash(sha, nullptr, 0, (PUCHAR)s.data(), (ULONG)s.size(), k, sizeof(k));
        BCryptCloseAlgorithmProvider(sha, 0);
        mine = offer ? 1 : 2;
        theirs = offer ? 2 : 1;
        return !r && !BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) &&
               !BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                                  sizeof(BCRYPT_CHAIN_MODE_GCM), 0) &&
               !BCryptGenerateSymmetricKey(alg, &key, nullptr, 0, k, sizeof(k), 0);
    }

    bool Run(bool enc, uint8_t dir, uint64_t ctr, const uint8_t* in, size_t n, uint8_t* out, uint8_t* tag) {
        uint8_t nonce[12] = {dir};
        memcpy(nonce + 4, &ctr, 8);
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = nonce;
        info.cbNonce = sizeof(nonce);
        info.pbTag = tag;
        info.cbTag = kTag;
        ULONG done = 0;
        auto f = enc ? BCryptEncrypt : BCryptDecrypt;
        return !f(key, (PUCHAR)in, (ULONG)n, &info, nullptr, 0, out, (ULONG)n, &done, 0) && done == n;
    }

    Bytes Seal(const Bytes& plain) {
        Bytes w(kHead + kTag + plain.size());
        uint64_t c = ++counter;
        w[0] = 0xC5;
        memcpy(&w[1], &c, 8);
        if (!Run(true, mine, c, plain.data(), plain.size(), &w[kHead + kTag], &w[kHead])) w.clear();
        return w;
    }

    bool Open(const uint8_t* p, size_t n, Bytes& plain) {
        if (n <= kHead + kTag || p[0] != 0xC5) return false;
        uint64_t c;
        uint8_t tag[kTag];
        memcpy(&c, p + 1, 8);
        memcpy(tag, p + kHead, kTag);
        plain.resize(n - kHead - kTag);
        if (!Run(false, theirs, c, p + kHead + kTag, plain.size(), plain.data(), tag)) return false;
        std::lock_guard<std::mutex> g(seenLock);
        if (c > top) {
            seen = c - top >= 64 ? 0 : seen << (c - top);
            seen |= 1;
            top = c;
            return true;
        }
        if (top - c >= 64 || seen >> (top - c) & 1) return false;
        seen |= 1ull << (top - c);
        return true;
    }
};

// ---------------------------------------------------------------------------------------------
// Messages. DATA: type, source port, target port, id, part, parts, payload
// ---------------------------------------------------------------------------------------------
enum : uint8_t { DATA = 1, PING = 2, PONG = 3, BYE = 4 };
const size_t kDataHead = 9, kPart = 1100;  // keeps every packet well below what home lines carry

struct Joiner {  // puts split packets back together
    struct Item {
        int parts = 0, have = 0;
        DWORD at = 0;
        std::vector<Bytes> part;
    };
    std::map<uint64_t, Item> items;

    bool Add(const Bytes& m, Bytes& out) {
        uint8_t idx = m[7], cnt = m[8];
        if (!cnt || idx >= cnt) return false;
        if (cnt == 1) {
            out.assign(m.begin() + kDataHead, m.end());
            return true;
        }
        DWORD now = GetTickCount();
        for (auto i = items.begin(); i != items.end();)
            i = now - i->second.at > 2000 ? items.erase(i) : std::next(i);
        uint64_t key = 0;
        memcpy(&key, &m[1], 6);
        if (items.size() >= 64 && !items.count(key)) return false;
        Item& it = items[key];
        if (!it.parts) {
            it.parts = cnt;
            it.at = now;
            it.part.resize(cnt);
        }
        if (it.parts != cnt || !it.part[idx].empty()) return false;
        it.part[idx].assign(m.begin() + kDataHead, m.end());
        if (++it.have < cnt) return false;
        out.clear();
        for (const Bytes& p : it.part) out.insert(out.end(), p.begin(), p.end());
        items.erase(key);
        return true;
    }
};

std::vector<Bytes> Split(uint16_t src, uint16_t dst, uint16_t id, const uint8_t* p, size_t n) {
    std::vector<Bytes> out;
    size_t cnt = n ? (n + kPart - 1) / kPart : 1;
    for (size_t i = 0; i < cnt; ++i) {
        size_t off = i * kPart, len = std::min(kPart, n - off);
        Bytes m{DATA, (uint8_t)src, (uint8_t)(src >> 8), (uint8_t)dst, (uint8_t)(dst >> 8),
                (uint8_t)id, (uint8_t)(id >> 8), (uint8_t)i, (uint8_t)cnt};
        m.insert(m.end(), p + off, p + off + len);
        out.push_back(std::move(m));
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// The link
// ---------------------------------------------------------------------------------------------
const uint16_t kPorts[] = {46000, 9103, 9113, 9100, 10196, 26000};  // LAN search, match, Sync; the rest are extras
const int kNeeded = 3;

in_addr g_peerIp, g_gameIp;
juice_agent_t* g_agent;
std::unique_ptr<Crypt> g_crypt;  // one per connection
bool g_offer;
std::atomic<bool> g_ready{false}, g_quit{false}, g_bye{false};
std::atomic<int> g_state{0}, g_ping{-1};
std::atomic<unsigned> g_out{0}, g_in{0}, g_refused{0}, g_bad{0}, g_early{0};
HANDLE g_gathered;

std::mutex g_lock;  // g_socks, g_allowed, g_joiner
std::map<uint16_t, SOCKET> g_socks;
std::set<uint16_t> g_allowed;  // game ports the partner may reach
Joiner g_joiner;
int g_bindError = 0;

// The partner's side of one port. g_lock held.
SOCKET PeerSocket(uint16_t port) {
    auto it = g_socks.find(port);
    if (it != g_socks.end()) return it->second;
    if (g_socks.size() >= 60) return INVALID_SOCKET;
    SOCKET s = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (s == INVALID_SOCKET) return s;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr = g_peerIp;
    BOOL off = FALSE;
    DWORD got;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &got, nullptr, nullptr);
    int kb = 256 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&kb, sizeof(kb));
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    if (bind(s, (sockaddr*)&a, sizeof(a))) {
        g_bindError = WSAGetLastError();  // no printing here: a paused window would hold up the match
        closesocket(s);
        return INVALID_SOCKET;
    }
    return g_socks[port] = s;
}

void SendMsg(const Bytes& m) {
    if (!g_ready) return;
    Bytes w = g_crypt->Seal(m);
    if (!w.empty()) juice_send(g_agent, (const char*)w.data(), w.size());
}

DWORD WINAPI GameThread(void*) {  // game -> partner
    std::vector<char> buf(65536);
    uint16_t id = 0;
    while (!g_quit) {
        std::vector<WSAPOLLFD> fds;
        std::vector<uint16_t> ports;
        {
            std::lock_guard<std::mutex> g(g_lock);
            for (auto& s : g_socks) {
                fds.push_back({s.second, POLLRDNORM, 0});
                ports.push_back(s.first);
            }
        }
        if (WSAPoll(fds.data(), (ULONG)fds.size(), 50) <= 0) continue;
        for (size_t i = 0; i < fds.size(); ++i) {
            if (!fds[i].revents) continue;
            for (int k = 0; k < 64; ++k) {
                sockaddr_in from{};
                int fl = sizeof(from);
                int n = recvfrom(fds[i].fd, buf.data(), (int)buf.size(), 0, (sockaddr*)&from, &fl);
                if (n < 0) break;
                uint16_t src = ntohs(from.sin_port);
                {
                    std::lock_guard<std::mutex> g(g_lock);
                    if (g_allowed.size() < 256) g_allowed.insert(src);  // answers may come back to it
                }
                ++g_out;
                for (const Bytes& m : Split(src, ports[i], ++id, (const uint8_t*)buf.data(), n)) SendMsg(m);
            }
        }
    }
    return 0;
}

void OnRecv(juice_agent_t*, const char* data, size_t n, void*) {  // partner -> game
    Bytes m, out;
    if (!g_ready) {  // the joiner can be first: this side hasn't read their code yet
        ++g_early;
        return;
    }
    if (!g_crypt->Open((const uint8_t*)data, n, m) || m.empty()) {
        ++g_bad;
        return;
    }
    if (m[0] == PING && m.size() == 9) {
        m[0] = PONG;
        SendMsg(m);
    } else if (m[0] == PONG && m.size() == 9) {
        uint64_t t, now;
        memcpy(&t, &m[1], 8);
        QueryPerformanceCounter((LARGE_INTEGER*)&now);
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        g_ping = (int)((now - t) * 1000 / f.QuadPart);
    } else if (m[0] == BYE) {
        g_bye = true;
    } else if (m[0] == DATA && m.size() >= kDataHead) {
        uint16_t src = (uint16_t)(m[1] | m[2] << 8), dst = (uint16_t)(m[3] | m[4] << 8);
        std::lock_guard<std::mutex> g(g_lock);
        if (!src || !g_allowed.count(dst)) {  // only the game's ports, never other programs on this PC
            ++g_refused;
            return;
        }
        if (!g_joiner.Add(m, out)) return;
        SOCKET s = PeerSocket(src);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(dst);
        a.sin_addr = g_gameIp;
        if (s != INVALID_SOCKET && sendto(s, (const char*)out.data(), (int)out.size(), 0, (sockaddr*)&a, sizeof(a)) >= 0)
            ++g_in;
    }
}

void OnState(juice_agent_t*, juice_state_t s, void*) { g_state = s; }
void OnGathered(juice_agent_t*, void*) { SetEvent(g_gathered); }


bool GameRunning() {
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32 e{sizeof(e)};
    bool found = false;
    for (BOOL ok = Process32First(h, &e); ok && !found; ok = Process32Next(h, &e))
        found = !_stricmp(e.szExeFile, "conviction_game.exe");
    CloseHandle(h);
    return found;
}

// Once per run: the partner's address on this PC. False = can't work; note may be set either way.
bool OpenPorts(const char* peer, const char* game, std::string& note) {
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    if (inet_pton(AF_INET, peer, &g_peerIp) != 1 || inet_pton(AF_INET, game, &g_gameIp) != 1) return false;
    if (!strcmp(peer, "127.77.0.2")) {  // tells our LAN mod to search through the link; held until we exit
        CreateMutexA(nullptr, FALSE, "ConvictionLink.Active");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            note = "ConvictionLink is already running in another window.";
            return false;
        }
    }
    std::lock_guard<std::mutex> g(g_lock);
    int i = 0;
    for (uint16_t p : kPorts) {
        bool needed = i++ < kNeeded;
        if (PeerSocket(p) != INVALID_SOCKET) continue;
        char t[200];
        snprintf(t, sizeof(t), "%sport %u is taken by Windows or another program (error %d). Please tell us this line.",
                 needed ? "Can't start: " : "Probably harmless: ", p, g_bindError);
        note = t;
        if (needed) return false;
    }
    return true;
}

struct Relay {
    std::string host, user, pass;  // host empty = none
    uint16_t port = 0;
};

// "host:port user password" from the server; anything else means no relay.
Relay ReadRelay(const std::string& s) {
    Relay r;
    size_t a = s.find(' '), b = s.rfind(' '), c = s.find(':');
    if (a == std::string::npos || a == b || c == std::string::npos || c > a) return r;
    r.port = (uint16_t)atoi(s.c_str() + c + 1);
    r.user = s.substr(a + 1, b - a - 1);
    r.pass = s.substr(b + 1);
    if (r.port) r.host = s.substr(0, c);
    return r;
}

// One connection, used from one thread: Open, Local, Remote, then Poll until it says lost.
struct Connection {
    Desc mine, partner;
    bool relayOnly = false, up = false;  // relayOnly: a joiner whose router blocks everything direct (tests)
    HANDLE thread = nullptr;
    ULONGLONG pinged = 0;

    // Before a joiner calls Local, it must know the host's description (theirs).
    bool Open(bool offer, bool stun, const Relay& relay, const Desc* theirs) {
        g_offer = offer;
        g_state = 0;
        g_ping = -1;
        g_out = g_in = g_refused = g_bad = g_early = 0;
        g_quit = g_bye = false;
        up = false;
        {
            std::lock_guard<std::mutex> g(g_lock);
            g_allowed.clear();
            g_allowed.insert(std::begin(kPorts), std::end(kPorts));
            g_joiner.items.clear();
        }
        juice_test_relay_only = relayOnly && !offer;
        juice_set_log_level(JUICE_LOG_LEVEL_NONE);
        juice_config_t cfg{};
        if (stun) {
            cfg.stun_server_host = "stun.cloudflare.com";
            cfg.stun_server_port = 3478;
        }
        juice_turn_server_t t{relay.host.c_str(), relay.user.c_str(), relay.pass.c_str(), relay.port};
        if (!relay.host.empty()) {
            cfg.turn_servers = &t;  // copied by libjuice
            cfg.turn_servers_count = 1;
        }
        cfg.cb_state_changed = OnState;
        cfg.cb_gathering_done = OnGathered;
        cfg.cb_recv = OnRecv;
        if (!g_gathered) g_gathered = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        ResetEvent(g_gathered);
        g_agent = juice_create(&cfg);
        return g_agent && (!theirs || !juice_set_remote_description(g_agent, ToSdp(*theirs).c_str()));
    }

    Desc Usable(Desc d) const {
        if (relayOnly && !g_offer) {  // tests
            std::vector<Cand> keep;
            for (const Cand& c : d.cands)
                if (c.relay) keep.push_back(c);
            d.cands = keep;
        }
        return d;
    }

    // This PC's description. Takes as long as finding the internet address does.
    const Desc& Local(const std::string& answers, const std::atomic<bool>* cancel = nullptr) {
        juice_gather_candidates(g_agent);
        for (int i = 0; i < 600 && !(cancel && *cancel) && WaitForSingleObject(g_gathered, 50) == WAIT_TIMEOUT; ++i) {
        }
        char sdp[JUICE_MAX_SDP_STRING_LEN];
        juice_get_local_description(g_agent, sdp, sizeof(sdp));
        mine = Usable(FromSdp(sdp, g_offer));
        mine.answers = answers;
        return mine;
    }

    bool Reachable() const {  // from outside this home
        for (const Cand& c : mine.cands)
            if (c.reflexive || c.relay || (c.v6 && (c.addr[0] & 0xE0) == 0x20)) return true;
        return false;
    }

    // The joiner starts before sending its answer, the host once it has the answer.
    bool Start(const Desc& theirs) {
        auto c = std::make_unique<Crypt>();
        if (!c->Init(mine.pwd, theirs.pwd, g_offer)) return false;
        g_crypt = std::move(c);
        partner = theirs;
        {  // whatever the game sent while nobody was connected isn't for this partner
            std::lock_guard<std::mutex> g(g_lock);
            char junk[2048];
            for (auto& s : g_socks)
                for (int i = 0; i < 5000 && (recv(s.second, junk, sizeof(junk), 0) >= 0 || WSAGetLastError() == WSAEMSGSIZE); ++i) {
                }
        }
        g_ready = true;
        if (g_offer && juice_set_remote_description(g_agent, ToSdp(theirs).c_str())) return false;
        juice_set_remote_gathering_done(g_agent);
        thread = CreateThread(nullptr, 0, GameThread, nullptr, 0, nullptr);
        return true;
    }

    enum Status { TRYING, UP, LOST };
    Status Poll() {
        int s = g_state;
        if (s == JUICE_STATE_FAILED || s == JUICE_STATE_DISCONNECTED || g_bye) return LOST;
        ULONGLONG now = GetTickCount64();
        if ((s == JUICE_STATE_CONNECTED || s == JUICE_STATE_COMPLETED) && now - pinged >= 1000) {
            Bytes m(9);
            m[0] = PING;
            QueryPerformanceCounter((LARGE_INTEGER*)&m[1]);
            SendMsg(m);
            pinged = now;
        }
        up |= g_ping >= 0;  // a reply means both sides have the right key
        return up ? UP : TRYING;
    }

    bool Relayed() const {
        char a[JUICE_MAX_CANDIDATE_SDP_STRING_LEN] = "", b[JUICE_MAX_CANDIDATE_SDP_STRING_LEN] = "";
        juice_get_selected_candidates(g_agent, a, sizeof(a), b, sizeof(b));
        if (strstr(a, "typ relay") || strstr(b, "typ relay")) return true;
        // The partner's relay can reach us before their code does, and then libjuice doesn't know it's a relay.
        char here[JUICE_MAX_ADDRESS_STRING_LEN] = "", there[JUICE_MAX_ADDRESS_STRING_LEN] = "";
        juice_get_selected_addresses(g_agent, here, sizeof(here), there, sizeof(there));
        for (const Cand& c : partner.cands) {
            char ip[64], full[80];
            inet_ntop(c.v6 ? AF_INET6 : AF_INET, c.addr, ip, sizeof(ip));
            snprintf(full, sizeof(full), c.v6 ? "[%s]:%u" : "%s:%u", ip, c.port);
            if (c.relay && !strcmp(full, there)) return true;
        }
        return false;
    }

    void Close() {
        g_quit = true;
        if (thread) {
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
            thread = nullptr;
        }
        for (int i = 0; up && !g_bye && i < 3; ++i) {  // so the partner knows at once; a few, in case one is lost
            SendMsg({BYE});
            Sleep(20);
        }
        if (g_agent) juice_destroy(g_agent);  // no callbacks after this
        g_agent = nullptr;
        g_ready = false;
        g_crypt.reset();
        std::lock_guard<std::mutex> g(g_lock);
        for (auto i = g_socks.begin(); i != g_socks.end();) {  // keep only the ones every connection uses
            if (std::find(std::begin(kPorts), std::end(kPorts), i->first) != std::end(kPorts)) {
                ++i;
                continue;
            }
            closesocket(i->second);
            i = g_socks.erase(i);
        }
    }
    ~Connection() { Close(); }
};
