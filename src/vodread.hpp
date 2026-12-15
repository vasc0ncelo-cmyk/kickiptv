#pragma once
// Leitura com read-ahead para VOD (khttp://): uma thread busca blocos em SEQUENCIA na frente do mpv, na MESMA conexao
// (o painel limita a 1 conexao por usuario), enquanto o mpv le do buffer. Sem isso cada leitura era um pedido sincrono
// (latencia 3-5 s de ida e volta + transferencia) e o video pausava por falta de dados.
// Sem condition_variable com espera temporizada (PS4): mutex + sleep curto.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace vod {

// Busca [off, off+len) -> out. true = respondeu (out vazio = fim do arquivo). false = falhou/cancelado.
using Fetch = std::function<bool(uint64_t off, uint64_t len, std::string &out, const std::atomic<bool> &cancel)>;

struct Config {
    uint64_t ahead = 16u << 20;      // quanto ler na frente do mpv
    uint64_t behind = 1u << 20;      // quanto guardar atras (re-leituras curtas do demuxer)
    uint64_t firstChunk = 1u << 20;  // 1o bloco (sem medida de velocidade)
    uint64_t maxChunk = 8u << 20;
    uint64_t tailWin = 12u << 20;    // perto do fim (indice do MP4): pedido direto ate o fim, guardado a parte
    uint64_t nearGap = 1536u << 10;  // leitura um pouco a frente da janela (<= 1,5 MB): espera o worker. Mais longe = PULA na hora. (Era 8 MB: a retomada do filme no minuto 0:45, ~11 MB a frente, esperava o download sequencial passar por tudo, ~17 s)
    int waitMs = 60000;              // espera maxima por dado
    int maxFails = 3;                // falhas seguidas do worker antes de desistir
};

class Reader {
public:
    Reader(Fetch f, uint64_t size, std::string head, Config c = Config()) : fetch_(std::move(f)), size_(size), head_(std::move(head)), cfg_(c) {
        winOff_ = head_.size(); readPos_ = winOff_;
        th_ = std::thread([this] { run(); });
    }
    ~Reader() { stopAndWait(5000); if (th_.joinable()) th_.detach(); }

    // >0 bytes, 0 = fim, -1 = erro/cancelado
    int64_t read(uint64_t off, char *buf, uint64_t n, const std::atomic<bool> &cancel) {
        if (n == 0) return 0;
        if (off >= size_) return 0;
        if (off < head_.size()) return copy(head_, 0, off, buf, n);
        {
            std::lock_guard<std::mutex> l(m_);
            if (!tail_.empty() && off >= tailOff_ && off < tailOff_ + tail_.size()) return copy(tail_, tailOff_, off, buf, n);
        }
        const auto t0 = std::chrono::steady_clock::now();
        bool repositioned = false;
        for (;;) {
            bool doTail = false;
            if (cancel.load() || abort_.load()) return -1;
            {
                std::lock_guard<std::mutex> l(m_);
                if (off >= winOff_ && off < winOff_ + win_.size()) {
                    const int64_t r = copy(win_, winOff_, off, buf, n);
                    readPos_ = off + (uint64_t)r;
                    return r;
                }
                if (eof_ && off >= winOff_ + win_.size() && winOff_ + win_.size() >= size_) return 0;
                if (failed_) return -1;
                const uint64_t end = winOff_ + win_.size();
                const bool near = off >= winOff_ && off <= end + cfg_.nearGap;
                const bool inTail = size_ - off <= cfg_.tailWin && off + cfg_.tailWin > size_;
                if (!near && !repositioned && !inTail) {         // salto: recomeca a janela no novo ponto
                    win_.clear(); winOff_ = off; readPos_ = off; seekGen_++; eof_ = false; fails_ = 0;
                    repositioned = true; wcancel_ = true;
                } else if (!near && inTail) {
                    doTail = true;                                // fora do lock: busca direto (abaixo)
                } else if (near) {
                    readPos_ = off;
                }
            }
            if (!doTail) {
                if (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() > cfg_.waitMs) return -1;
                sleepMs(10);
                continue;
            }
            {
                std::string body;
                bool ok = false;
                {
                    std::lock_guard<std::mutex> fl(fetchMx_);
                    ok = fetch_(off, size_ - off, body, cancel);
                }
                if (!ok) return -1;
                if (body.empty()) return 0;
                std::lock_guard<std::mutex> l(m_);
                tail_ = std::move(body); tailOff_ = off;
                return copy(tail_, tailOff_, off, buf, n);
            }
        }
    }
    void abort() { abort_ = true; wcancel_ = true; }
    // Para a thread (ate ms). false = ainda presa na rede (o chamador deve NAO liberar o que a thread usa).
    bool stopAndWait(int ms) {
        stop_ = true; wcancel_ = true; abort_ = true;
        for (int i = 0; i < ms / 5 && !done_.load(); i++) sleepMs(5);
        if (done_.load() && th_.joinable()) th_.join();
        return done_.load();
    }
    uint64_t windowBytes() { std::lock_guard<std::mutex> l(m_); return win_.size(); }
    double bps() const { return bps_.load(); }

private:
    static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
    static int64_t copy(const std::string &d, uint64_t d0, uint64_t off, char *buf, uint64_t n) {
        uint64_t from = off - d0, take = d.size() - from;
        if (take > n) take = n;
        memcpy(buf, d.data() + from, (size_t)take);
        return (int64_t)take;
    }
    void run() {
        while (!stop_.load()) {
            uint64_t next = 0, len = 0, gen = 0;
            {
                std::lock_guard<std::mutex> l(m_);
                next = winOff_ + win_.size();
                const bool idle = failed_ || eof_ || next >= size_ || next >= readPos_ + cfg_.ahead;
                if (idle) { /* espera */ }
                else {
                    len = (uint64_t)bps_.load() > 0 ? (uint64_t)(bps_.load() * 3.0) : cfg_.firstChunk;
                    if (len < cfg_.firstChunk) len = cfg_.firstChunk;
                    if (len > cfg_.maxChunk) len = cfg_.maxChunk;
                    if (next + len > size_) len = size_ - next;
                    gen = seekGen_;
                }
            }
            if (len == 0) { sleepMs(10); continue; }
            wcancel_ = false;
            std::string body; bool ok;
            const auto t0 = std::chrono::steady_clock::now();
            { std::lock_guard<std::mutex> fl(fetchMx_); ok = stop_.load() ? false : fetch_(next, len, body, wcancel_); }
            const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            bool back = false;
            {
            std::lock_guard<std::mutex> l(m_);
            if (gen != seekGen_) continue;                        // houve salto: descarta
            if (!ok) {
                if (stop_.load()) break;
                if (++fails_ >= cfg_.maxFails) failed_ = true;
                back = true;
            } else {
                fails_ = 0;
                if (body.empty()) eof_ = true;
                else {
                    if (dt > 0.05 && body.size() >= 64 * 1024) { const double v = (double)body.size() / dt; const double o = bps_.load(); bps_ = o > 0 ? o * 0.5 + v * 0.5 : v; }
                    win_.append(body);
                    if (readPos_ > winOff_ + cfg_.behind + (2u << 20)) {   // solta o que ficou bem atras
                        const uint64_t cut = readPos_ - cfg_.behind - winOff_;
                        if (cut <= win_.size()) { win_.erase(0, (size_t)cut); winOff_ += cut; }
                    }
                }
            }
            }
            if (back) for (int i = 0; i < 40 && !stop_.load(); i++) sleepMs(10);   // espera curta antes de tentar de novo
        }
        done_ = true;
    }
    Fetch fetch_;
    const uint64_t size_;
    const std::string head_;
    Config cfg_;
    std::mutex m_, fetchMx_;
    std::string win_, tail_;
    uint64_t winOff_ = 0, readPos_ = 0, tailOff_ = 0, seekGen_ = 0;
    int fails_ = 0;
    bool eof_ = false, failed_ = false;
    std::atomic<bool> stop_{false}, abort_{false}, wcancel_{false}, done_{false};
    std::atomic<double> bps_{0};
    std::thread th_;
};

} // namespace vod
