// Teste do read-ahead de VOD (src/vodread.hpp) com servidor falso (latencia + falhas).
#include "../src/vodread.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <atomic>
#define CHECK(c) do { if (!(c)) { printf("FALHOU %d: %s\n", __LINE__, #c); exit(1); } } while (0)
static const uint64_t SIZE = 40u << 20;
static char byteAt(uint64_t i) { return (char)((i * 2654435761u) >> 13); }
struct Srv {
    std::atomic<int> calls{0}, failNext{0}; int latMs = 20; std::atomic<bool> allFail{false};
    std::atomic<int> concurrent{0}, maxConc{0};
    bool get(uint64_t off, uint64_t len, std::string &out, const std::atomic<bool> &cancel) {
        int c = ++concurrent; if (c > maxConc) maxConc = c;
        calls++;
        for (int i = 0; i < latMs / 5; i++) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); if (cancel.load()) { --concurrent; return false; } }
        --concurrent;
        if (allFail) return false;
        if (failNext > 0) { failNext--; return false; }
        out.clear();
        if (off >= SIZE) return true;
        uint64_t e = off + len; if (e > SIZE) e = SIZE;
        out.resize(e - off);
        for (uint64_t i = off; i < e; i++) out[i - off] = byteAt(i);
        return true;
    }
};
static bool readCheck(vod::Reader &r, uint64_t off, uint64_t n, const std::atomic<bool> &cx) {
    std::vector<char> b(n);
    int64_t g = r.read(off, b.data(), n, cx);
    if (g <= 0) return false;
    for (int64_t i = 0; i < g; i++) if (b[i] != byteAt(off + i)) return false;
    return true;
}
static std::string headOf(uint64_t n) { std::string h(n, 0); for (uint64_t i = 0; i < n; i++) h[i] = byteAt(i); return h; }
int main() {
    std::atomic<bool> nc{false};
    {   // leitura sequencial inteira confere o conteudo; janela limitada
        Srv s; vod::Config c; c.ahead = 4u << 20; c.firstChunk = 256u << 10; c.maxChunk = 1u << 20;
        vod::Reader r([&](uint64_t o, uint64_t l, std::string &b, const std::atomic<bool> &cx) { return s.get(o, l, b, cx); }, SIZE, headOf(256 << 10), c);
        uint64_t off = 0, maxWin = 0;
        std::vector<char> b(64 << 10);
        while (off < SIZE) {
            int64_t g = r.read(off, b.data(), b.size(), nc); CHECK(g > 0);
            for (int64_t i = 0; i < g; i++) CHECK(b[i] == byteAt(off + i));
            off += g; if (r.windowBytes() > maxWin) maxWin = r.windowBytes();
        }
        CHECK(off == SIZE); CHECK(r.read(SIZE, b.data(), 10, nc) == 0);
        CHECK(maxWin <= (4u << 20) + (1u << 20) + (4u << 20)); CHECK(s.maxConc == 1);
        CHECK(r.stopAndWait(2000));
    }
    {   // padrao do mpv: inicio -> final (indice) -> volta ao inicio -> salto longe
        Srv s; vod::Config c; c.firstChunk = 256u << 10;
        vod::Reader r([&](uint64_t o, uint64_t l, std::string &b, const std::atomic<bool> &cx) { return s.get(o, l, b, cx); }, SIZE, headOf(256 << 10), c);
        CHECK(readCheck(r, 0, 4096, nc));
        CHECK(readCheck(r, SIZE - 100000, 65536, nc));      // final: bloco direto
        CHECK(readCheck(r, SIZE - 50000, 4096, nc));        // ja no bloco do final
        CHECK(readCheck(r, 300000, 65536, nc));
        CHECK(readCheck(r, 20u << 20, 65536, nc));          // salto
        CHECK(readCheck(r, (20u << 20) + 65536, 65536, nc));
        CHECK(readCheck(r, 5u << 20, 65536, nc));           // volta
        CHECK(s.maxConc == 1);
        CHECK(r.stopAndWait(2000));
    }
    {   // falhas passageiras: recupera
        Srv s; s.failNext = 2; vod::Config c; c.firstChunk = 256u << 10;
        vod::Reader r([&](uint64_t o, uint64_t l, std::string &b, const std::atomic<bool> &cx) { return s.get(o, l, b, cx); }, SIZE, headOf(256 << 10), c);
        CHECK(readCheck(r, 1u << 20, 4096, nc));
        CHECK(r.stopAndWait(2000));
    }
    {   // falha permanente: erro (nao trava)
        Srv s; s.allFail = true; vod::Config c; c.firstChunk = 256u << 10;
        vod::Reader r([&](uint64_t o, uint64_t l, std::string &b, const std::atomic<bool> &cx) { return s.get(o, l, b, cx); }, SIZE, headOf(256 << 10), c);
        std::vector<char> b(100);
        CHECK(r.read(1u << 20, b.data(), 100, nc) == -1);
        CHECK(r.stopAndWait(2000));
    }
    {   // cancelamento no meio de pedido lento
        Srv s; s.latMs = 5000; vod::Config c; c.firstChunk = 256u << 10;
        vod::Reader r([&](uint64_t o, uint64_t l, std::string &b, const std::atomic<bool> &cx) { return s.get(o, l, b, cx); }, SIZE, headOf(256 << 10), c);
        std::atomic<bool> cx{false};
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); cx = true; r.abort(); });
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<char> b(100);
        CHECK(r.read(1u << 20, b.data(), 100, cx) == -1);
        t.join();
        CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 2.0);
        CHECK(r.stopAndWait(2000));
    }
    printf("OK\n");
}
