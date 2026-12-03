// Emendador de MPEG-TS entre reconexoes: sem repeticao, sem buraco, relogio continuo.
#include "../src/tslive.hpp"
#include <cassert>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

static const int VPID = 0x101, APID = 0x102;
static const int PKTS_PER_FRAME = 7;                       // 1 PES+PCR + 6 de carga util pura (por quadro)

struct Src {                                               // fonte ao vivo: o quadro n tem sempre os mesmos bytes
    std::vector<std::string> frame;                        // pacotes de cada quadro (sem relogio: gravado por make)
};

static void putPts(uint8_t *p, uint64_t v, int nib) {
    p[0] = (uint8_t)((nib << 4) | (((v >> 30) & 7) << 1) | 1); p[1] = (uint8_t)(v >> 22);
    p[2] = (uint8_t)((((v >> 15) & 0x7F) << 1) | 1); p[3] = (uint8_t)(v >> 7); p[4] = (uint8_t)(((v & 0x7F) << 1) | 1);
}
static uint64_t getPts(const uint8_t *p) {
    return ((uint64_t)((p[0] >> 1) & 7) << 30) | ((uint64_t)p[1] << 22) | ((uint64_t)(p[2] >> 1) << 15) | ((uint64_t)p[3] << 7) | (p[4] >> 1);
}
// Quadro n com relogio base (90 kHz): pacote 0 = PUSI de video com PCR + PES(PTS/DTS) + indice do quadro; 1..5 = carga pura; 6 = audio
static std::string makeFrame(uint32_t n, uint64_t base, int &ccV, int &ccA) {
    std::string out;
    std::mt19937_64 rng(0xC0FFEEULL + n);
    const uint64_t t = (base + (uint64_t)n * 3600) & ((1ULL << 33) - 1);
    {   // video PUSI com adaptacao (PCR) + PES
        uint8_t p[188]; memset(p, 0xFF, 188);
        p[0] = 0x47; p[1] = 0x40 | (VPID >> 8); p[2] = VPID & 255; p[3] = 0x30 | (ccV++ & 15);
        p[4] = 7; p[5] = 0x10;                                      // adaptacao com PCR
        p[6] = (uint8_t)(t >> 25); p[7] = (uint8_t)(t >> 17); p[8] = (uint8_t)(t >> 9); p[9] = (uint8_t)(t >> 1); p[10] = (uint8_t)(((t & 1) << 7) | 0x7E); p[11] = 0;
        int o = 12;
        p[o] = 0; p[o + 1] = 0; p[o + 2] = 1; p[o + 3] = 0xE0; p[o + 4] = 0; p[o + 5] = 0; p[o + 6] = 0x80; p[o + 7] = 0xC0; p[o + 8] = 10;
        putPts(p + o + 9, (t + 7200) & ((1ULL << 33) - 1), 3); putPts(p + o + 14, t, 1);
        p[o + 19] = (uint8_t)(n >> 24); p[o + 20] = (uint8_t)(n >> 16); p[o + 21] = (uint8_t)(n >> 8); p[o + 22] = (uint8_t)n;
        for (int i = o + 23; i < 188; i++) p[i] = (uint8_t)rng();
        out.append((char *)p, 188);
    }
    for (int k = 0; k < 5; k++) {                                   // carga pura de video
        uint8_t p[188]; p[0] = 0x47; p[1] = VPID >> 8; p[2] = VPID & 255; p[3] = 0x10 | (ccV++ & 15);
        for (int i = 4; i < 188; i++) p[i] = (uint8_t)rng();
        out.append((char *)p, 188);
    }
    {   // audio PUSI com PTS (sem adaptacao)
        uint8_t p[188]; memset(p, 0, 188); p[0] = 0x47; p[1] = 0x40 | (APID >> 8); p[2] = APID & 255; p[3] = 0x10 | (ccA++ & 15);
        p[4] = 0; p[5] = 0; p[6] = 1; p[7] = 0xC0; p[8] = 0; p[9] = 0; p[10] = 0x80; p[11] = 0x80; p[12] = 5;
        putPts(p + 13, t, 2);
        for (int i = 18; i < 188; i++) p[i] = (uint8_t)rng();
        out.append((char *)p, 188);
    }
    return out;
}

struct Source {
    std::vector<std::string> frames; uint32_t n;
    Source(uint32_t count) : n(count) { int cv = 0, ca = 0; for (uint32_t i = 0; i < count; i++) frames.push_back(makeFrame(i, 0, cv, ca)); }
};

// Reescreve o relogio de uma fatia da fonte (simula o servidor com outra base) -- so PCR/PTS/DTS mudam
static std::string shiftClock(std::string s, uint64_t shift) {
    const uint64_t M = (1ULL << 33) - 1;
    for (size_t i = 0; i + 188 <= s.size(); i += 188) {
        uint8_t *p = (uint8_t *)&s[i];
        if (p[3] & 0x20 && p[4] >= 7 && (p[5] & 0x10)) {
            uint64_t b = ((uint64_t)p[6] << 25) | ((uint64_t)p[7] << 17) | ((uint64_t)p[8] << 9) | ((uint64_t)p[9] << 1) | (p[10] >> 7);
            b = (b + shift) & M; p[6] = (uint8_t)(b >> 25); p[7] = (uint8_t)(b >> 17); p[8] = (uint8_t)(b >> 9); p[9] = (uint8_t)(b >> 1); p[10] = (uint8_t)(((b & 1) << 7) | (p[10] & 0x7F));
        }
        if ((p[1] & 0x40)) {
            int o = (p[3] & 0x20) ? 5 + p[4] : 4;
            if (o + 14 <= 188 && p[o] == 0 && p[o + 1] == 0 && p[o + 2] == 1) {
                int fl = (p[o + 7] >> 6) & 3;
                if (fl >= 2) putPts(p + o + 9, (getPts(p + o + 9) + shift) & M, p[o + 9] >> 4);
                if (fl == 3) putPts(p + o + 14, (getPts(p + o + 14) + shift) & M, p[o + 14] >> 4);
            }
        }
    }
    return s;
}

static std::string slice(const Source &src, uint32_t a, uint32_t b) { std::string s; for (uint32_t i = a; i < b; i++) s += src.frames[i]; return s; }

// Alimenta o emendador com fatias de tamanho aleatorio, como a rede faz
static void feedConn(TsSplicer &sp, const std::string &data, std::mt19937 &rng, bool cutMid) {
    sp.beginConnection();
    std::string d = data;
    if (cutMid) d.resize(d.size() - 188 + 61);                       // a conexao morre no meio de um pacote
    size_t i = 0;
    while (i < d.size()) { size_t n = 1 + rng() % 9000; if (n > d.size() - i) n = d.size() - i; sp.feed((const uint8_t *)d.data() + i, n); i += n; }
    sp.endConnection();
}

struct Check { std::string got; };
static void verify(const std::string &got, uint32_t expectFrames, bool expectContinuousClock, const char *name) {
    assert(got.size() % 188 == 0);
    uint32_t next = 0; uint64_t lastPts = 0; bool first = true; int bad = 0;
    for (size_t i = 0; i < got.size(); i += 188) {
        const uint8_t *p = (const uint8_t *)&got[i];
        assert(p[0] == 0x47);
        if (((p[1] & 0x1F) << 8 | p[2]) == VPID && (p[1] & 0x40)) {
            const int o = 12;
            uint32_t n = ((uint32_t)p[o + 19] << 24) | ((uint32_t)p[o + 20] << 16) | ((uint32_t)p[o + 21] << 8) | p[o + 22];
            if (n != next) { bad++; if (bad < 4) printf("  [%s] quadro esperado %u veio %u (pos %zu)\n", name, next, n, i / 188); }
            next = n + 1;
            uint64_t dts = getPts(p + o + 14);
            if (!first && expectContinuousClock) { int64_t d = (int64_t)((dts - lastPts) & ((1ULL << 33) - 1)); if (d != 3600) { bad++; if (bad < 4) printf("  [%s] DTS saltou %lld no quadro %u\n", name, (long long)d, n); } }
            lastPts = dts; first = false;
        }
    }
    printf("%-34s quadros=%u esperado=%u erros=%d\n", name, next, expectFrames, bad);
    assert(bad == 0 && next == expectFrames);
}

int main() {
    std::mt19937 rng(7);
    Source src(3000);                                                // 2 min a 25 fps

    // 1) continuacao simples com corte no meio do pacote (so alinhamento)
    {
        TsSplicer sp; std::string got; sp.out = [&](const uint8_t *p, size_t n) { got.append((const char *)p, n); };
        feedConn(sp, slice(src, 0, 600), rng, true);
        feedConn(sp, slice(src, 599, 1200), rng, true);              // recomeca no quadro 599: o pacote cortado e entregue de novo pela conexao nova
        feedConn(sp, slice(src, 1199, 1800), rng, false);
        // a repeticao e minima (1 quadro): o emendador tem que cortar no ponto exato
        verify(got, 1800, true, "corte no meio do pacote");
    }
    // 2) repeticao de 30 s com o MESMO relogio, varias vezes (o loop do usuario)
    {
        TsSplicer sp; std::string got; sp.out = [&](const uint8_t *p, size_t n) { got.append((const char *)p, n); };
        feedConn(sp, slice(src, 0, 800), rng, true);
        feedConn(sp, slice(src, 800 - 750, 1500), rng, true);        // repete 30 s
        feedConn(sp, slice(src, 1500 - 375, 2100), rng, true);       // repete 15 s
        feedConn(sp, slice(src, 2100 - 750, 3000), rng, false);
        verify(got, 3000, true, "repeticao 30 s / 15 s");
        assert(sp.st.replays >= 3 && sp.st.dupPkts > 0);
    }
    // 3) relogio reiniciado (+8,9 h) COM repeticao: PTS/PCR reescritos continuos e sem quadros repetidos
    {
        TsSplicer sp; std::string got; sp.out = [&](const uint8_t *p, size_t n) { got.append((const char *)p, n); };
        const uint64_t SH = 90000ULL * 31960;
        feedConn(sp, slice(src, 0, 700), rng, true);
        feedConn(sp, shiftClock(slice(src, 700 - 600, 1500), SH), rng, true);
        feedConn(sp, shiftClock(slice(src, 1500 - 500, 2300), SH * 2 + 12345), rng, true);
        feedConn(sp, slice(src, 2300 - 400, 3000), rng, false);       // volta a base original
        verify(got, 3000, true, "relogio reiniciado + repeticao");
        assert(sp.st.rebases >= 3);
    }
    // 4) relogio reiniciado SEM repeticao: so mantem o tempo continuo
    {
        TsSplicer sp; std::string got; sp.out = [&](const uint8_t *p, size_t n) { got.append((const char *)p, n); };
        const uint64_t SH = 90000ULL * 5000;
        feedConn(sp, slice(src, 0, 500), rng, false);
        feedConn(sp, shiftClock(slice(src, 500, 1500), SH), rng, false);
        verify(got, 1500, true, "relogio reiniciado sem repeticao");
    }
    // 5) buraco de alguns segundos (continuacao depois do fim): entrega tudo, sem descartar
    {
        TsSplicer sp; std::string got; sp.out = [&](const uint8_t *p, size_t n) { got.append((const char *)p, n); };
        feedConn(sp, slice(src, 0, 500), rng, false);
        feedConn(sp, slice(src, 625, 1000), rng, false);              // 5 s de buraco
        uint32_t frames = 0; for (size_t i = 0; i < got.size(); i += 188) if (((((uint8_t)got[i + 1]) & 0x1F) << 8 | (uint8_t)got[i + 2]) == VPID && (got[i + 1] & 0x40)) frames++;
        printf("%-34s quadros=%u (esperado 875) gaps=%llu\n", "buraco de 5 s", frames, (unsigned long long)sp.st.gaps);
        assert(frames == 875 && sp.st.gaps == 1);
    }
    // 6) lixo antes do sincronismo e fluxo que nao e TS
    {
        TsSplicer sp; std::string got; sp.out = [&](const uint8_t *p, size_t n) { got.append((const char *)p, n); };
        std::string junk = "lixo qualquer antes";
        std::string d = junk + slice(src, 0, 100);
        sp.beginConnection(); sp.feed((const uint8_t *)d.data(), d.size()); sp.endConnection();
        verify(got, 100, true, "lixo antes do TS");
        TsSplicer sp2; std::string raw; sp2.out = [&](const uint8_t *p, size_t n) { raw.append((const char *)p, n); };
        std::string mkv(3u << 20, 'x'); mkv[0] = 0x1A;
        sp2.beginConnection(); for (size_t i = 0; i < mkv.size(); i += 65536) sp2.feed((const uint8_t *)mkv.data() + i, 65536); sp2.endConnection();
        assert(sp2.passthrough() && raw.size() == mkv.size() && raw[0] == 0x1A);
        printf("%-34s passthrough=%d bytes=%zu\n", "fluxo que nao e TS", (int)sp2.passthrough(), raw.size());
    }
    // 7) salto de relogio no MEIO da mesma conexao
    {
        TsSplicer sp; std::string got; sp.out = [&](const uint8_t *p, size_t n) { got.append((const char *)p, n); };
        std::string d = slice(src, 0, 400) + shiftClock(slice(src, 400, 900), 90000ULL * 7777);
        feedConn(sp, d, rng, false);
        verify(got, 900, true, "salto de relogio na conexao");
    }
    puts("test_tslive OK");
    return 0;
}
