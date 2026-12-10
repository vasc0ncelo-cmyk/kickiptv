// Cliente BitTorrent embutido (src/torrent.hpp): SHA-1, bencode, trackers (HTTP/UDP), metadados BEP 9 e download em ordem
// contra um semeador de teste na maquina local (sockets POSIX no lugar do sceNet).
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include "../src/torrent.hpp"

static uint8_t gen(uint64_t o) { uint64_t x = o * 0x9E3779B97F4A7C15ull; x ^= x >> 29; x *= 0xBF58476D1CE4E5B9ull; return (uint8_t)(x >> 24); }

struct TInfo {
    std::string infoRaw, hash, hashHex; uint32_t pieceLen = 0; uint64_t total = 0;
    std::vector<std::pair<std::string, uint64_t>> files;
};
static std::string benStr(const std::string &s) { return std::to_string(s.size()) + ":" + s; }
static TInfo makeTorrent(const std::vector<std::pair<std::string, uint64_t>> &files, uint32_t pieceLen, const std::string &name) {
    TInfo t; t.files = files; t.pieceLen = pieceLen;
    for (auto &f : files) t.total += f.second;
    std::string pieces;
    for (uint64_t p = 0; p * pieceLen < t.total; p++) {
        const uint64_t n = std::min<uint64_t>(pieceLen, t.total - p * pieceLen);
        std::vector<uint8_t> b(n); for (uint64_t i = 0; i < n; i++) b[i] = gen(p * pieceLen + i);
        pieces += bt::sha1(b.data(), b.size());
    }
    std::string fl = "l";
    for (auto &f : files) fl += "d6:lengthi" + std::to_string(f.second) + "e4:pathl" + benStr(f.first) + "ee";
    fl += "e";
    t.infoRaw = "d5:files" + fl + "4:name" + benStr(name) + "12:piece lengthi" + std::to_string(pieceLen) + "e6:pieces" + benStr(pieces) + "e";
    t.hash = bt::sha1(t.infoRaw.data(), t.infoRaw.size()); t.hashHex = bt::hexOf(t.hash);
    return t;
}

// ---- rede POSIX
static bt::NetOps posixOps() {
    bt::NetOps o;
    o.socketTcp = [] { return (int)socket(AF_INET, SOCK_STREAM, 0); };
    o.connectFd = [](int fd, const std::string &ip, uint16_t port) {
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); inet_pton(AF_INET, ip.c_str(), &a.sin_addr);
        return connect(fd, (sockaddr *)&a, sizeof a) == 0;
    };
    o.shutdownFd = [](int fd) { shutdown(fd, SHUT_RDWR); };
    o.send = [](int fd, const void *b, size_t n) { return (int)::send(fd, b, n, MSG_NOSIGNAL); };
    o.recv = [](int fd, void *b, size_t n, int ms) {
        pollfd p{fd, POLLIN, 0}; int r = poll(&p, 1, ms);
        if (r == 0) return -2; if (r < 0) return -1;
        int k = (int)::recv(fd, b, n, 0); return k > 0 ? k : (k == 0 ? 0 : -1);
    };
    o.close = [](int fd) { ::close(fd); };
    o.udp = [](const std::string &host, uint16_t port, const std::string &req, std::string &resp, int ms) {
        if (host != "127.0.0.1") return false;
        int s = socket(AF_INET, SOCK_DGRAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); inet_pton(AF_INET, host.c_str(), &a.sin_addr);
        sendto(s, req.data(), req.size(), 0, (sockaddr *)&a, sizeof a);
        pollfd p{s, POLLIN, 0}; bool ok = false;
        if (poll(&p, 1, ms) > 0) { char b[2048]; int k = (int)recv(s, b, sizeof b, 0); if (k > 0) { resp.assign(b, (size_t)k); ok = true; } }
        ::close(s); return ok;
    };
    return o;
}

// ---- semeador
struct Seeder {
    TInfo t; int lfd = -1; uint16_t port = 0; std::atomic<bool> stop{false}; std::atomic<int> corruptPiece{-1}; std::atomic<int> served{0}; std::atomic<int> conns{0};
    Seeder(const TInfo &ti) : t(ti) {
        lfd = socket(AF_INET, SOCK_STREAM, 0); int one = 1; setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;
        bind(lfd, (sockaddr *)&a, sizeof a); socklen_t l = sizeof a; getsockname(lfd, (sockaddr *)&a, &l); port = ntohs(a.sin_port); listen(lfd, 16);
        std::thread([this] { while (!stop) { pollfd p{lfd, POLLIN, 0}; if (poll(&p, 1, 100) > 0) { int c = accept(lfd, nullptr, nullptr); if (c >= 0) { conns++; std::thread([this, c] { serve(c); ::close(c); }).detach(); } } } }).detach();
    }
    ~Seeder() { stop = true; usleep(250000); ::close(lfd); }
    static bool rx(int fd, void *b, size_t n) { size_t g = 0; while (g < n) { int k = (int)recv(fd, (char *)b + g, n - g, 0); if (k <= 0) return false; g += (size_t)k; } return true; }
    static bool tx(int fd, const std::string &s) { size_t o = 0; while (o < s.size()) { int k = (int)send(fd, s.data() + o, s.size() - o, MSG_NOSIGNAL); if (k <= 0) return false; o += (size_t)k; } return true; }
    static std::string m(uint8_t id, const std::string &pl) { return bt::be32((uint32_t)pl.size() + 1) + std::string(1, (char)id) + pl; }
    void serve(int fd) {
        uint8_t hs[68]; if (!rx(fd, hs, 68)) return;
        std::string o(1, (char)19); o += "BitTorrent protocol"; o += std::string("\0\0\0\0\0\x10\0\0", 8); o += t.hash; o += "-SD0001-123456789012";
        if (!tx(fd, o)) return;
        tx(fd, m(20, std::string(1, 0) + "d1:md11:ut_metadatai2ee13:metadata_sizei" + std::to_string(t.infoRaw.size()) + "ee"));
        const size_t np = (size_t)((t.total + t.pieceLen - 1) / t.pieceLen);
        std::string bf((np + 7) / 8, (char)0xFF); tx(fd, m(5, bf));
        for (;;) {
            uint8_t lh[4]; if (!rx(fd, lh, 4)) return;
            uint32_t len = bt::rd32(lh); std::string pl(len, 0); if (len && !rx(fd, &pl[0], len)) return;
            if (!len) continue;
            const uint8_t id = (uint8_t)pl[0]; const unsigned char *d = (const unsigned char *)pl.data() + 1;
            if (id == 2) tx(fd, m(1, ""));
            else if (id == 6) {
                uint32_t pc = bt::rd32(d), off = bt::rd32(d + 4), n = bt::rd32(d + 8);
                std::string blk(n, 0); const uint64_t base = (uint64_t)pc * t.pieceLen + off;
                for (uint32_t i = 0; i < n; i++) blk[i] = (char)gen(base + i);
                int cp = corruptPiece.load(); if (cp == (int)pc && n) { blk[0] ^= 0x55; corruptPiece = -1; }
                served++;
                if (!tx(fd, m(7, bt::be32(pc) + bt::be32(off) + blk))) return;
            } else if (id == 20 && len > 1 && d[0] == 2) {
                bt::BVal v; size_t p = 0; std::string body(pl.begin() + 2, pl.end());
                if (!bt::bparse(body, p, v)) continue;
                const long long pc = v.num("piece"); const size_t off = (size_t)pc * 16384; if (off >= t.infoRaw.size()) continue;
                const std::string data = t.infoRaw.substr(off, 16384);
                tx(fd, m(20, std::string(1, 1) + "d8:msg_typei1e5:piecei" + std::to_string(pc) + "e10:total_sizei" + std::to_string(t.infoRaw.size()) + "ee" + data));
            }
        }
    }
};

static std::string expect(uint64_t off, size_t n) { std::string s(n, 0); for (size_t i = 0; i < n; i++) s[i] = (char)gen(off + i); return s; }

int main() {
    // --- SHA-1 e bencode
    assert(bt::hexOf(bt::sha1("abc", 3)) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    { std::string a(1000000, 'a'); assert(bt::hexOf(bt::sha1(a.data(), a.size())) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f"); }
    { bt::BVal v; size_t p = 0; std::string s = "d3:bari-5e3:fool1:a2:bbee"; assert(bt::bparse(s, p, v) && v.t == 'd' && v.num("bar") == -5 && v.get("foo")->l.size() == 2 && v.get("foo")->l[1].s == "bb" && p == s.size()); }
    { bt::BVal v; size_t p = 0; std::string s = "d3:bar5:ab"; assert(!bt::bparse(s, p, v)); }
    // --- tracker HTTP (resposta compacta) e lista de dicionarios
    { std::vector<std::pair<std::string, uint16_t>> pe; int iv = 0;
      std::string body = "d8:intervali900e5:peers12:" + std::string("\x7f\x00\x00\x01\x1f\x90\x0a\x00\x00\x02\x1a\xe1", 12) + "e";
      assert(bt::parseHttpAnnounce(body, pe, iv) && iv == 900 && pe.size() == 2 && pe[0].first == "127.0.0.1" && pe[0].second == 8080 && pe[1].second == 6881);
      pe.clear(); assert(!bt::parseHttpAnnounce("d14:failure reason3:badee", pe, iv));
      pe.clear(); assert(bt::parseHttpAnnounce("d8:intervali60e5:peersld2:ip7:1.2.3.44:porti99eeee", pe, iv) && pe.size() == 1 && pe[0].second == 99); }
    { std::string sc, host; uint16_t port; assert(bt::splitTrackerUrl("udp://tracker.example.org:6969/announce", sc, host, port) && sc == "udp" && host == "tracker.example.org" && port == 6969); }

    // --- torrent de varios arquivos (pecas de 256 KB): metadados, escolha do video, leitura em ordem, salto, peca corrompida
    {
        TInfo t = makeTorrent({{"a.txt", 100000}, {"Movie.mkv", 6000000}, {"z.srt", 5000}}, 262144, "Pack");
        Seeder sd(t); sd.corruptPiece = 3;
        auto tor = std::make_shared<bt::Torrent>(t.hashHex, std::vector<std::string>(), posixOps());
        tor->start(); tor->addPeer("127.0.0.1", sd.port);
        assert(tor->waitMetadata(8000, nullptr));
        uint64_t size = 0; std::string name;
        assert(tor->selectFile(-1, size, name) && name == "Movie.mkv" && size == 6000000);
        const uint64_t base = 100000;
        std::string got; std::vector<char> buf(1 << 20); uint64_t off = 0;
        while (off < size) { int64_t n = tor->read(off, buf.data(), buf.size(), nullptr, 15000); assert(n > 0); got.append(buf.data(), (size_t)n); off += (uint64_t)n; }
        assert(got == expect(base, (size_t)size));
        assert(tor->read(size, buf.data(), 10, nullptr, 1000) == 0);                     // fim do arquivo
        // salto para o fim e volta ao comeco (indice do MKV/MP4 no rodape)
        int64_t n = tor->read(size - 5000, buf.data(), 5000, nullptr, 15000); assert(n == 5000 && std::string(buf.data(), 5000) == expect(base + size - 5000, 5000));
        n = tor->read(1234567, buf.data(), 70000, nullptr, 15000); assert(n == 70000 && std::string(buf.data(), 70000) == expect(base + 1234567, 70000));
        n = tor->read(0, buf.data(), 100, nullptr, 15000); assert(n == 100 && std::string(buf.data(), 100) == expect(base, 100));
        assert(tor->badPieces() == 1);                                                  // a peca corrompida foi descartada e baixada de novo
        assert(tor->status().find("pares") != std::string::npos);
        tor->stop();
    }
    // --- metadados em varias partes (>16 KB) + escolha por indice + tracker UDP local entregando o par
    {
        TInfo t = makeTorrent({{"Big.mp4", 48u << 20}}, 16384, "Big");
        assert(t.infoRaw.size() > 40000);
        Seeder sd(t);
        // tracker UDP de teste
        int us = socket(AF_INET, SOCK_DGRAM, 0); sockaddr_in ua{}; ua.sin_family = AF_INET; ua.sin_addr.s_addr = htonl(INADDR_LOOPBACK); bind(us, (sockaddr *)&ua, sizeof ua);
        socklen_t ul = sizeof ua; getsockname(us, (sockaddr *)&ua, &ul); const uint16_t uport = ntohs(ua.sin_port);
        std::atomic<bool> ustop{false}; std::atomic<int> announces{0};
        std::thread ut([&] {
            while (!ustop) {
                pollfd p{us, POLLIN, 0}; if (poll(&p, 1, 100) <= 0) continue;
                char b[512]; sockaddr_in from{}; socklen_t fl = sizeof from; int k = (int)recvfrom(us, b, sizeof b, 0, (sockaddr *)&from, &fl); if (k < 16) continue;
                const unsigned char *u = (const unsigned char *)b; const uint32_t act = bt::rd32(u + 8);
                std::string r;
                if (act == 0) r = bt::be32(0) + std::string(b + 12, 4) + std::string("\x11\x22\x33\x44\x55\x66\x77\x88", 8);
                else if (act == 1 && k >= 98) { announces++; r = bt::be32(1) + std::string(b + 12, 4) + bt::be32(900) + bt::be32(0) + bt::be32(1) + std::string("\x7f\x00\x00\x01", 4) + std::string(1, (char)(sd.port >> 8)) + std::string(1, (char)(sd.port & 255)); }
                else continue;
                sendto(us, r.data(), r.size(), 0, (sockaddr *)&from, fl);
            }
        });
        auto tor = std::make_shared<bt::Torrent>(t.hashHex, std::vector<std::string>{"udp://127.0.0.1:" + std::to_string(uport) + "/announce"}, posixOps());
        tor->start();
        assert(tor->waitMetadata(10000, nullptr));
        assert(announces >= 1);
        uint64_t size = 0; std::string name; assert(tor->selectFile(0, size, name) && name == "Big.mp4" && size == (48u << 20));
        std::vector<char> buf(1 << 20); int64_t n = tor->read(5u << 20, buf.data(), buf.size(), nullptr, 15000);
        assert(n == (1 << 20) && std::string(buf.data(), (size_t)n) == expect(5u << 20, (size_t)n));
        tor->stop(); ustop = true; ut.join(); ::close(us);
    }
    // --- sem pares: read devolve -1 (sem progresso) em vez de travar; cancelamento imediato
    {
        TInfo t = makeTorrent({{"x.mkv", 300000}}, 65536, "X");
        auto tor = std::make_shared<bt::Torrent>(t.hashHex, std::vector<std::string>(), posixOps());
        assert(!tor->waitMetadata(300, nullptr));
        std::atomic<bool> ab{true}; assert(!tor->waitMetadata(5000, [&] { return ab.load(); }));
        tor->stop();
    }
    puts("test_bt OK");
    return 0;
}
