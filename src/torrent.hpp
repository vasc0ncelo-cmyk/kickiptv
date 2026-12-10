// Cliente BitTorrent embutido: baixa o filme DIRETO dos pares (sem servidor, sem Real-Debrid) e entrega ao player por leitura (offset, n).
//   magnet (infoHash + trackers) -> trackers HTTP/UDP acham pares -> metadados (BEP 9/10) -> pecas em ordem a partir de onde o player le.
// Sem dependencias do PS4: a rede entra por bt::NetOps (no app = sceNet/sceHttp; nos testes = sockets POSIX).
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace bt {

// ------------------------------------------------------------------------------------------------------------- SHA-1
struct Sha1 {
    uint32_t h[5]; uint64_t len = 0; uint8_t buf[64]; size_t bl = 0;
    Sha1() { h[0] = 0x67452301; h[1] = 0xEFCDAB89; h[2] = 0x98BADCFE; h[3] = 0x10325476; h[4] = 0xC3D2E1F0; }
    static uint32_t rol(uint32_t v, int s) { return (v << s) | (v >> (32 - s)); }
    void block(const uint8_t *p) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    void update(const uint8_t *d, size_t n) {
        len += n;
        while (n) {
            if (bl == 0 && n >= 64) { block(d); d += 64; n -= 64; continue; }
            size_t k = std::min(n, 64 - bl); memcpy(buf + bl, d, k); bl += k; d += k; n -= k;
            if (bl == 64) { block(buf); bl = 0; }
        }
    }
    std::string finish() {
        uint64_t bits = len * 8;
        uint8_t pad = 0x80; update(&pad, 1);
        uint8_t z = 0; while (bl != 56) update(&z, 1);
        uint8_t lb[8]; for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - 8 * i));
        update(lb, 8);
        std::string o(20, 0);
        for (int i = 0; i < 5; i++) { o[i * 4] = (char)(h[i] >> 24); o[i * 4 + 1] = (char)(h[i] >> 16); o[i * 4 + 2] = (char)(h[i] >> 8); o[i * 4 + 3] = (char)h[i]; }
        return o;
    }
};
inline std::string sha1(const void *d, size_t n) { Sha1 s; s.update((const uint8_t *)d, n); return s.finish(); }

inline std::string hexOf(const std::string &raw) { static const char *H = "0123456789abcdef"; std::string o; for (unsigned char c : raw) { o += H[c >> 4]; o += H[c & 15]; } return o; }
inline bool unhex(const std::string &h, std::string &raw) {
    if (h.size() != 40) return false;
    raw.clear();
    for (size_t i = 0; i < 40; i += 2) {
        auto v = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        int a = v(h[i]), b = v(h[i + 1]); if (a < 0 || b < 0) return false;
        raw += (char)(a * 16 + b);
    }
    return true;
}
inline std::string pctRaw(const std::string &raw) {          // %XX em todos os bytes nao alfanumericos (info_hash de tracker HTTP)
    std::string o; char b[4];
    for (unsigned char c : raw) { if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c; else { snprintf(b, sizeof b, "%%%02X", c); o += b; } }
    return o;
}

// ---------------------------------------------------------------------------------------------------------- bencode
struct BVal {
    char t = 0;                                   // i, s, l, d
    long long i = 0; std::string s; std::vector<BVal> l; std::vector<std::pair<std::string, BVal>> d;
    size_t b = 0, e = 0;                          // bytes originais [b, e) (para o hash do dicionario "info")
    const BVal *get(const char *k) const { for (auto &p : d) if (p.first == k) return &p.second; return nullptr; }
    std::string str(const char *k) const { const BVal *v = get(k); return v && v->t == 's' ? v->s : std::string(); }
    long long num(const char *k, long long def = 0) const { const BVal *v = get(k); return v && v->t == 'i' ? v->i : def; }
};
inline bool bparse(const std::string &s, size_t &p, BVal &o, int depth = 0) {
    if (depth > 40 || p >= s.size()) return false;
    o.b = p; const char c = s[p];
    if (c == 'i') {
        size_t e = s.find('e', p); if (e == std::string::npos) return false;
        o.t = 'i'; o.i = strtoll(s.substr(p + 1, e - p - 1).c_str(), nullptr, 10); p = e + 1;
    } else if (c == 'l' || c == 'd') {
        o.t = c; p++;
        for (;;) {
            if (p >= s.size()) return false;
            if (s[p] == 'e') { p++; break; }
            if (c == 'l') { BVal v; if (!bparse(s, p, v, depth + 1)) return false; o.l.push_back(std::move(v)); }
            else { BVal k; if (!bparse(s, p, k, depth + 1) || k.t != 's') return false; BVal v; if (!bparse(s, p, v, depth + 1)) return false; o.d.emplace_back(std::move(k.s), std::move(v)); }
        }
    } else if (c >= '0' && c <= '9') {
        size_t col = s.find(':', p); if (col == std::string::npos) return false;
        unsigned long long n = strtoull(s.substr(p, col - p).c_str(), nullptr, 10);
        if (n > s.size() || col + 1 + n > s.size()) return false;
        o.t = 's'; o.s = s.substr(col + 1, (size_t)n); p = col + 1 + (size_t)n;
    } else return false;
    o.e = p; return true;
}

// ------------------------------------------------------------------------------------------------------------ rede
struct NetOps {
    std::function<int()> socketTcp;                                                      // fd ou < 0
    std::function<bool(int fd, const std::string &ip, uint16_t port)> connectFd;         // bloqueante (o gerente corta com shutdown se demorar)
    std::function<void(int fd)> shutdownFd;                                              // acorda connect/recv presos
    std::function<int(int fd, const void *, size_t)> send;                               // bytes enviados ou < 0
    std::function<int(int fd, void *, size_t, int timeoutMs)> recv;                      // n > 0 | 0 fechou | -1 erro | -2 tempo esgotado
    std::function<void(int fd)> close;
    std::function<bool(const std::string &host, uint16_t port, const std::string &req, std::string &resp, int timeoutMs)> udp;   // tracker UDP
    std::function<bool(const std::string &url, std::string &body)> httpGet;              // tracker HTTP(S)
};

struct FileInfo { std::string name; uint64_t len = 0, off = 0; };

// Pares do tracker: lista compacta (6 bytes cada)
inline void parseCompact(const std::string &s, std::vector<std::pair<std::string, uint16_t>> &out) {
    for (size_t i = 0; i + 6 <= s.size(); i += 6) {
        const unsigned char *u = (const unsigned char *)s.data() + i;
        char ip[24]; snprintf(ip, sizeof ip, "%u.%u.%u.%u", u[0], u[1], u[2], u[3]);
        const uint16_t port = (uint16_t)(u[4] << 8 | u[5]);
        if (port && u[0]) out.emplace_back(ip, port);
    }
}
inline bool parseHttpAnnounce(const std::string &body, std::vector<std::pair<std::string, uint16_t>> &out, int &interval) {
    BVal v; size_t p = 0;
    if (!bparse(body, p, v) || v.t != 'd') return false;
    if (v.get("failure reason")) return false;
    interval = (int)v.num("interval", 900);
    const BVal *pr = v.get("peers");
    if (pr && pr->t == 's') parseCompact(pr->s, out);
    else if (pr && pr->t == 'l') for (auto &d : pr->l) { std::string ip = d.str("ip"); long long po = d.num("port"); if (!ip.empty() && po > 0 && po < 65536) out.emplace_back(ip, (uint16_t)po); }
    return true;
}
inline std::string be32(uint32_t v) { std::string o(4, 0); o[0] = (char)(v >> 24); o[1] = (char)(v >> 16); o[2] = (char)(v >> 8); o[3] = (char)v; return o; }
inline uint32_t rd32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

inline bool splitTrackerUrl(const std::string &u, std::string &scheme, std::string &host, uint16_t &port) {
    size_t a = u.find("://"); if (a == std::string::npos) return false;
    scheme = u.substr(0, a);
    size_t b = a + 3, e = u.find_first_of("/?", b);
    std::string hp = u.substr(b, e == std::string::npos ? std::string::npos : e - b);
    size_t c = hp.rfind(':');
    if (c != std::string::npos && hp.find(']') == std::string::npos) { host = hp.substr(0, c); port = (uint16_t)atoi(hp.c_str() + c + 1); }
    else { host = hp; port = scheme == "https" ? 443 : 80; }
    return !host.empty() && port != 0;
}

inline const std::vector<std::string> &defaultTrackers() {
    static const std::vector<std::string> t = {
        "udp://tracker.opentrackr.org:1337/announce", "udp://open.tracker.cl:1337/announce", "udp://tracker.torrent.eu.org:451/announce",
        "udp://open.stealth.si:80/announce", "udp://exodus.desync.com:6969/announce", "http://tracker.opentrackr.org:1337/announce",
        "udp://tracker.openbittorrent.com:6969/announce", "https://tracker.tamersunion.org:443/announce"};
    return t;
}

// ------------------------------------------------------------------------------------------------------------ motor
class Torrent : public std::enable_shared_from_this<Torrent> {
public:
    static constexpr uint32_t kBlock = 16384;
    Torrent(const std::string &hashHex, std::vector<std::string> trackers, NetOps ops) : ops_(std::move(ops)), trackers_(std::move(trackers)) {
        unhex(hashHex, hash_);
        peerId_ = "-KI0100-";
        srand((unsigned)std::chrono::steady_clock::now().time_since_epoch().count());
        for (int i = 0; i < 12; i++) peerId_ += (char)('0' + rand() % 10);
        t0_ = now();
    }
    ~Torrent() { stop(); }

    bool valid() const { return hash_.size() == 20; }
    void start() {
        if (!valid() || started_.exchange(true)) return;
        auto self = shared_from_this();
        std::vector<std::string> tr = trackers_;
        for (auto &d : defaultTrackers()) { if (tr.size() >= 10) break; if (std::find(tr.begin(), tr.end(), d) == tr.end()) tr.push_back(d); }
        for (auto &u : tr) std::thread([self, u] { self->trackerLoop(u); }).detach();
        std::thread([self] { self->managerLoop(); }).detach();
    }
    void stop() { stopped_ = true; }
    bool isStopped() const { return stopped_.load(); }
    void addPeer(const std::string &ip, uint16_t port) {
        std::lock_guard<std::mutex> l(m_);
        const std::string k = ip + ":" + std::to_string(port);
        if (seen_.insert(k).second) cand_.emplace_back(ip, port);
    }
    bool haveMetadata() { std::lock_guard<std::mutex> l(m_); return haveMeta_; }
    bool waitMetadata(int ms, const std::function<bool()> &abort) {
        const double end = now() + ms / 1000.0;
        while (now() < end && !stopped_) {
            if (haveMetadata()) return true;
            if (abort && abort()) return false;
            sleepMs(25);
        }
        return haveMetadata();
    }
    // idx < 0 ou invalido: o maior arquivo de video (ou o maior de todos)
    bool selectFile(int idx, uint64_t &size, std::string &name) {
        std::lock_guard<std::mutex> l(m_);
        if (!haveMeta_ || files_.empty()) return false;
        if (idx < 0 || (size_t)idx >= files_.size()) {
            int best = -1; uint64_t bs = 0; bool bestVid = false;
            for (size_t i = 0; i < files_.size(); i++) {
                const bool vid = isVideo(files_[i].name);
                if ((vid && !bestVid) || (vid == bestVid && files_[i].len > bs)) { best = (int)i; bs = files_[i].len; bestVid = vid; }
            }
            idx = best;
        }
        fileOff_ = files_[idx].off; fileLen_ = files_[idx].len; fileIdx_ = idx; size = fileLen_; name = files_[idx].name;
        curPiece_ = (int)(fileOff_ / pieceLen_);
        pinHead_ = curPiece_; pinHeadEnd_ = (int)((fileOff_ + std::min<uint64_t>(fileLen_, 3u << 20) - 1) / pieceLen_);
        pinTail_ = (int)((fileOff_ + fileLen_ - std::min<uint64_t>(fileLen_, 3u << 20)) / pieceLen_); pinTailEnd_ = (int)((fileOff_ + fileLen_ - 1) / pieceLen_);
        return true;
    }
    // Le do arquivo escolhido. >0 bytes | 0 fim | -1 sem progresso (stallMs) ou cancelado
    int64_t read(uint64_t off, char *buf, size_t n, const std::function<bool()> &abort, int stallMs = 45000) {
        if (n == 0) return 0;
        uint64_t fl, fo; { std::lock_guard<std::mutex> l(m_); fl = fileLen_; fo = fileOff_; }
        if (off >= fl) return 0;
        n = (size_t)std::min<uint64_t>(n, fl - off);
        size_t done = 0; uint64_t absPos = fo + off;
        while (done < n) {
            const int piece = (int)(absPos / pieceLen_);
            std::shared_ptr<std::vector<uint8_t>> pc;
            double lastProg = now(); uint64_t lastDl = 0; bool first = true;
            for (;;) {
                {
                    std::lock_guard<std::mutex> l(m_);
                    curPiece_ = piece;
                    auto it = have_.find(piece);
                    if (it != have_.end()) { pc = it->second; break; }
                    if (first) { lastDl = dlBytes_; first = false; }
                    if (dlBytes_ != lastDl) { lastDl = dlBytes_; lastProg = now(); }
                }
                if (stopped_ || (abort && abort())) return done ? (int64_t)done : -1;
                if (now() - lastProg > stallMs / 1000.0) return done ? (int64_t)done : -1;
                sleepMs(15);
            }
            const uint64_t pStart = (uint64_t)piece * pieceLen_;
            const size_t inOff = (size_t)(absPos - pStart);
            const size_t k = std::min(n - done, pc->size() - inOff);
            memcpy(buf + done, pc->data() + inOff, k);
            done += k; absPos += k;
        }
        return (int64_t)done;
    }
    std::string status() {
        std::lock_guard<std::mutex> l(m_);
        int act = 0; for (auto &p : peers_) if (p->state == 1) act++;
        char b[200];
        const double sp = speed_;
        if (!haveMeta_) snprintf(b, sizeof b, "Torrent: procurando pares (%d conectados, %d na fila)...", act, (int)cand_.size());
        else snprintf(b, sizeof b, "Torrent: %d pares | %.1f MB/s | %.0f MB baixados", act, sp / 1048576.0, dlBytes_ / 1048576.0);
        return b;
    }
    int activePeers() { std::lock_guard<std::mutex> l(m_); int a = 0; for (auto &p : peers_) if (p->state == 1) a++; return a; }
    uint64_t downloaded() { std::lock_guard<std::mutex> l(m_); return dlBytes_; }
    int badPieces() { std::lock_guard<std::mutex> l(m_); return badPieces_; }
    std::string infoHashRaw() const { return hash_; }

    // ---- ajustes (testes)
    int maxPeers = 30;

private:
    struct Blk { int piece, off, len; };
    struct Peer {
        std::string ip; uint16_t port = 0; std::atomic<int> fd{-1}; std::atomic<int> state{0};   // 0 conectando, 1 ativo, 2 morto
        double t0 = 0; bool abandoned = false;
        std::vector<uint8_t> bits; bool choked = true, interested = false; int metaId = 0; long long metaSize = 0;
        std::vector<Blk> out;
        bool has(int i) const { return i >= 0 && (size_t)(i / 8) < bits.size() && (bits[i / 8] & (0x80 >> (i % 8))); }
        void setHave(int i) { if (i < 0 || i > 4000000) return; if ((size_t)(i / 8) >= bits.size()) bits.resize(i / 8 + 1, 0); bits[i / 8] |= (uint8_t)(0x80 >> (i % 8)); }
    };
    struct PState { std::vector<uint8_t> buf; std::vector<uint8_t> got; std::vector<double> req; int nb = 0, rec = 0; };

    static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
    static bool isVideo(const std::string &n) {
        std::string e; size_t d = n.rfind('.'); if (d != std::string::npos) for (size_t i = d; i < n.size(); i++) e += (char)tolower((unsigned char)n[i]);
        return e == ".mkv" || e == ".mp4" || e == ".avi" || e == ".m4v" || e == ".mov" || e == ".ts" || e == ".webm" || e == ".wmv" || e == ".mpg" || e == ".flv";
    }
    uint32_t pieceSize(int i) const { return (uint32_t)(i == numPieces_ - 1 ? total_ - (uint64_t)i * pieceLen_ : pieceLen_); }
    int windowPieces() const { return (int)std::max<uint64_t>(4, std::min<uint64_t>(96, (40ull << 20) / std::max<uint64_t>(pieceLen_, 1))); }
    bool pinned(int i) const { return (i >= pinHead_ && i <= pinHeadEnd_) || (i >= pinTail_ && i <= pinTailEnd_); }

    // ---------------- trackers
    void trackerLoop(std::string url) {
        std::string scheme, host; uint16_t port = 0;
        if (!splitTrackerUrl(url, scheme, host, port)) return;
        double wait = 0;
        while (!stopped_) {
            for (double w = 0; w < wait && !stopped_; w += 0.25) sleepMs(250);
            if (stopped_) return;
            std::vector<std::pair<std::string, uint16_t>> peers; int interval = 0; bool ok = false;
            if (scheme == "udp") ok = announceUdp(host, port, peers, interval);
            else if (scheme == "http" || scheme == "https") ok = announceHttp(url, peers, interval);
            else return;
            if (ok) for (auto &p : peers) addPeer(p.first, p.second);
            int act = activePeers();
            wait = ok ? (act < 5 ? 45 : std::min(std::max(interval, 60), 600)) : 60;
        }
    }
    bool announceHttp(const std::string &url, std::vector<std::pair<std::string, uint16_t>> &peers, int &interval) {
        if (!ops_.httpGet) return false;
        std::string u = url + (url.find('?') == std::string::npos ? "?" : "&") + "info_hash=" + pctRaw(hash_) + "&peer_id=" + pctRaw(peerId_) +
                        "&port=6881&uploaded=0&downloaded=0&left=1073741824&compact=1&numwant=80&event=started";
        std::string body;
        if (!ops_.httpGet(u, body)) return false;
        return parseHttpAnnounce(body, peers, interval);
    }
    bool announceUdp(const std::string &host, uint16_t port, std::vector<std::pair<std::string, uint16_t>> &peers, int &interval) {
        if (!ops_.udp) return false;
        const uint32_t tx = (uint32_t)rand();
        std::string req = std::string("\x00\x00\x04\x17\x27\x10\x19\x80", 8) + be32(0) + be32(tx), resp;
        if (!ops_.udp(host, port, req, resp, 4000) || resp.size() < 16) return false;
        const unsigned char *r = (const unsigned char *)resp.data();
        if (rd32(r) != 0 || rd32(r + 4) != tx) return false;
        const std::string connId = resp.substr(8, 8);
        const uint32_t tx2 = (uint32_t)rand();
        std::string a = connId + be32(1) + be32(tx2) + hash_ + peerId_ + std::string(8, 0) + std::string("\x00\x00\x00\x00\x40\x00\x00\x00", 8) + std::string(8, 0) +
                        be32(2) + be32(0) + be32((uint32_t)rand()) + be32(0xFFFFFFFFu) + std::string("\x1a\xe1", 2);
        if (!ops_.udp(host, port, a, resp, 4000) || resp.size() < 20) return false;
        r = (const unsigned char *)resp.data();
        if (rd32(r) != 1 || rd32(r + 4) != tx2) return false;
        interval = (int)rd32(r + 8);
        parseCompact(resp.substr(20), peers);
        return true;
    }

    // ---------------- gerente de pares
    void managerLoop() {
        auto self = shared_from_this();
        while (!stopped_) {
            std::vector<std::pair<std::string, uint16_t>> go;
            {
                std::lock_guard<std::mutex> l(m_);
                const double t = now();
                int live = 0, connecting = 0;
                for (auto it = peers_.begin(); it != peers_.end();) {
                    Peer &p = **it;
                    const int st = p.state.load();
                    if (st == 2) { it = peers_.erase(it); continue; }
                    if (st == 0 && !p.abandoned && t - p.t0 > 7.0) { p.abandoned = true; if (ops_.shutdownFd && p.fd >= 0) ops_.shutdownFd(p.fd); }
                    if (st == 0 && !p.abandoned) connecting++;
                    if (st == 1) live++;
                    ++it;
                }
                int room = std::min(maxPeers - live - connecting, 12 - connecting);
                while (room > 0 && !cand_.empty() && (int)peers_.size() < maxPeers * 3) { go.push_back(cand_.front()); cand_.pop_front(); room--; }
            }
            for (auto &c : go) {
                auto p = std::make_shared<Peer>(); p->ip = c.first; p->port = c.second; p->t0 = now();
                { std::lock_guard<std::mutex> l(m_); peers_.push_back(p); }
                std::thread([self, p] { self->peerMain(p); }).detach();
            }
            sleepMs(300);
        }
    }

    // ---------------- sessao com um par
    bool sendAll(int fd, const std::string &s) {
        size_t o = 0;
        while (o < s.size()) { int n = ops_.send(fd, s.data() + o, s.size() - o); if (n <= 0) return false; o += (size_t)n; }
        return true;
    }
    // 1 = ok, 0 = tempo esgotado SEM nenhum byte, -1 = erro/fechou
    int recvExact(int fd, uint8_t *b, size_t n, int totalMs) {
        size_t got = 0; const double end = now() + totalMs / 1000.0;
        while (got < n) {
            if (stopped_) return -1;
            int slice = (int)std::max(50.0, std::min(1000.0, (end - now()) * 1000.0));
            int r = ops_.recv(fd, b + got, n - got, slice);
            if (r > 0) { got += (size_t)r; continue; }
            if (r == -2) { if (now() >= end) return got == 0 ? 0 : -1; continue; }
            return -1;
        }
        return 1;
    }
    static std::string msg(uint8_t id, const std::string &payload) { return be32((uint32_t)payload.size() + 1) + std::string(1, (char)id) + payload; }

    void peerMain(std::shared_ptr<Peer> p) {
        struct Fin { Torrent *t; std::shared_ptr<Peer> p; ~Fin() {
            { std::lock_guard<std::mutex> l(t->m_); t->releaseOut(*p); }
            if (p->fd >= 0 && t->ops_.close) t->ops_.close(p->fd);
            p->state = 2; } } fin{this, p};
        int fd = ops_.socketTcp ? ops_.socketTcp() : -1;
        if (fd < 0) return;
        p->fd = fd;
        if (!ops_.connectFd(fd, p->ip, p->port)) return;
        if (p->abandoned || stopped_) return;
        std::string hs(1, (char)19); hs += "BitTorrent protocol"; hs += std::string("\0\0\0\0\0\x10\0\0", 8); hs += hash_; hs += peerId_;
        if (!sendAll(fd, hs)) return;
        uint8_t in[68];
        if (recvExact(fd, in, 68, 8000) != 1) return;
        if (in[0] != 19 || memcmp(in + 1, "BitTorrent protocol", 19) != 0 || memcmp(in + 28, hash_.data(), 20) != 0) return;
        const bool remoteExt = (in[25] & 0x10) != 0;
        p->state = 1;
        if (remoteExt) { if (!sendAll(fd, msg(20, std::string(1, 0) + "d1:md11:ut_metadatai1ee1:v8:KickIPTVe"))) return; }
        double lastRx = now(); double lastKeep = now();
        std::vector<uint8_t> payload;
        while (!stopped_ && !p->abandoned) {
            uint8_t lh[4];
            int r = recvExact(fd, lh, 4, 1500);
            if (r < 0) return;
            if (r == 1) {
                uint32_t len = rd32(lh);
                if (len > (4u << 20)) return;
                payload.resize(len);
                if (len && recvExact(fd, payload.data(), len, 15000) != 1) return;
                lastRx = now();
                if (len && !handle(*p, fd, payload)) return;
            } else if (now() - lastRx > 40.0) return;                 // par mudo
            if (now() - lastKeep > 50) { lastKeep = now(); if (!sendAll(fd, be32(0))) return; }
            if (!pump(*p, fd)) return;
        }
    }

    bool handle(Peer &p, int fd, const std::vector<uint8_t> &m) {
        const uint8_t id = m[0]; const uint8_t *d = m.data() + 1; const size_t n = m.size() - 1;
        switch (id) {
        case 0: { std::lock_guard<std::mutex> l(m_); p.choked = true; releaseOut(p); break; }
        case 1: { std::lock_guard<std::mutex> l(m_); p.choked = false; break; }
        case 4: if (n >= 4) { std::lock_guard<std::mutex> l(m_); p.setHave((int)rd32(d)); } break;
        case 5: { std::lock_guard<std::mutex> l(m_); p.bits.assign(d, d + n); break; }
        case 7: if (n > 8) onBlock((int)rd32(d), (int)rd32(d + 4), d + 8, n - 8, p); break;
        case 20: return onExt(p, fd, d, n);
        default: break;
        }
        return true;
    }
    bool onExt(Peer &p, int fd, const uint8_t *d, size_t n) {
        if (n < 1) return true;
        const uint8_t eid = d[0];
        std::string body((const char *)d + 1, n - 1);
        BVal v; size_t pos = 0;
        if (!bparse(body, pos, v) || v.t != 'd') return true;
        if (eid == 0) {                                              // handshake estendido
            const BVal *mm = v.get("m");
            std::lock_guard<std::mutex> l(m_);
            if (mm && mm->t == 'd') p.metaId = (int)mm->num("ut_metadata", 0);
            p.metaSize = v.num("metadata_size", 0);
            if (!haveMeta_ && metaSize_ == 0 && p.metaSize > 0 && p.metaSize < (8 << 20)) { metaSize_ = (size_t)p.metaSize; meta_.assign(metaSize_, 0); const int np = (int)((metaSize_ + 16383) / 16384); metaGot_.assign(np, 0); metaReq_.assign(np, 0); }
            return true;
        }
        if (eid != 1) return true;                                   // ut_metadata (id que NOS anunciamos = 1)
        const int type = (int)v.num("msg_type", -1), piece = (int)v.num("piece", -1);
        if (type == 1) {
            const std::string data = body.substr(pos);
            std::lock_guard<std::mutex> l(m_);
            if (haveMeta_ || metaSize_ == 0 || piece < 0 || piece >= (int)metaGot_.size() || metaGot_[piece]) return true;
            const size_t off = (size_t)piece * 16384;
            const size_t want = std::min<size_t>(16384, metaSize_ - off);
            if (data.size() != want) return true;
            memcpy(&meta_[off], data.data(), want); metaGot_[piece] = 1;
            for (auto g : metaGot_) if (!g) return true;
            tryMetadata();
        } else if (type == 2) {
            std::lock_guard<std::mutex> l(m_);
            if (piece >= 0 && piece < (int)metaReq_.size()) metaReq_[piece] = 0;
        }
        (void)fd;
        return true;
    }
    void tryMetadata() {                                            // m_ travado
        if (sha1(meta_.data(), meta_.size()) != hash_) {            // corrompido: recomeca
            std::fill(metaGot_.begin(), metaGot_.end(), 0); std::fill(metaReq_.begin(), metaReq_.end(), 0); return;
        }
        BVal info; size_t pos = 0;
        if (!bparse(meta_, pos, info) || info.t != 'd') return;
        pieceLen_ = (uint32_t)info.num("piece length", 0);
        const std::string pcs = info.str("pieces");
        if (pieceLen_ == 0 || pcs.empty() || pcs.size() % 20) return;
        hashes_ = pcs; numPieces_ = (int)(pcs.size() / 20);
        files_.clear(); total_ = 0;
        const BVal *fl = info.get("files");
        if (fl && fl->t == 'l') {
            for (auto &f : fl->l) {
                FileInfo fi; fi.len = (uint64_t)f.num("length", 0);
                const BVal *path = f.get("path");
                if (path && path->t == 'l') for (auto &s : path->l) { if (!fi.name.empty()) fi.name += "/"; fi.name += s.s; }
                fi.off = total_; total_ += fi.len; files_.push_back(fi);
            }
        } else { FileInfo fi; fi.name = info.str("name"); fi.len = (uint64_t)info.num("length", 0); fi.off = 0; total_ = fi.len; files_.push_back(fi); }
        if (total_ == 0 || (uint64_t)numPieces_ * pieceLen_ < total_ || (uint64_t)(numPieces_ - 1) * pieceLen_ >= total_) { files_.clear(); return; }
        haveMeta_ = true;
    }

    void releaseOut(Peer &p) {                                      // m_ travado: devolve os blocos pedidos a este par
        for (auto &b : p.out) { auto it = state_.find(b.piece); if (it != state_.end()) { size_t j = (size_t)b.off / kBlock; if (j < it->second.req.size() && !it->second.got[j]) it->second.req[j] = 0; } }
        p.out.clear();
    }

    void onBlock(int piece, int off, const uint8_t *data, size_t len, Peer &p) {
        bool done = false;
        {
            std::lock_guard<std::mutex> l(m_);
            for (size_t i = 0; i < p.out.size(); i++) if (p.out[i].piece == piece && p.out[i].off == off) { p.out.erase(p.out.begin() + (long)i); break; }
            auto it = state_.find(piece);
            if (!haveMeta_ || it == state_.end()) return;
            PState &ps = it->second;
            const size_t j = (size_t)off / kBlock;
            if (off % kBlock || j >= (size_t)ps.nb || ps.got[j]) return;
            const uint32_t expect = (uint32_t)std::min<uint64_t>(kBlock, pieceSize(piece) - (uint64_t)off);
            if (len != expect) return;
            memcpy(ps.buf.data() + off, data, len); ps.got[j] = 1; ps.rec++;
            dlBytes_ += len; rateAcc_ += len;
            const double t = now(); if (t - rateT_ >= 1.0) { speed_ = rateAcc_ / (t - rateT_); rateAcc_ = 0; rateT_ = t; }
            done = ps.rec == ps.nb;
        }
        if (!done) return;
        std::vector<uint8_t> local;
        {   // tira o buffer do estado (ninguem mais escreve nele: todos os blocos chegaram) e confere o hash fora da trava
            std::lock_guard<std::mutex> l(m_);
            auto it = state_.find(piece);
            if (it == state_.end() || it->second.rec != it->second.nb) return;
            local = std::move(it->second.buf); state_.erase(it); verifying_.insert(piece);
        }
        const bool ok = sha1(local.data(), local.size()) == hashes_.substr((size_t)piece * 20, 20);
        std::lock_guard<std::mutex> l(m_);
        verifying_.erase(piece);
        if (ok) { have_[piece] = std::make_shared<std::vector<uint8_t>>(std::move(local)); evict(); }
        else badPieces_++;                                           // estado ja apagado: os blocos serao pedidos de novo
    }
    void evict() {                                                  // m_ travado: pecas longe do cursor saem da memoria
        const int win = windowPieces();
        for (auto it = have_.begin(); it != have_.end();) {
            const int i = it->first;
            if (!pinned(i) && (i < curPiece_ - 3 || i > curPiece_ + win + 8)) it = have_.erase(it); else ++it;
        }
        for (auto it = state_.begin(); it != state_.end();) {       // pedidos que ficaram para tras (o player pulou para outro ponto)
            const int i = it->first;
            if (!pinned(i) && (i < curPiece_ || i > curPiece_ + win + 8)) it = state_.erase(it); else ++it;
        }
    }

    // pede metadados / blocos conforme o estado deste par
    bool pump(Peer &p, int fd) {
        std::string out;
        {
            std::lock_guard<std::mutex> l(m_);
            const double t = now();
            if (!haveMeta_) {
                if (p.metaId > 0 && metaSize_ > 0) {
                    for (size_t i = 0; i < metaGot_.size(); i++)
                        if (!metaGot_[i] && t - metaReq_[i] > 6.0) { metaReq_[i] = t; out += msg(20, std::string(1, (char)p.metaId) + "d8:msg_typei0e5:piecei" + std::to_string(i) + "ee"); break; }
                }
            } else {
                const int win = windowPieces();
                bool want = false;
                for (int i = curPiece_; i < std::min(numPieces_, curPiece_ + win) && !want; i++) if (!have_.count(i) && p.has(i)) want = true;
                if (!want && pinTailEnd_ >= 0) for (int i = pinTail_; i <= pinTailEnd_ && i < numPieces_ && !want; i++) if (!have_.count(i) && p.has(i)) want = true;
                if (want && !p.interested) { p.interested = true; out += msg(2, ""); }
                if (!p.choked && p.interested) {
                    for (size_t i = 0; i < p.out.size();) {                 // pedidos vencidos (par lento) voltam para a fila
                        auto it = state_.find(p.out[i].piece);
                        if (it == state_.end()) { p.out.erase(p.out.begin() + (long)i); continue; }
                        const size_t j = (size_t)p.out[i].off / kBlock;
                        if (j < it->second.req.size() && !it->second.got[j] && t - it->second.req[j] > 20.0) { it->second.req[j] = 0; p.out.erase(p.out.begin() + (long)i); continue; }
                        ++i;
                    }
                    while (p.out.size() < 10) {
                        Blk b;
                        if (!pickBlock(p, b, t)) break;
                        p.out.push_back(b);
                        out += msg(6, be32((uint32_t)b.piece) + be32((uint32_t)b.off) + be32((uint32_t)b.len));
                    }
                }
            }
        }
        return out.empty() || sendAll(fd, out);
    }
    bool pickBlock(Peer &p, Blk &b, double t) {                     // m_ travado
        const int win = windowPieces();
        for (int i = curPiece_; i < std::min(numPieces_, curPiece_ + win); i++) {
            if (have_.count(i) || verifying_.count(i) || !p.has(i)) continue;
            PState &ps = state_[i];
            if (ps.buf.empty()) {
                const uint32_t sz = pieceSize(i);
                ps.buf.assign(sz, 0); ps.nb = (int)((sz + kBlock - 1) / kBlock); ps.got.assign(ps.nb, 0); ps.req.assign(ps.nb, 0); ps.rec = 0;
            }
            for (int j = 0; j < ps.nb; j++) {
                if (ps.got[j]) continue;
                if (ps.req[j] != 0 && t - ps.req[j] < 20.0) continue;
                ps.req[j] = t;
                b.piece = i; b.off = (int)(j * kBlock); b.len = (int)std::min<uint64_t>(kBlock, pieceSize(i) - (uint64_t)j * kBlock);
                return true;
            }
        }
        // pecas fixas (cabecalho/rodape do arquivo): o player le o indice do MP4/MKV no fim
        for (int i = pinTailEnd_ >= 0 ? pinTail_ : 0; pinTailEnd_ >= 0 && i <= pinTailEnd_ && i < numPieces_; i++) {
            if (have_.count(i) || verifying_.count(i) || !p.has(i) || (i >= curPiece_ && i < curPiece_ + win)) continue;
            PState &ps = state_[i];
            if (ps.buf.empty()) { const uint32_t sz = pieceSize(i); ps.buf.assign(sz, 0); ps.nb = (int)((sz + kBlock - 1) / kBlock); ps.got.assign(ps.nb, 0); ps.req.assign(ps.nb, 0); ps.rec = 0; }
            for (int j = 0; j < ps.nb; j++) {
                if (ps.got[j] || (ps.req[j] != 0 && t - ps.req[j] < 20.0)) continue;
                ps.req[j] = t; b.piece = i; b.off = (int)(j * kBlock); b.len = (int)std::min<uint64_t>(kBlock, pieceSize(i) - (uint64_t)j * kBlock);
                return true;
            }
        }
        return false;
    }

    NetOps ops_;
    std::vector<std::string> trackers_;
    std::string hash_, peerId_;
    std::atomic<bool> stopped_{false}, started_{false};
    std::mutex m_;
    std::deque<std::pair<std::string, uint16_t>> cand_;
    std::set<std::string> seen_;
    std::vector<std::shared_ptr<Peer>> peers_;
    // metadados
    bool haveMeta_ = false; size_t metaSize_ = 0; std::string meta_; std::vector<uint8_t> metaGot_; std::vector<double> metaReq_;
    uint32_t pieceLen_ = 0; int numPieces_ = 0; uint64_t total_ = 0; std::string hashes_; std::vector<FileInfo> files_;
    // arquivo e pecas
    uint64_t fileOff_ = 0, fileLen_ = 0; int fileIdx_ = -1; int curPiece_ = 0;
    int pinHead_ = 0, pinHeadEnd_ = -1, pinTail_ = 0, pinTailEnd_ = -1;
    std::map<int, PState> state_; std::set<int> verifying_; std::map<int, std::shared_ptr<std::vector<uint8_t>>> have_;
    uint64_t dlBytes_ = 0, rateAcc_ = 0; double rateT_ = 0, speed_ = 0, t0_ = 0; int badPieces_ = 0;
};

// Um torrent por vez (o do video em andamento). acquire() para os outros.
struct Registry { std::mutex m; std::map<std::string, std::shared_ptr<Torrent>> t; };
inline Registry &registry() { static Registry *r = new Registry; return *r; }
inline std::shared_ptr<Torrent> acquire(const std::string &hashHex, const std::vector<std::string> &trackers, const NetOps &ops) {
    Registry &R = registry(); std::lock_guard<std::mutex> l(R.m);
    std::string lh; for (char c : hashHex) lh += (char)tolower((unsigned char)c);
    for (auto it = R.t.begin(); it != R.t.end();) { if (it->first != lh || it->second->isStopped()) { it->second->stop(); it = R.t.erase(it); } else ++it; }
    auto f = R.t.find(lh); if (f != R.t.end()) return f->second;
    auto t = std::make_shared<Torrent>(lh, trackers, ops);
    if (!t->valid()) return nullptr;
    R.t[lh] = t; t->start(); return t;
}
inline void releaseAll() { Registry &R = registry(); std::lock_guard<std::mutex> l(R.m); for (auto &p : R.t) p.second->stop(); R.t.clear(); }
inline std::string currentStatus() { Registry &R = registry(); std::lock_guard<std::mutex> l(R.m); for (auto &p : R.t) return p.second->status(); return std::string(); }

}  // namespace bt
