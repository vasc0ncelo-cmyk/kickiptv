#pragma once
// Emenda de canal ao vivo (MPEG-TS cru) entre RECONEXOES.
//
// Problema real (logs do PS4): o painel IPTV fecha a conexao do .ts de tempos em tempos. O app reconecta e a conexao nova
//   1) pode comecar no meio de um pacote de 188 bytes (emenda corrompida -> "Packet corrupt", macroblocos quebrados);
//   2) REPETE alguns segundos/dezenas de segundos que ja tinham sido entregues (o painel manda o "backlog" de entrada rapida):
//      o mpv via o DTS voltar ~30 s ("DTS ... out of order") e o canal ficava tocando o mesmo trecho em loop;
//   3) as vezes reinicia a base de tempo (PTS/PCR saltam horas: "Invalid audio PTS 51 -> 31960"), o mpv zera a reproducao e trava.
//
// Este emendador fica entre a rede e o buffer do mpv:
//   - alinha em pacotes de 188 bytes (resincroniza por 3 sincronismos 0x47 seguidos; o pedaco parcial do fim da conexao e descartado);
//   - no inicio de cada conexao nova compara o 1o PCR com o ultimo entregue: continuacao -> entrega; repeticao -> DESCARTA ate o
//     ponto exato onde a transmissao ja tinha chegado (casando a "cauda" dos pacotes entregues por hash de carga util);
//     salto de relogio -> reescreve PCR/PTS/DTS para o tempo seguir continuo e procura a repeticao pela carga util;
//   - salto de PCR no meio da mesma conexao tambem e reescrito.
// Se o fluxo nao for TS (nao acha sincronismo), repassa os bytes como vieram. Independente de plataforma (testes no PC).
#include <stdint.h>
#include <string.h>
#include <chrono>
#include <deque>
#include <functional>
#include <vector>

struct TsSplicer {
    std::function<void(const uint8_t *, size_t)> out;     // recebe pacotes alinhados (multiplo de 188)

    struct Stats {
        uint64_t bytesIn = 0, bytesOut = 0;
        uint64_t dupPkts = 0;        // pacotes repetidos descartados
        uint64_t resyncBytes = 0;    // bytes jogados fora para reencontrar o sincronismo
        uint64_t replays = 0;        // conexoes novas que repetiam o que ja tinhamos (mesmo relogio)
        uint64_t rebases = 0;        // saltos de relogio corrigidos
        uint64_t gaps = 0;           // conexoes novas que comecaram DEPOIS do fim (buraco no ao vivo)
        uint64_t fallbacks = 0;      // repeticao cortada pelo PCR (sem casar a cauda)
        uint64_t giveUps = 0;        // desistiu de procurar (entregou o que veio)
        uint64_t conns = 0;
    } st;

    bool passthrough() const { return pass_; }

    // Chamar no INICIO de cada conexao (a 1a tambem).
    void beginConnection() {
        st.conns++;
        carry_.clear(); locked_ = false;
        hold_.clear(); win_.clear(); dropCount_ = 0; skipped_ = 0;
        if (pass_) return;
        if (have_ && pcrPid_ >= 0 && lastPcrValid_) {
            mode_ = Decide;
            sig_.assign(tail_.begin(), tail_.end());
            sigValid_ = (sig_.size() == (size_t)K);
            sigTrail_ = trailing_;
        } else {
            mode_ = Normal;
        }
    }

    // Bytes crus da conexao, em qualquer tamanho.
    void feed(const uint8_t *d, size_t n) {
        st.bytesIn += n;
        if (pass_) { if (out && n) { out(d, n); st.bytesOut += n; } return; }
        size_t i = 0;
        if (carry_.empty() && locked_) {                       // caminho rapido: ja sincronizado e sem resto
            while (i + 188 <= n) { if (d[i] != 0x47) { locked_ = false; break; } packet(d + i); i += 188; }
        }
        if (i < n) carry_.insert(carry_.end(), d + i, d + n);
        drainCarry();
        flushOut();
    }

    // Chamar quando a conexao acabar (cair, o servidor fechar...). O pacote parcial do fim e descartado.
    void endConnection() {
        carry_.clear(); locked_ = false;
        if (mode_ == Decide || mode_ == Search || mode_ == Resync) {      // nao deixa dados presos se a conexao acabou no meio da decisao
            if (mode_ == Search) computeOffFromHold();
            mode_ = Normal; flushHold();
        } else if (mode_ == Skip) {
            mode_ = Normal;
        }
        flushOut();
    }

private:
    enum Mode { Normal, Decide, Skip, Search, Resync };
    static const int K = 24;                                   // pacotes de carga util que formam a "assinatura" da cauda
    static constexpr uint64_t M33 = (1ULL << 33) - 1;
    static constexpr int64_t kGapMax = 90000LL * 30;           // ate 30 s depois do fim = continuacao (com buraco)
    static constexpr int64_t kReplayMax = 90000LL * 180;       // ate 3 min para tras = repeticao
    static constexpr int64_t kJumpMid = 90000LL * 10;          // salto de PCR dentro da mesma conexao
    static constexpr int64_t kRebaseGap = 3600;                // 40 ms entre o ultimo PCR e o 1o da conexao nova
    static constexpr size_t kDecideCap = 3000;                 // pacotes guardados esperando o 1o PCR (~560 KB)
    static constexpr size_t kSearchCap = 24000;                // ~4.5 MB procurando repeticao quando o relogio saltou
    static constexpr double kSearchSec = 2.5;
    static constexpr uint64_t kSkipCap = 700000;               // ~130 MB de repeticao descartada, depois desiste

    Mode mode_ = Normal;
    bool pass_ = false, have_ = false, locked_ = false, everLocked_ = false;
    std::vector<uint8_t> carry_, hold_, obuf_;
    int pcrPid_ = -1;
    uint64_t lastPcr_ = 0; bool lastPcrValid_ = false;
    uint64_t off_ = 0;                                         // subtraido de PCR/PTS/DTS (tempo da conexao -> tempo continuo)
    std::deque<uint64_t> tail_, win_;
    uint32_t trailing_ = 0;
    std::vector<uint64_t> sig_; bool sigValid_ = false; uint32_t sigTrail_ = 0;
    uint32_t dropCount_ = 0; uint64_t skipped_ = 0;
    std::chrono::steady_clock::time_point searchT0_;

    static int64_t sdiff(uint64_t a, uint64_t b) {
        uint64_t d = (a - b) & M33;
        return d >= (1ULL << 32) ? (int64_t)d - (int64_t)(1ULL << 33) : (int64_t)d;
    }
    static int pidOf(const uint8_t *p) { return ((p[1] & 0x1F) << 8) | p[2]; }
    static bool pcrOf(const uint8_t *p, uint64_t &base) {
        const int afc = (p[3] >> 4) & 3;
        if (!(afc & 2) || p[4] < 7 || !(p[5] & 0x10)) return false;
        base = ((uint64_t)p[6] << 25) | ((uint64_t)p[7] << 17) | ((uint64_t)p[8] << 9) | ((uint64_t)p[9] << 1) | (p[10] >> 7);
        return true;
    }
    static void writePcr(uint8_t *p, uint64_t b) {
        p[6] = (uint8_t)(b >> 25); p[7] = (uint8_t)(b >> 17); p[8] = (uint8_t)(b >> 9); p[9] = (uint8_t)(b >> 1);
        p[10] = (uint8_t)(((b & 1) << 7) | (p[10] & 0x7F));    // preserva os bits reservados e o bit alto da extensao
    }
    static uint64_t readTs(const uint8_t *p) {
        return ((uint64_t)((p[0] >> 1) & 7) << 30) | ((uint64_t)p[1] << 22) | ((uint64_t)(p[2] >> 1) << 15) | ((uint64_t)p[3] << 7) | (p[4] >> 1);
    }
    static void writeTs(uint8_t *p, uint64_t v) {
        p[0] = (uint8_t)((p[0] & 0xF0) | (((v >> 30) & 7) << 1) | 1);
        p[1] = (uint8_t)(v >> 22);
        p[2] = (uint8_t)((((v >> 15) & 0x7F) << 1) | 1);
        p[3] = (uint8_t)(v >> 7);
        p[4] = (uint8_t)(((v & 0x7F) << 1) | 1);
    }
    // Pacote "puro": so carga util de PES (sem adaptacao, sem inicio de unidade), com conteudo variado. E o que a repeticao preserva
    // byte a byte mesmo que o relogio tenha sido reiniciado (PCR/PTS/CC ficam fora do hash).
    static bool pureHash(const uint8_t *p, uint64_t &h) {
        if (((p[3] >> 4) & 3) != 1 || (p[1] & 0x40)) return false;
        const int pid = pidOf(p);
        if (pid < 0x20 || pid == 0x1FFF) return false;
        bool uniform = true; const uint8_t f = p[4];
        uint64_t x = 1469598103934665603ULL;
        for (int i = 4; i < 188; i++) { if (p[i] != f) uniform = false; x = (x ^ p[i]) * 1099511628211ULL; }
        if (uniform) return false;
        h = x; return true;
    }
    void rewrite(uint8_t *p) const {
        if (!off_) return;
        const int afc = (p[3] >> 4) & 3;
        uint64_t b;
        if (pcrOf(p, b)) writePcr(p, (b - off_) & M33);
        if ((p[1] & 0x40) && (afc & 1)) {
            const size_t o = 4 + ((afc & 2) ? 1 + (size_t)p[4] : 0);
            if (o + 14 <= 188 && p[o] == 0 && p[o + 1] == 0 && p[o + 2] == 1) {
                const uint8_t sid = p[o + 3];
                if ((sid >= 0xC0 && sid <= 0xEF) || sid == 0xBD) {
                    const int fl = (p[o + 7] >> 6) & 3;
                    if (fl >= 2) writeTs(p + o + 9, (readTs(p + o + 9) - off_) & M33);
                    if (fl == 3 && o + 19 <= 188) writeTs(p + o + 14, (readTs(p + o + 14) - off_) & M33);
                }
            }
        }
    }

    void flushOut() { if (!obuf_.empty()) { if (out) out(obuf_.data(), obuf_.size()); obuf_.clear(); } }

    // Entrega um pacote ao buffer do mpv (reescrevendo o relogio se preciso) e atualiza a "cauda" usada para casar repeticoes.
    void emit(uint8_t *p) {
        uint64_t raw = 0;
        const int pid = pidOf(p);
        bool hasPcr = pcrOf(p, raw);
        if (hasPcr && pcrPid_ < 0) pcrPid_ = pid;
        if (hasPcr && pid != pcrPid_) hasPcr = false;
        if (hasPcr && lastPcrValid_) {                          // salto de relogio no MEIO da conexao
            const int64_t d = sdiff((raw - off_) & M33, lastPcr_);
            if (d > kJumpMid || d < -kJumpMid) { st.rebases++; off_ = (raw - ((lastPcr_ + kRebaseGap) & M33)) & M33; }
        }
        if (off_) rewrite(p);
        if (hasPcr) { lastPcr_ = (raw - off_) & M33; lastPcrValid_ = true; }
        uint64_t h;
        if (pureHash(p, h)) { tail_.push_back(h); if (tail_.size() > (size_t)K) tail_.pop_front(); trailing_ = 0; }
        else if (trailing_ < 0xFFFFFF) trailing_++;
        obuf_.insert(obuf_.end(), p, p + 188);
        st.bytesOut += 188; have_ = true;
    }

    void flushHold() {
        std::vector<uint8_t> h; h.swap(hold_);
        for (size_t i = 0; i + 188 <= h.size(); i += 188) emit(&h[i]);
    }

    bool scanMatch(const uint8_t *p) {
        uint64_t h;
        if (!sigValid_ || !pureHash(p, h)) return false;
        win_.push_back(h); if (win_.size() > (size_t)K) win_.pop_front();
        if (win_.size() < (size_t)K) return false;
        for (int i = 0; i < K; i++) if (win_[i] != sig_[i]) return false;
        return true;
    }

    void computeOffFromHold() {                                // relogio da conexao nova -> continua logo apos o ultimo PCR entregue
        for (size_t i = 0; i + 188 <= hold_.size(); i += 188) {
            uint64_t raw;
            if (pidOf(&hold_[i]) == pcrPid_ && pcrOf(&hold_[i], raw)) { off_ = (raw - ((lastPcr_ + kRebaseGap) & M33)) & M33; return; }
        }
    }

    void packet(const uint8_t *src) {
        uint8_t p[188]; memcpy(p, src, 188);
        switch (mode_) {
        case Normal: emit(p); break;
        case Decide: onDecide(p); break;
        case Skip: onSkip(p); break;
        case Search: onSearch(p); break;
        case Resync: onResync(p); break;
        }
    }

    void onDecide(uint8_t *p) {
        hold_.insert(hold_.end(), p, p + 188);
        uint64_t raw;
        if (pidOf(p) == pcrPid_ && pcrOf(p, raw)) { resolve(raw); return; }
        if (hold_.size() / 188 >= kDecideCap) { mode_ = Normal; flushHold(); }      // sem PCR: nao da para decidir, entrega
    }

    void resolve(uint64_t raw) {
        const int64_t d = sdiff((raw - off_) & M33, lastPcr_);
        if (d > 0 && d <= kGapMax) {                           // continuacao
            if (d > 90000 * 2) st.gaps++;
            mode_ = Normal; flushHold();
        } else if (d <= 0 && d >= -kReplayMax) {               // repeticao com o MESMO relogio: descarta ate o ponto onde ja estavamos
            st.replays++; mode_ = Skip; skipped_ = 0; win_.clear();
            std::vector<uint8_t> h; h.swap(hold_);
            for (size_t i = 0; i + 188 <= h.size(); i += 188) packet(&h[i]);       // cada pacote guardado segue o modo atual (Skip ou, se a decisao sair, Normal)
        } else {                                               // relogio reiniciado: procura a repeticao pela carga util
            st.rebases++; mode_ = Search; searchT0_ = std::chrono::steady_clock::now(); win_.clear();
            for (size_t i = 0; i + 188 <= hold_.size(); i += 188) if (scanMatch(&hold_[i])) { handleMatch(i / 188); break; }
        }
    }

    void onSkip(uint8_t *p) {
        if (dropCount_ > 0) { dropCount_--; st.dupPkts++; if (!dropCount_) mode_ = Normal; return; }
        if (++skipped_ > kSkipCap) { st.giveUps++; mode_ = Normal; emit(p); return; }
        uint64_t raw;
        if (pidOf(p) == pcrPid_ && pcrOf(p, raw) && sdiff((raw - off_) & M33, lastPcr_) > 0) {     // passou do fim sem casar a cauda
            st.fallbacks++; mode_ = Normal; emit(p); return;
        }
        st.dupPkts++;
        if (scanMatch(p)) { dropCount_ = sigTrail_; if (!dropCount_) mode_ = Normal; }
    }

    void onSearch(uint8_t *p) {
        hold_.insert(hold_.end(), p, p + 188);
        if (scanMatch(p)) { handleMatch(hold_.size() / 188 - 1); return; }
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - searchT0_).count();
        if (hold_.size() / 188 >= kSearchCap || el > kSearchSec) {        // nao ha repeticao: entrega tudo com o relogio corrigido
            computeOffFromHold(); mode_ = Normal; flushHold();
        }
    }

    // Achou o fim do que ja tinhamos no pacote de indice idx de hold_: joga fora ate la (+ os pacotes finais da cauda).
    void handleMatch(size_t idx) {
        const size_t total = hold_.size() / 188;
        size_t cut = idx + 1;
        st.dupPkts += cut;
        uint32_t trail = sigTrail_;
        size_t more = total - cut < trail ? total - cut : trail;
        cut += more; trail -= (uint32_t)more; st.dupPkts += more;
        hold_.erase(hold_.begin(), hold_.begin() + cut * 188);
        dropCount_ = trail;
        mode_ = Resync;
        resyncCheck();
    }

    void resyncCheck() {                                       // espera o 1o PCR da parte nova para fixar o relogio continuo
        if (dropCount_ > 0) return;
        for (size_t i = 0; i + 188 <= hold_.size(); i += 188) {
            uint64_t raw;
            if (pidOf(&hold_[i]) == pcrPid_ && pcrOf(&hold_[i], raw)) {
                off_ = (raw - ((lastPcr_ + kRebaseGap) & M33)) & M33;
                mode_ = Normal; flushHold(); return;
            }
        }
        if (hold_.size() / 188 >= kDecideCap) { mode_ = Normal; flushHold(); }
    }

    void onResync(uint8_t *p) {
        if (dropCount_ > 0) { dropCount_--; st.dupPkts++; return; }
        hold_.insert(hold_.end(), p, p + 188);
        resyncCheck();
    }

    void drainCarry() {
        size_t pos = 0;
        for (;;) {
            if (!locked_) {
                size_t k = pos; bool found = false;
                for (; k + 376 < carry_.size(); k++)
                    if (carry_[k] == 0x47 && carry_[k + 188] == 0x47 && carry_[k + 376] == 0x47) { found = true; break; }
                if (!found) {
                    if (!everLocked_ && !have_) {                       // ainda nao ha prova de que e TS: NAO descarta nada
                        if (carry_.size() - pos >= 8192) {              // 8 KB sem 3 sincronismos seguidos: nao e MPEG-TS, repassa cru (inclusive o comeco)
                            pass_ = true;
                            if (out) { out(carry_.data() + pos, carry_.size() - pos); st.bytesOut += carry_.size() - pos; }
                            carry_.clear(); return;
                        }
                        break;
                    }
                    size_t keepFrom = carry_.size() > 376 ? carry_.size() - 376 : pos;
                    if (keepFrom < pos) keepFrom = pos;
                    st.resyncBytes += keepFrom - pos;
                    pos = keepFrom; break;
                }
                st.resyncBytes += k - pos; pos = k; locked_ = true; everLocked_ = true;
            }
            while (locked_ && pos + 188 <= carry_.size()) {
                if (carry_[pos] != 0x47) { locked_ = false; break; }
                packet(&carry_[pos]); pos += 188;
            }
            if (locked_) break;                                 // sobrou so um pacote parcial
        }
        if (pos) carry_.erase(carry_.begin(), carry_.begin() + pos);
    }
};
