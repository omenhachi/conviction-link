// One try at connecting two players: gets or uses a short code, connects, stays up. Runs on its own thread;
// the window only reads View and calls Cancel.
#pragma once
#include "core.h"
#include <winhttp.h>

#include <thread>

struct Options {
    std::string server = "https://conviction-link.gw2pcplus.workers.dev";
    bool stun = true, relayOnly = false;
};

struct Reply {
    int status = 0;  // 0 = no answer at all
    std::string body;
};

// Lets another thread cut a call short: closing the request makes it return at once.
struct Cutter {
    std::mutex m;
    HINTERNET open = nullptr;
    bool cut = false;
    bool Set(HINTERNET q) {
        std::lock_guard<std::mutex> g(m);
        open = cut ? nullptr : q;
        return !cut;
    }
    bool Take() {  // true = still ours to close
        std::lock_guard<std::mutex> g(m);
        bool mine = open != nullptr;
        open = nullptr;
        return mine;
    }
    void Cut() {
        std::lock_guard<std::mutex> g(m);
        cut = true;
        if (open) WinHttpCloseHandle(open);
        open = nullptr;
    }
};

inline Reply Call(Cutter* cutter, const std::string& server, const wchar_t* method, const std::string& path,
                  const std::string& key = "", const std::string& body = "") {
    Reply r;
    std::string all = server + path;
    std::wstring url(all.begin(), all.end());
    wchar_t host[256] = L"", rest[512] = L"";
    URL_COMPONENTS u{sizeof(u)};
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.lpszUrlPath = rest;
    u.dwUrlPathLength = 512;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return r;
    HINTERNET s = WinHttpOpen(L"ConvictionLink/0.3", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    int t = cutter ? 6000 : 1000;  // no cutter: a goodbye nobody should wait for
    WinHttpSetTimeouts(s, t, t, t, cutter ? 10000 : 1000);
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET q = WinHttpOpenRequest(c, method, rest, nullptr, nullptr, nullptr,
                                     u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    std::string auth = "Authorization: Bearer " + key;
    std::wstring head(auth.begin(), auth.end());
    bool set = cutter && cutter->Set(q);
    if ((!cutter || set) &&
        WinHttpSendRequest(q, key.empty() ? nullptr : head.c_str(), key.empty() ? 0 : (DWORD)-1, (void*)body.data(),
                           (DWORD)body.size(), (DWORD)body.size(), 0) &&
        WinHttpReceiveResponse(q, nullptr)) {
        DWORD code = 0, size = sizeof(code), got = 0;
        WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &size, nullptr);
        char buf[2048];
        while (WinHttpReadData(q, buf, sizeof(buf), &got) && got && r.body.size() < 8192) r.body.append(buf, got);
        r.status = (int)code;
    }
    if (!set || cutter->Take()) WinHttpCloseHandle(q);  // else Cut already did
    WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return r;
}

// "tiger 482 1" -> "TIGER-4821"; empty if it can't be a code.
inline std::string TidyCode(const std::string& in) {
    std::string w, n;
    for (char ch : in) {
        unsigned char c = (unsigned char)ch;
        if (c < 128 && isalpha(c)) {
            if (!n.empty()) return "";
            w += (char)toupper(c);
        } else if (c < 128 && isdigit(c)) {
            n += (char)c;
        } else if (!strchr(" -\t\r\n", ch) || !ch) {
            return "";
        }
    }
    return w.size() >= 3 && w.size() <= 6 && n.size() == 4 ? w + "-" + n : "";
}

enum Phase { GETTING, SHARING, CONNECTING, CONNECTED, ENDED };

struct View {
    Phase phase = GETTING;
    std::string code, problem;  // problem: why it ended
    std::string details;        // for a bug report: no addresses, no code
    int seconds = 0, ping = -1;
    bool relayed = false, lost = false;
};

class Session {
  public:
    Session(bool host, const std::string& code, const Options& o) : host_(host), opt_(o) {
        v_.code = code;
        t_ = std::thread([this] {
            Run();
            done_ = true;
        });
    }
    ~Session() {
        Cancel();
        t_.join();
    }
    void Cancel() {
        cancel_ = true;
        web_.Cut();
    }
    bool Done() const { return done_; }  // once true, destroying it is instant
    View Get() {
        std::lock_guard<std::mutex> g(m_);
        View v = v_;
        v.seconds = (int)((GetTickCount64() - since_) / 1000);
        return v;
    }
    bool Host() const { return host_; }

  private:
    void Go(Phase p) {
        std::lock_guard<std::mutex> g(m_);
        v_.phase = p;
        since_ = GetTickCount64();
    }
    void End(const std::string& why) {
        std::lock_guard<std::mutex> g(m_);
        v_.details = std::string(host_ ? "host" : "joiner") + ", stopped " + (v_.phase == GETTING ? "while preparing" : v_.phase == SHARING ? "while waiting" : "while connecting");
        v_.phase = ENDED;
        v_.problem = why;
    }
    static std::string Kinds(const Desc& d) {
        int n[4] = {};
        for (const Cand& c : d.cands) ++n[c.relay ? 3 : c.reflexive ? 2 : c.v6 ? 1 : 0];
        char t[80];
        snprintf(t, sizeof(t), "%d local, %d IPv6, %d public, %d relay", n[0], n[1], n[2], n[3]);
        return t;
    }
    static std::string Why(int status) {
        switch (status) {
            case 0: return "Can't reach the Conviction Link server. Check your internet connection and try again.";
            case 404: return "That code doesn't match a waiting host. Check it with your partner, or ask them for a new one.";
            case 409: return "That code has already been used. Ask your partner for a new one.";
            case 429: return "The server is busy, or that was a lot of tries. Wait a minute and try again.";
        }
        return "The server had a problem (" + std::to_string(status) + "). Try again in a moment.";
    }
    static std::vector<std::string> Lines(const std::string& s) {
        std::vector<std::string> l(1);
        for (char c : s)
            if (c == '\n') l.emplace_back();
            else l.back() += c;
        l.resize(std::max<size_t>(l.size(), 3));
        return l;
    }
    bool Wait(int ms) {  // false = cancelled
        for (; ms > 0 && !cancel_; ms -= 50) Sleep(50);
        return !cancel_;
    }

    void Run() {
        Connection link;
        link.relayOnly = opt_.relayOnly;
        Desc theirs;
        std::string why, code = v_.code, key;
        Reply r = Call(&web_, opt_.server, L"POST", host_ ? "/v1/host" : "/v1/rooms/" + code + "/join");
        if (r.status != 200) return End(Why(r.status));
        auto l = Lines(r.body);
        key = l[1];
        if (host_) code = l[0];
        else if (!ReadCode(l[0], theirs, why) || !theirs.offer) return End(why);
        std::string room = "/v1/rooms/" + code;
        auto giveUp = [&] {
            Call(nullptr, opt_.server, L"DELETE", room, key);
        };
        if (!link.Open(host_, opt_.stun, ReadRelay(l[2]), host_ ? nullptr : &theirs))
            return End("Couldn't start the connection. Restart Conviction Link and try again.");
        link.Local(theirs.ufrag, &cancel_);
        if (cancel_) return giveUp();
        if (!host_ && !link.Start(theirs)) return End("Couldn't start the connection. Try again.");
        r = Call(&web_, opt_.server, L"PUT", room + (host_ ? "/offer" : "/answer"), key, MakeCode(link.mine));
        if (cancel_) return giveUp();
        if (r.status != 204) {
            giveUp();
            return End(Why(r.status));
        }

        if (host_) {
            {
                std::lock_guard<std::mutex> g(m_);
                v_.code = code;
            }
            Go(SHARING);
            for (int misses = 0;;) {
                if (!Wait(Get().seconds < 60 ? 2000 : Get().seconds < 300 ? 5000 : 10000)) return giveUp();
                r = Call(&web_, opt_.server, L"GET", room + "/answer", key);
                if (cancel_) return giveUp();
                if (r.status == 200) break;
                if (r.status == 404) return End("Your code ran out. They last 15 minutes. Get a new one whenever you're ready.");
                misses = r.status == 204 ? 0 : misses + 1;  // a short internet hiccup is fine
                if (misses > 8) return End(Why(r.status));
            }
            if (!ReadCode(r.body, theirs, why) || theirs.offer || theirs.answers != link.mine.ufrag) return End(why);
            if (!link.Start(theirs)) return End("Couldn't start the connection. Try again.");
        }
        Go(CONNECTING);
        bool up = false;
        ULONGLONG looked = 0;
        while (Wait(50)) {
            auto s = link.Poll();
            if (s == Connection::LOST || (!up && Get().seconds >= 60)) {
                std::lock_guard<std::mutex> g(m_);
                v_.lost = up;
                v_.details = std::string(host_ ? "host" : "joiner") + (up ? ", dropped after " : ", gave up after ") +
                             std::to_string((GetTickCount64() - since_) / 1000) + " s" + (up ? v_.relayed ? ", relayed" : ", direct" : "") +
                             "\nThis PC: " + Kinds(link.mine) + "\nPartner: " + Kinds(theirs);
                v_.phase = ENDED;
                v_.problem = up && g_bye ? "Your partner disconnected."
                             : up ? "The connection to your partner dropped. They may have closed their window, or someone's internet hiccuped."
                                : "Couldn't reach your partner's PC. One of your routers or firewalls is probably blocking it.";
                return;
            }
            if (s != Connection::UP) continue;
            if (!up) Go(CONNECTED);
            up = true;
            if (GetTickCount64() - looked < 1000) continue;
            looked = GetTickCount64();
            std::lock_guard<std::mutex> g(m_);
            v_.ping = g_ping;
            v_.relayed = link.Relayed();
        }
    }

    bool host_;
    Options opt_;
    std::mutex m_;
    View v_;
    ULONGLONG since_ = GetTickCount64();
    std::atomic<bool> cancel_{false}, done_{false};
    Cutter web_;
    std::thread t_;
};
