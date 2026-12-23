#pragma once
#include <memory>
#include <atomic>
#include <mutex>
#include <thread>
// Navegacao e desenho das telas. Independente de plataforma: o PS4 so implementa Renderer + leitura do pad.
// Telas: Home (banner + 4 atalhos + lista M3U), Kick TV (digitar @streamer) e listas (Filmes / Series / Canais).
#include "app.hpp"
#include "defaultlist.hpp"
#include "coverurl.hpp"
#include "detailmeta.hpp"
#include "donate.hpp"
#include "qrcode.hpp"
#include "sans.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>
#include <chrono>
#include <functional>
#include <cctype>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#if defined(__SSE__) || defined(__x86_64__)
#include <xmmintrin.h>
#endif

enum class Input { Up, Down, Left, Right, PrevTab, NextTab, Confirm, Back, PageUp, PageDown, Extra, Fav };   // Fav = quadrado: favoritar (tela Kick)   // Extra = triangulo: buscar (lupa)
enum class Screen { Home, Kick, List, Help, Detail, Donate, Source, Login };

struct Renderer {
    virtual ~Renderer() {}
    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual void fillRect(int x, int y, int w, int h, unsigned argb) = 0;
    virtual void drawText(int x, int y, const std::string &text, unsigned argb, int size) = 0;
    // extras visuais (o PS4 implementa de verdade; nos testes caem no retangulo simples)
    virtual void roundRect(int x, int y, int w, int h, int /*raio*/, unsigned argb) { fillRect(x, y, w, h, argb); }
    virtual void gradient(int x, int y, int w, int h, unsigned top, unsigned /*bottom*/) { fillRect(x, y, w, h, top); }
    virtual void pixel(int x, int y, unsigned argb) { fillRect(x, y, 1, 1, argb); }   // com transparencia
    virtual int textWidth(const std::string &t, int size) const {
        int n = 0; for (unsigned char c : t) if ((c & 0xC0) != 0x80) n++;
        return (int)(n * (int)(8 * size / 16.0f + 0.5f));
    }
    // Ganchos de desempenho (o PS4 implementa; quem nao implementar cai no desenho normal):
    virtual bool blitBackground() { return false; }        // true = o fundo ja foi copiado pronto
    virtual bool glow(int, int, int, int, int, unsigned, int, int, bool) { return false; }   // true = brilho desenhado
    virtual void blitImage(int /*x*/, int /*y*/, int /*dw*/, int /*dh*/,
                           const uint32_t * /*px*/, int /*sw*/, int /*sh*/) {}
    // Imagem com cantos de cima (rTop) e de baixo (rBot) arredondados. Padrao: sem arredondar.
    virtual void blitImageRound(int x, int y, int dw, int dh, const uint32_t *px, int sw, int sh, int /*rTop*/, int /*rBot*/) {
        blitImage(x, y, dw, dh, px, sw, sh);
    }
    // Formas desenhadas pixel a pixel (poligonos, icones, brilhos procedurais): antes de gastar CPU, o chamador pergunta.
    //  - FbRenderer: restringe a caixa (x0,y0,x1,y1) ao recorte atual; true = nada a desenhar ali (pule o laco).
    //  - DamageRecorder: so anota (tag, caixa, key) para saber o que mudou na tela e devolve true (nao desenha nada).
    //  'key' resume tudo que muda o desenho e nao esta na caixa nem na cor (geometria, opacidade...).
    virtual bool paintBox(int /*tag*/, int & /*x0*/, int & /*y0*/, int & /*x1*/, int & /*y1*/, unsigned /*key*/) { return false; }
    // Mascara de cobertura 0..255 (w x h) pintada com argb: usada pelo texto proporcional (sans.hpp). Padrao: pixel a pixel.
    virtual void drawMask(int x, int y, int w, int h, const uint8_t *a, unsigned argb) {
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++) {
                unsigned v = a[(size_t)j * w + i];
                if (!v) continue;
                pixel(x + i, y + j, (((argb >> 24) * v / 255) << 24) | (argb & 0xFFFFFF));
            }
    }
};

// ---------- Tema (cores ARGB) ----------
namespace theme {
constexpr unsigned BG = 0xFF000000;
constexpr unsigned GREEN = 0xFF53FC18, GREEN_DK = 0xFF1F8A0C, GREEN_GLOW = 0x3353FC18, BLACK = 0xFF000000;
constexpr unsigned CARD = 0xFF121212, CARD2 = 0xFF1A1A1A, CARD_LINE = 0xFF2A2A2A, SEL = 0xFF0A1408, KEY = 0xFF2E2E2E, CHIP = 0xFF222222;
constexpr unsigned TEXT = 0xFFFFFFFF, SOFT = 0xFFD6D6D6, MUTED = 0xFF9A9A9A, DIM = 0xFF5E5E5E;
constexpr unsigned RED = 0xFFFF4D5A, AMBER = 0xFFFFB020;
}

// ---------- Matematica simples (sem libm) ----------
inline float uiSqrt(float v) {
    if (v <= 0.f) return 0.f;
#if defined(__SSE__) || defined(__x86_64__)
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(v)));
#else
    float g = v > 1.f ? v * 0.5f + 0.5f : 1.f;
    for (int i = 0; i < 8; i++) g = 0.5f * (g + v / g);
    return g;
#endif
}
inline float uiAbs(float v) { return v < 0 ? -v : v; }
inline unsigned uiAlpha(unsigned argb, int a) {                 // multiplica o alfa da cor por a/255
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    unsigned A = ((argb >> 24) * (unsigned)a) / 255;
    return (A << 24) | (argb & 0xFFFFFF);
}

// ---------- Helpers de texto ----------
inline void uiText(Renderer &r, int x, int y, const std::string &t, unsigned c, int size, bool bold = false) {
    r.drawText(x, y, t, c, size);
    if (bold) r.drawText(x + 1, y, t, c, size);
}
// texto "pesado" (titulos): varias passadas deslocadas
inline void uiHeavy(Renderer &r, int x, int y, const std::string &t, unsigned c, int size) {
    r.drawText(x, y, t, c, size);
    r.drawText(x + 1, y, t, c, size);
    if (size >= 30) { r.drawText(x + 2, y, t, c, size); r.drawText(x + 1, y + 1, t, c, size); }
}
// centraliza em (cx, cy)
inline void uiCenter(Renderer &r, int cx, int cy, const std::string &t, unsigned c, int size, bool bold = false) {
    uiText(r, cx - r.textWidth(t, size) / 2, cy - size / 2, t, c, size, bold);
}
inline void uiCenterHeavy(Renderer &r, int cx, int cy, const std::string &t, unsigned c, int size) {
    uiHeavy(r, cx - r.textWidth(t, size) / 2, cy - size / 2, t, c, size);
}
// corta o texto com "..." para caber em maxW
inline std::string uiFit(const Renderer &r, std::string s, int size, int maxW) {
    if (r.textWidth(s, size) <= maxW) return s;
    int adv = r.textWidth("M", size); if (adv < 1) adv = 1;          // fonte monoespacada
    int keep = maxW / adv - 3; if (keep < 0) keep = 0;
    size_t i = 0; int cnt = 0;                                        // corta em 'keep' letras (UTF-8 inteiro)
    while (i < s.size() && cnt < keep) { i++; while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) i++; cnt++; }
    s.resize(i);
    while (!s.empty() && r.textWidth(s + "...", size) > maxW) {
        s.pop_back();
        while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();
        if (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0xC0) s.pop_back();
    }
    return s + "...";
}
// Dicas de botoes (ex.: [X] Selecionar) alinhadas a direita em rightX. Retorna o x onde comecam.
inline void uiGlyphTriangle(Renderer &r, int cx, int cy, int s, unsigned c);      // botao triangulo (a fonte nao tem o caractere)
inline int uiHints(Renderer &r, int rightX, int cy, const std::vector<std::pair<std::string, std::string>> &h) {
    int x = rightX;
    for (int i = (int)h.size() - 1; i >= 0; i--) {
        int lw = r.textWidth(h[i].second, 20), kw = r.textWidth(h[i].first, 18) + 24;
        x -= lw; uiText(r, x, cy - 10, h[i].second, theme::MUTED, 20);
        x -= 10 + kw; r.roundRect(x, cy - 17, kw, 34, 11, theme::KEY);
        if (h[i].first == "△") uiGlyphTriangle(r, x + kw / 2, cy, 18, theme::TEXT);
        else uiCenter(r, x + kw / 2, cy, h[i].first, theme::TEXT, 18, true);
        x -= 30;
    }
    return x + 30;
}

// ---------- Formas ----------
// Retangulo arredondado como area de recorte
struct UiClip {
    int x, y, w, h, rad;
    bool span(int row, float &xl, float &xr) const {
        if (row < y || row >= y + h) return false;
        float cy = row + 0.5f, dy = 0.f;
        if (cy < y + rad) dy = (y + rad) - cy; else if (cy > y + h - rad) dy = cy - (y + h - rad);
        float inset = 0.f;
        if (dy > 0.f) { float t = (float)rad * rad - dy * dy; inset = rad - uiSqrt(t < 0 ? 0 : t); }
        xl = x + inset; xr = x + w - inset; return true;
    }
};
struct UiPt { float x, y; };

inline void uiSpan(Renderer &r, int row, float a, float b, unsigned c) {
    if (b <= a) return;
    if (a < 0) a = 0;
    if (b < 0) return;
    int xa = (int)a, xb = (int)b;
    float fa = a - xa, fb = b - xb;
    if (xa == xb) { r.pixel(xa, row, uiAlpha(c, (int)((b - a) * 255))); return; }
    if (fa > 0.01f) { r.pixel(xa, row, uiAlpha(c, (int)((1.f - fa) * 255))); xa++; }
    if (xb > xa) r.fillRect(xa, row, xb - xa, 1, c);
    if (fb > 0.01f) r.pixel(xb, row, uiAlpha(c, (int)(fb * 255)));
}
// hash simples (FNV-1a) para montar as 'key' dos formatos procedurais
inline unsigned uiHash(unsigned h, unsigned v) { return (h ^ v) * 16777619u; }
inline unsigned uiHashF(unsigned h, float f) { union { float f; unsigned u; } c; c.f = f; return uiHash(h, c.u); }

// poligono (convexo ou simples), com recorte opcional em retangulo arredondado
inline void uiPoly(Renderer &r, const UiPt *p, int n, unsigned c, const UiClip *clip = nullptr) {
    float miny = p[0].y, maxy = p[0].y, minx = p[0].x, maxx = p[0].x;
    for (int i = 1; i < n; i++) {
        if (p[i].y < miny) miny = p[i].y;
        if (p[i].y > maxy) maxy = p[i].y;
        if (p[i].x < minx) minx = p[i].x;
        if (p[i].x > maxx) maxx = p[i].x;
    }
    int y0 = (int)miny; if (y0 < 0) y0 = 0;
    int y1 = (int)maxy + 1; if (y1 > r.height()) y1 = r.height();
    {   // caixa do poligono (e do recorte, se houver): o renderizador pode pular tudo ou limitar as linhas
        int bx0 = (int)minx - 2, bx1 = (int)maxx + 3, by0 = y0, by1 = y1;
        unsigned key = uiHash(2166136261u, (unsigned)n);
        for (int i = 0; i < n; i++) { key = uiHashF(key, p[i].x); key = uiHashF(key, p[i].y); }
        if (clip) {
            if (clip->x > bx0) bx0 = clip->x;
            if (clip->x + clip->w < bx1) bx1 = clip->x + clip->w;
            if (clip->y > by0) by0 = clip->y;
            if (clip->y + clip->h < by1) by1 = clip->y + clip->h;
            key = uiHash(key, (unsigned)clip->x); key = uiHash(key, (unsigned)clip->y); key = uiHash(key, (unsigned)clip->w);
            key = uiHash(key, (unsigned)clip->h); key = uiHash(key, (unsigned)clip->rad);
        }
        if (bx1 <= bx0 || by1 <= by0) return;
        if (r.paintBox(1, bx0, by0, bx1, by1, uiHash(key, c))) return;
        if (by0 > y0) y0 = by0;
        if (by1 < y1) y1 = by1;
    }
    for (int row = y0; row < y1; row++) {
        float yc = row + 0.5f, xs[16]; int k = 0;
        for (int i = 0; i < n && k < 16; i++) {
            UiPt a = p[i], b = p[(i + 1) % n];
            if (a.y == b.y) continue;
            float lo = a.y < b.y ? a.y : b.y, hi = a.y < b.y ? b.y : a.y;
            if (yc < lo || yc >= hi) continue;
            xs[k++] = a.x + (yc - a.y) * (b.x - a.x) / (b.y - a.y);
        }
        for (int i = 1; i < k; i++) for (int j = i; j > 0 && xs[j] < xs[j - 1]; j--) std::swap(xs[j], xs[j - 1]);
        float cl = -1e9f, cr = 1e9f;
        if (clip && !clip->span(row, cl, cr)) continue;
        for (int i = 0; i + 1 < k; i += 2) {
            float a = xs[i] < cl ? cl : xs[i], b = xs[i + 1] > cr ? cr : xs[i + 1];
            uiSpan(r, row, a, b, c);
        }
    }
}
// faixa diagonal a 45 graus (de baixo-esquerda para cima-direita) entre x+y = k0 e x+y = k1
inline void uiBand(Renderer &r, float k0, float k1, float top, float bottom, unsigned c, const UiClip *clip) {
    UiPt p[4] = {{k0 - top, top}, {k1 - top, top}, {k1 - bottom, bottom}, {k0 - bottom, bottom}};
    uiPoly(r, p, 4, c, clip);
}
// pinta pixel a pixel por cobertura 0..1 (formas curvas)
template <class F> inline void uiPaint(Renderer &r, int x0, int y0, int x1, int y1, unsigned col, F cov, unsigned key = 0) {
    if (x1 <= x0 || y1 <= y0) return;
    if (r.paintBox(2, x0, y0, x1, y1, uiHash(key, col))) return;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            float c = cov(x + 0.5f, y + 0.5f);
            if (c <= 0.02f) continue;
            if (c > 1.f) c = 1.f;
            r.pixel(x, y, uiAlpha(col, (int)(c * 255)));
        }
}
inline float uiSdBox(float px, float py, float hx, float hy, float rad) {   // distancia ate um retangulo arredondado
    float qx = uiAbs(px) - hx + rad, qy = uiAbs(py) - hy + rad;
    float mx = qx > 0 ? qx : 0, my = qy > 0 ? qy : 0;
    float in = qx > qy ? qx : qy; if (in > 0) in = 0;
    return uiSqrt(mx * mx + my * my) + in - rad;
}
inline float uiClamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
inline float uiSin(float a) {                    // seno por polinomio (o app nao usa libm)
    const float PI = 3.14159265f, TP = 6.2831853f;
    while (a > PI) a -= TP;
    while (a < -PI) a += TP;
    float a2 = a * a;
    return a * (1.f - a2 / 6.f * (1.f - a2 / 20.f * (1.f - a2 / 42.f * (1.f - a2 / 72.f * (1.f - a2 / 110.f)))));
}

// brilho suave em volta de um retangulo arredondado
// inside=false: o chamador desenha uma moldura/cor opaca por cima do retangulo logo em seguida, entao o miolo nao precisa do brilho.
inline void uiGlow(Renderer &r, int x, int y, int w, int h, int rad, unsigned color, int spread, int peakAlpha, bool inside = true) {
    if (r.glow(x, y, w, h, rad, color, spread, peakAlpha, inside)) return;
    for (int i = spread; i >= 1; i--) {
        int a = peakAlpha * (spread - i + 1) / (spread * 3);
        r.roundRect(x - i, y - i, w + 2 * i, h + 2 * i, rad + i, uiAlpha(color, a));
    }
}
// contorno: preenche com a cor da borda e depois o miolo
inline void uiFrame(Renderer &r, int x, int y, int w, int h, int rad, int bw, unsigned border, unsigned fill) {
    r.roundRect(x, y, w, h, rad, border);
    r.roundRect(x + bw, y + bw, w - 2 * bw, h - 2 * bw, rad > bw ? rad - bw : 0, fill);
}

// ---------- Animacao: curvas de suavizacao e camada com deslocamento/transparencia ----------
inline float uiEaseOut(float t) { t = uiClamp01(t); float u = 1.f - t; return 1.f - u * u * u; }                    // desacelera no fim
inline float uiEaseInOut(float t) { t = uiClamp01(t); return t < 0.5f ? 4.f * t * t * t : 1.f - (1.f - t) * (1.f - t) * (1.f - t) * 4.f; }
inline float uiEaseBack(float t) {                                                                                   // passa um pouco do alvo e volta (efeito "pop")
    t = uiClamp01(t); const float c1 = 1.70158f, c3 = c1 + 1.f, u = t - 1.f;
    return 1.f + c3 * u * u * u + c1 * u * u;
}
inline float uiLerp(float a, float b, float t) { return a + (b - a) * t; }
inline float uiFrac(float v) { return v - (float)(int)v; }

// Desenha o que vier por cima de outro Renderer deslocado (dx, dy) e com opacidade 'a' (0..1). Usado nas transicoes de tela e na entrada
// dos blocos do Inicio. Imagens nao tem alfa no Renderer: escurecem na direcao do preto (o fundo do app).
struct UiFx : Renderer {
    Renderer &r; int dx, dy; float a;
    UiFx(Renderer &base, int x, int y, float alpha) : r(base), dx(x), dy(y), a(alpha < 0.f ? 0.f : alpha > 1.f ? 1.f : alpha) {}
    unsigned mul(unsigned c) const { return a >= 0.998f ? c : uiAlpha(c, (int)(a * 255.f + 0.5f)); }
    void dim(int x, int y, int w, int h) { if (a < 0.998f) r.fillRect(x + dx, y + dy, w, h, ((unsigned)((1.f - a) * 255.f) << 24) | 0x000000u); }
    int width() const override { return r.width(); }
    int height() const override { return r.height(); }
    void fillRect(int x, int y, int w, int h, unsigned c) override { r.fillRect(x + dx, y + dy, w, h, mul(c)); }
    void drawText(int x, int y, const std::string &t, unsigned c, int size) override { r.drawText(x + dx, y + dy, t, mul(c), size); }
    void roundRect(int x, int y, int w, int h, int rad, unsigned c) override { r.roundRect(x + dx, y + dy, w, h, rad, mul(c)); }
    void gradient(int x, int y, int w, int h, unsigned top, unsigned bot) override { r.gradient(x + dx, y + dy, w, h, mul(top), mul(bot)); }
    void pixel(int x, int y, unsigned c) override { r.pixel(x + dx, y + dy, mul(c)); }
    int textWidth(const std::string &t, int size) const override { return r.textWidth(t, size); }
    bool blitBackground() override { return false; }
    bool glow(int x, int y, int w, int h, int rad, unsigned color, int spread, int peak, bool inside) override {
        return r.glow(x + dx, y + dy, w, h, rad, color, spread, (int)(peak * a), inside);
    }
    void blitImage(int x, int y, int dw, int dh, const uint32_t *px, int sw, int sh) override { r.blitImage(x + dx, y + dy, dw, dh, px, sw, sh); dim(x, y, dw, dh); }
    void blitImageRound(int x, int y, int dw, int dh, const uint32_t *px, int sw, int sh, int rt, int rb) override {
        r.blitImageRound(x + dx, y + dy, dw, dh, px, sw, sh, rt, rb); dim(x, y, dw, dh);
    }
    void drawMask(int x, int y, int w, int h, const uint8_t *m, unsigned c) override { r.drawMask(x + dx, y + dy, w, h, m, mul(c)); }
    bool paintBox(int tag, int &x0, int &y0, int &x1, int &y1, unsigned key) override {
        int a0 = x0 + dx, b0 = y0 + dy, a1 = x1 + dx, b1 = y1 + dy;
        if (r.paintBox(tag, a0, b0, a1, b1, uiHash(key, (unsigned)(a * 255.f + 0.5f)))) return true;
        x0 = a0 - dx; y0 = b0 - dy; x1 = a1 - dx; y1 = b1 - dy;
        return false;
    }
};

// Texto proporcional (Inter) posicionado pelo CENTRO vertical das maiusculas (cy) e nao pela linha de base.
inline int uiSansL(Renderer &r, int x, int cy, const std::string &t, unsigned c, float size, int weight) {
    return sansDraw(r, x, cy + (int)(size * 0.3635f + 0.5f), t, c, size, weight);
}
inline void uiSansC(Renderer &r, int cx, int cy, const std::string &t, unsigned c, float size, int weight) {
    sansDraw(r, cx - sansWidth(t, size, weight) / 2, cy + (int)(size * 0.3635f + 0.5f), t, c, size, weight);
}
inline void uiSansR(Renderer &r, int rx, int cy, const std::string &t, unsigned c, float size, int weight) {
    sansDraw(r, rx - sansWidth(t, size, weight), cy + (int)(size * 0.3635f + 0.5f), t, c, size, weight);
}

// ---------- Marca Kick (estilo pixel) ----------
// "K" em blocos, caixa w x h
inline void uiKMark(Renderer &r, int x, int y, int w, int h, unsigned c) {
    struct R { float x0, x1, y0, y1; };
    static const R rs[8] = {{0, .370f, 0, 1}, {.370f, .491f, .245f, .764f}, {.491f, .620f, .136f, .882f}, {.620f, 1, 0, .318f},
                            {.620f, .861f, .318f, .445f}, {.620f, .741f, .445f, .564f}, {.620f, .861f, .564f, .691f}, {.620f, 1, .691f, 1}};
    for (const R &q : rs) {
        int rx0 = x + (int)(q.x0 * w + 0.5f), rx1 = x + (int)(q.x1 * w + 0.5f);
        int ry0 = y + (int)(q.y0 * h + 0.5f), ry1 = y + (int)(q.y1 * h + 0.5f);
        r.fillRect(rx0, ry0, rx1 - rx0, ry1 - ry0, c);
    }
}
// letras pesadas do wordmark (K I C P T V). Retorna a largura usada.
inline int uiLetterW(char ch, int h) {
    switch (ch) { case 'K': case 'C': case 'T': return h * 4 / 5; case 'I': return h * 17 / 50; case 'P': return h * 18 / 25; case 'V': return h * 9 / 10; default: return h * 7 / 20; }
}
inline int uiLetter(Renderer &r, char ch, int x, int y, int w, int h, unsigned c) {
    int t = h * 27 / 100;
    switch (ch) {
    case 'K': uiKMark(r, x, y, w, h, c); break;
    case 'I': r.fillRect(x, y, w, h, c); break;
    case 'C':
        r.fillRect(x, y, t, h, c); r.fillRect(x, y, w, t, c); r.fillRect(x, y + h - t, w, t, c);
        r.fillRect(x + w - t * 4 / 5, y + t, t * 4 / 5, t / 2, c); r.fillRect(x + w - t * 4 / 5, y + h - t - t / 2, t * 4 / 5, t / 2, c);
        break;
    case 'P': {
        int bh = h * 64 / 100;
        r.fillRect(x, y, t, h, c); r.fillRect(x, y, w, t, c); r.fillRect(x, y + bh - t, w, t, c); r.fillRect(x + w - t, y, t, bh, c);
        break; }
    case 'T': r.fillRect(x, y, w, t, c); r.fillRect(x + (w - t) / 2, y, t, h, c); break;
    case 'V': {
        float tw = t * 1.15f, fx = (float)x, fy = (float)y, fw = (float)w, fh = (float)h;
        UiPt a[4] = {{fx, fy}, {fx + tw, fy}, {fx + fw / 2 + tw / 2, fy + fh}, {fx + fw / 2 - tw / 2, fy + fh}};
        UiPt b[4] = {{fx + fw - tw, fy}, {fx + fw, fy}, {fx + fw / 2 + tw / 2, fy + fh}, {fx + fw / 2 - tw / 2, fy + fh}};
        uiPoly(r, a, 4, c); uiPoly(r, b, 4, c);
        break; }
    }
    return w;
}
// palavra com letras pesadas; wScale em % da largura normal (100 = normal). Retorna a largura total.
inline int uiWord(Renderer &r, const char *s, int x, int y, int h, unsigned c, int wScale = 100) {
    int cx = x, gap = h / 9 + 1;
    for (; *s; s++) {
        if (*s == ' ') { cx += h * 3 / 10; continue; }
        int w = uiLetterW(*s, h) * wScale / 100;
        uiLetter(r, *s, cx, y, w, h, c);
        cx += w + gap;
    }
    return cx - gap - x;
}

inline int uiWordWidth(const char *s, int h, int wScale = 100) {
    int cx = 0, gap = h / 9 + 1;
    for (; *s; s++) { if (*s == ' ') { cx += h * 3 / 10; continue; } cx += uiLetterW(*s, h) * wScale / 100 + gap; }
    return cx - gap;
}

// ---------- Icones ----------
inline void uiIconWifi(Renderer &r, int cx, int cy, int s, unsigned c) {   // (cx, cy) = ponto de baixo
    float t = s * 0.13f;
    for (int k = 1; k <= 3; k++) {
        float R = s * (0.30f * k + 0.05f);
        uiPaint(r, cx - (int)(R + 2), cy - (int)(R + 2), cx + (int)(R + 2), cy + 2, c, [&](float px, float py) {
            float dx = px - cx, dy = py - cy;
            if (dy > -s * 0.04f || uiAbs(dx) > -dy * 1.0f) return 0.f;
            float d = uiSqrt(dx * dx + dy * dy);
            return uiClamp01(0.5f - (uiAbs(d - R) - t * 0.5f));
        }, uiHash(uiHash(11, (unsigned)s), (unsigned)k));
    }
    r.roundRect(cx - (int)(s * 0.08f), cy - (int)(s * 0.08f), (int)(s * 0.16f), (int)(s * 0.16f), (int)(s * 0.08f), c);
}
inline void uiGlyphTriangle(Renderer &r, int cx, int cy, int s, unsigned c) {      // contorno de triangulo (botao △ do controle)
    const float ax = cx, ay = cy - s * 0.52f, bx = cx - s * 0.52f, by = cy + s * 0.40f, dx2 = cx + s * 0.52f, t = s * 0.14f;
    auto seg = [](float px, float py, float x1, float y1, float x2, float y2) {
        float vx = x2 - x1, vy = y2 - y1, wx = px - x1, wy = py - y1;
        float h = (wx * vx + wy * vy) / (vx * vx + vy * vy); h = h < 0.f ? 0.f : (h > 1.f ? 1.f : h);
        float qx = wx - vx * h, qy = wy - vy * h; return uiSqrt(qx * qx + qy * qy);
    };
    uiPaint(r, cx - s, cy - s, cx + s, cy + s, c, [&](float px, float py) {
        float d = seg(px, py, ax, ay, bx, by);
        float d2 = seg(px, py, bx, by, dx2, by); if (d2 < d) d = d2;
        float d3 = seg(px, py, dx2, by, ax, ay); if (d3 < d) d = d3;
        return uiClamp01(0.5f - (d - t * 0.5f));
    }, uiHash(12, (unsigned)s));
}
inline void uiIconSearch(Renderer &r, int cx, int cy, int s, unsigned c) {   // lupa
    const float t = s * 0.11f, R = s * 0.30f, ox = cx - s * 0.10f, oy = cy - s * 0.10f;
    const float ax = ox + R * 0.7071f, ay = oy + R * 0.7071f, bx = cx + s * 0.40f, by = cy + s * 0.40f;
    uiPaint(r, cx - s / 2 - 2, cy - s / 2 - 2, cx + s / 2 + 2, cy + s / 2 + 2, c, [&](float px, float py) {
        float dx = px - ox, dy = py - oy;
        float d = uiSqrt(dx * dx + dy * dy);
        float cv = uiClamp01(0.5f - (uiAbs(d - R) - t * 0.5f));
        float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
        float h = (wx * vx + wy * vy) / (vx * vx + vy * vy);
        h = h < 0.f ? 0.f : (h > 1.f ? 1.f : h);
        float qx = wx - vx * h, qy = wy - vy * h;
        float c2 = uiClamp01(0.5f - (uiSqrt(qx * qx + qy * qy) - t * 0.6f));
        return c2 > cv ? c2 : cv;
    }, uiHash(13, (unsigned)s));
}
inline void uiIconLink(Renderer &r, int cx, int cy, int s, unsigned c) {
    const float k = 0.7071f, t = s * 0.085f, hx = s * 0.30f, hy = s * 0.17f;
    uiPaint(r, cx - s / 2, cy - s / 2, cx + s / 2, cy + s / 2, c, [&](float px, float py) {
        float dx = px - cx, dy = py - cy;
        float u = (dx - dy) * k, v = (dx + dy) * k;
        float best = 0.f;
        for (int i = -1; i <= 1; i += 2) {
            float sd = uiSdBox(u - i * s * 0.19f, v, hx, hy, hy);
            float cv = uiClamp01(0.5f - (uiAbs(sd + t * 0.5f) - t * 0.5f));
            if (cv > best) best = cv;
        }
        return best;
    }, uiHash(14, (unsigned)s));
}
inline void uiIconClapper(Renderer &r, int x, int y, int s, unsigned c, unsigned bg) {
    float S = (float)s, fx = (float)x, fy = (float)y;
    r.roundRect(x, y + (int)(S * 0.50f), s, (int)(S * 0.50f), (int)(S * 0.07f), c);
    UiPt arm[4] = {{fx, fy + S * 0.30f}, {fx + S * 0.88f, fy + S * 0.06f}, {fx + S * 0.93f, fy + S * 0.24f}, {fx + S * 0.03f, fy + S * 0.47f}};
    uiPoly(r, arm, 4, c);
    for (int i = 0; i < 3; i++) {   // listras escuras do claquete
        float o = S * (0.14f + 0.22f * i);
        UiPt st[4] = {{fx + o, fy + S * 0.28f - o * 0.27f}, {fx + o + S * 0.09f, fy + S * 0.255f - o * 0.27f},
                      {fx + o + S * 0.02f, fy + S * 0.47f - o * 0.27f}, {fx + o - S * 0.07f, fy + S * 0.49f - o * 0.27f}};
        uiPoly(r, st, 4, bg);
    }
    r.fillRect(x, y + (int)(S * 0.47f), s, (int)(S * 0.045f) + 1, bg);
    r.roundRect(x + (int)(S * 0.22f), y + (int)(S * 0.62f), (int)(S * 0.16f), (int)(S * 0.06f), (int)(S * 0.03f), bg);
    r.roundRect(x + (int)(S * 0.62f), y + (int)(S * 0.62f), (int)(S * 0.16f), (int)(S * 0.06f), (int)(S * 0.03f), bg);
}
inline void uiAntennas(Renderer &r, float cx, float baseY, float S, float t, unsigned c) {
    UiPt a[4] = {{cx - S * 0.30f, baseY - S * 0.22f}, {cx - S * 0.30f + t, baseY - S * 0.22f}, {cx + t * 0.5f, baseY}, {cx - t * 0.5f, baseY}};
    UiPt b[4] = {{cx + S * 0.30f - t, baseY - S * 0.22f}, {cx + S * 0.30f, baseY - S * 0.22f}, {cx + t * 0.5f, baseY}, {cx - t * 0.5f, baseY}};
    uiPoly(r, a, 4, c); uiPoly(r, b, 4, c);
}
inline void uiIconTvPlay(Renderer &r, int x, int y, int s, unsigned c, unsigned bg) {
    float S = (float)s;
    uiAntennas(r, x + S * 0.5f, y + S * 0.22f, S, S * 0.07f, c);
    r.roundRect(x, y + (int)(S * 0.20f), s, (int)(S * 0.68f), (int)(S * 0.09f), c);
    r.roundRect(x + (int)(S * 0.065f), y + (int)(S * 0.265f), (int)(S * 0.87f), (int)(S * 0.55f), (int)(S * 0.04f), bg);
    UiPt tri[3] = {{x + S * 0.42f, y + S * 0.38f}, {x + S * 0.42f, y + S * 0.70f}, {x + S * 0.67f, y + S * 0.54f}};
    uiPoly(r, tri, 3, c);
    r.roundRect(x + (int)(S * 0.28f), y + (int)(S * 0.93f), (int)(S * 0.44f), (int)(S * 0.065f), (int)(S * 0.03f), c);
}
inline void uiIconTvRetro(Renderer &r, int x, int y, int s, unsigned c, unsigned bg) {
    float S = (float)s;
    uiAntennas(r, x + S * 0.5f, y + S * 0.26f, S, S * 0.07f, c);
    r.roundRect(x, y + (int)(S * 0.24f), s, (int)(S * 0.70f), (int)(S * 0.17f), c);
    r.roundRect(x + (int)(S * 0.095f), y + (int)(S * 0.335f), (int)(S * 0.64f), (int)(S * 0.52f), (int)(S * 0.11f), bg);
    r.roundRect(x + (int)(S * 0.83f), y + (int)(S * 0.575f), (int)(S * 0.06f), (int)(S * 0.06f), (int)(S * 0.03f), bg);
    r.roundRect(x + (int)(S * 0.17f), y + (int)(S * 0.925f), (int)(S * 0.16f), (int)(S * 0.06f), (int)(S * 0.03f), c);
    r.roundRect(x + (int)(S * 0.67f), y + (int)(S * 0.925f), (int)(S * 0.16f), (int)(S * 0.06f), (int)(S * 0.03f), c);
}

// ---------- Fundo e cabecalho ----------
inline void uiBackground(Renderer &r) {
    if (r.blitBackground()) return;
    const int W = r.width(), H = r.height();
    r.fillRect(0, 0, W, H, theme::BG);
    // brilho verde sutil no canto inferior direito
    for (int i = 18; i >= 1; i--) {
        int rad = 70 + i * 28;
        r.roundRect(W - rad + 60, H - rad + 60, rad * 2, rad * 2, rad, 0x0653FC18);
    }
    // faixa diagonal discreta no topo
    UiPt p[4] = {{1330, 0}, {1470, 0}, {1230, 190}, {1090, 190}};
    uiPoly(r, p, 4, 0x12FFFFFF);
    // riscos de neon nos cantos de cima (como na referencia): halo largo + nucleo fino
    static const struct { float k0, k1; unsigned c; } L[] = {
        {95, 255, 0x0A53FC18}, {150, 200, 0x2253FC18}, {160, 178, 0xB053FC18}, {222, 232, 0x6053FC18}, {262, 266, 0x3053FC18}};
    for (const auto &q : L) uiBand(r, q.k0, q.k1, 0, 300, q.c, nullptr);
    for (const auto &q : L) uiBand(r, (float)W + 40 + (q.k0 - 95), (float)W + 40 + (q.k1 - 95), 0, 300, q.c, nullptr);
}
inline int uiLogoWidth(int h) { return uiWordWidth("KICK", h) + h * 3 / 8 + uiWordWidth("IPTV", h); }
inline void uiLogo(Renderer &r, int x, int y, int h) {      // "KICK IPTV"
    int w = uiWord(r, "KICK", x, y, h, theme::GREEN);
    uiWord(r, "IPTV", x + w + h * 3 / 8, y, h, theme::TEXT);
}
inline void uiTopRight(Renderer &r, const std::string &hhmm, const std::string &date) {
    const int W = r.width();
    uiIconWifi(r, W - 301, 100, 80, theme::GREEN);
    r.fillRect(W - 230, 46, 2, 69, 0xFF6A6A6A);
    if (!hhmm.empty()) {
        const int rx = W - 72;
        uiSansR(r, rx, 68, hhmm, theme::TEXT, 49.f, SansBold);
        uiSansR(r, rx, 105, date, theme::SOFT, 22.f, SansMedium);
    }
}
inline void uiHeader(Renderer &r, const std::string &hhmm, const std::string &date) {
    uiBackground(r);
    uiLogo(r, 73, 46, 69);
    uiTopRight(r, hhmm, date);
}

// coracao (apoiar): dois circulos no alto + um triangulo embaixo (o entalhe do meio fica bem marcado), em linhas horizontais
inline void uiHeart(Renderer &r, int cx, int cy, int size, unsigned c) {
    const float half = size / 2.0f;
    for (int j = 0; j < size; j++) {
        float v = (half - j - 0.5f) / half;                          // topo = +1, base = -1
        int run = -1;                                                  // inicio do trecho preenchido (o entalhe do meio fica de fora)
        for (int i = 0; i <= size; i++) {
            bool in = false;
            if (i < size) {
                float u = (i + 0.5f - half) / half;
                float au = u < 0 ? -u : u;
                float dx = au - 0.5f, dy = v - 0.3f;                  // circulos de raio 0.5 centrados em (+-0.5, 0.3)
                in = dx * dx + dy * dy <= 0.25f;
                if (!in && v <= 0.3f && v >= -0.98f && au <= (v + 0.98f) * 0.78f) in = true;   // ponta de baixo
            }
            if (in && run < 0) run = i;
            else if (!in && run >= 0) { r.fillRect(cx - size / 2 + run, cy - size / 2 + j, i - run, 1, c); run = -1; }
        }
    }
}

// ---------- Desempenho (PS4) ----------
// O desenho e por software (CPU), entao efeitos que mexem na tela inteira a cada quadro deixam o app lento.
// Com tudo 'false' a tela PARA quando nada muda (0% de CPU) e so o trecho que mudou e redesenhado.
// Quer de volta o visual animado? Mude para true (custa fluidez no PS4).
// Efeitos visuais, em niveis (o app sobe/desce sozinho conforme o custo real dos quadros, ver UI::fxReport):
//   0 = parado (so redesenha o que muda);
//   1 = transicoes entre telas, entrada escalonada do Inicio, foco que desliza, CARROSSEL que passa sozinho (com barra de tempo);
//   2 = tudo do nivel 1 + brilho do foco "respirando", riscos de neon pulsando e particulas subindo.
// Para travar um nivel maximo na compilacao: -DKICK_UI_FX_MAX=0/1/2. No console: arquivo /data/kickiptv_sem_efeitos desliga tudo.
#ifndef KICK_UI_FX_MAX
#define KICK_UI_FX_MAX 2
#endif
constexpr int kUiFxMax = KICK_UI_FX_MAX;
constexpr double kHeroAutoSec = 7.0;                       // tempo de cada filme no carrossel do Inicio

struct UI {
    App &app;
    std::function<void(const std::string &)> coverRequest;
    std::function<bool(const std::string &, const uint32_t *&, int &, int &)> coverGet;
    // pede as capas: 1o argumento = o que esta na tela (em ordem), 2o = proximas paginas (pre-carregamento)
    std::function<void(const std::vector<std::string> &, const std::vector<std::string> &)> coverBatch;
    std::function<void(std::vector<std::string>)> coverBackground;   // lista inteira de capas, para baixar em segundo plano
    std::function<void(std::vector<std::string>)> coverBulk;         // TRIANGULO: baixa as capas de TODAS as categorias (ficam salvas no PS4)
    std::function<void()> coverBulkStop;
    std::function<bool()> coverBulkActive;
    std::string lastBatchKey, lastBgKey;
    Screen screen = Screen::Home;
    Tab tab = Tab::Kick;
    int homeRow = 1;          // 0 = banner, 1 = atalhos, 2 = lista M3U, 3 = comandos / apoiar
    int homeCol3 = 0;         // linha 3: 0 = comandos e ajuda, 1 = apoiar o app
    std::string donateUrl = kDonateUrl, donatePix = kDonatePixKey;   // (testes podem trocar)
    bool hasDonate() const { return !donateUrl.empty(); }
    bool donateSplash = false;                       // QR de doacao na abertura do app (fecha com X ou O)
    void showDonateSplash() { if (hasDonate()) donateSplash = true; }
    // carrossel do Inicio: filmes e series do catalogo (a Kick aparece so no atalho KICK TV, nunca aqui)
    //  logo = poster | backdrop = imagem larga do painel (vazio = nao tem) | plot = sinopse | key = "m:<id>" (filme) para pedir o backdrop ao painel
    struct HeroItem { int kind = 1; std::string title, sub, logo, cat, key, backdrop, plot, tlogo; uint32_t idx = 0; bool infoDone = false, logoDone = false; };   // kind: 1 filme, 2 serie
    std::vector<HeroItem> hero;
    std::string heroSig, lastHeroKey_;
    // Banner = filmes em alta do TMDB que existem no catalogo (homeview.hpp). Conjunto de ate 30 (heroPool_), 5 por vez; o seguinte (heroPend_) e preparado ao sair do Inicio.
    std::vector<HeroItem> heroPool_, heroPend_;
    std::set<std::string> heroShown_;                 // chaves ja mostradas (nao repete ate passar por todos)
    std::unordered_map<std::string, uint32_t> heroIdx_;   // nome normalizado -> filme do catalogo
    size_t heroIdxN_ = 0, heroMatchN_ = 0;            // tamanho do catalogo quando o indice/cruzamento foi feito
    double heroFirstT_ = -1, heroMatchT_ = -10, heroPendT_ = 0, heroAskT_ = 0;
    bool heroLocked_ = false;                         // banner fixo (o catalogo que continua chegando nao troca os filmes)
    bool heroAsked_ = false, heroTrendFail_ = false, heroWantSwap_ = false;
    int heroSetNo_ = 0;
    int heroInfoVer_ = 0;     // sobe quando chega um backdrop novo (pede a imagem)
    std::vector<uint32_t> peekBuf_[2]; std::string peekKey_[2];   // cartas laterais inclinadas ja montadas
    Screen prevScreen_ = Screen::Home;
    uint32_t heroSeed_ = 0;            // semente do sorteio dos filmes do banner (muda a cada abertura do app)
    bool detailBackHome = false;       // detalhe aberto pelo banner do Inicio: Voltar volta para o Inicio (nao para a aba)
    int heroCur = 0, heroFrom = 0;
    double heroT0 = -10, heroAuto = 0;
    int homeCol = 1;          // atalhos: 0 = apoiar (ou KICK TV se nao houver link), 1 = filmes, 2 = series, 3 = canais
    int helpScroll = 0;
    // ---- animacao ----
    // tick(t) roda uma vez por quadro; as telas leem animT/animDt e os valores suavizados (sm). Nenhum som: a interface e silenciosa.
    double animT = 0, fadeAt = -10, lastTickT = 0;     // relogio, quando a tela mudou
    int fxLevel = kUiFxMax, fxMax = kUiFxMax;          // nivel de efeitos atual / maximo permitido
    bool fxTrans() const { return fxLevel >= 1; }      // transicoes, foco suave, carrossel automatico
    bool fxBreath() const { return fxLevel >= 2; }     // brilho respirando, neon pulsando, particulas
    double fxEma_ = 0.02, fxChangeT_ = -100; int fxSlow_ = 0, fxFast_ = 0;
    int heroProgDrawn_ = -1;                           // passo da barra de tempo do carrossel ja desenhado (so redesenha quando muda)
    int heroProgStep(double t) const { double p = (t - heroAuto) / kHeroAutoSec; if (p < 0) p = 0; if (p > 1) p = 1; return (int)(p * 28.0); }
    // Governador: o laco principal informa o custo (s) de cada quadro animado. Lento de forma sustentada -> desce um nivel;
    // rapido por muito tempo -> sobe um nivel (ate fxMax). Devolve true se o nivel mudou.
    bool fxReport(double cost) {
        fxEma_ = fxEma_ * 0.9 + cost * 0.1;
        const bool cool = animT - fxChangeT_ > 3.0;
        if (fxEma_ > 0.045) { fxFast_ = 0; if (++fxSlow_ >= 16 && cool && fxLevel > 0) { fxLevel--; fxSlow_ = 0; fxChangeT_ = animT; fxEma_ = 0.03; return true; } }
        else if (fxEma_ < 0.022) { fxSlow_ = 0; if (++fxFast_ >= 900 && animT - fxChangeT_ > 40.0 && fxLevel < fxMax) { fxLevel++; fxFast_ = 0; fxChangeT_ = animT; return true; } }
        else { if (fxSlow_ > 0) fxSlow_--; fxFast_ = 0; }
        return false;
    }
    float animDt = 0.033f;                              // duracao do ultimo quadro (s)
    int fadeSig = -1, trDir = 1;                        // trDir: de que lado a tela nova entra (+1 direita, -1 esquerda)
    int prevScreenDepth = 0, prevTabSig = 0;
    std::map<int, float> smv_;                          // valores que "deslizam" ate o alvo (foco, brilho, escala)
    bool smFrozen_ = false, smBusy_ = false;
    static int screenDepth(Screen s) { return (s == Screen::Home || s == Screen::Login) ? 0 : s == Screen::Detail ? 2 : 1; }
    bool tick(double t) {
        smBusy_ = false;
        animDt = lastTickT > 0 ? (float)(t - lastTickT) : 0.033f;
        if (animDt < 0.001f) animDt = 0.001f;
        if (animDt > 0.1f) animDt = 0.1f;
        lastTickT = t; animT = t;
        int sig = (int)screen * 64 + (int)tab * 8 + (detailSeries ? 2 : 0);
        if (sig != fadeSig) {
            fadeSig = sig; fadeAt = t;
            int d = screenDepth(screen), tb = (int)tab;
            if (d != prevScreenDepth) trDir = d > prevScreenDepth ? 1 : -1;
            else trDir = tb >= prevTabSig ? 1 : -1;
            prevScreenDepth = d; prevTabSig = tb;
            smv_.clear();                               // cada tela comeca com o foco ja no lugar (sem "voar" de outra tela)
        }
        if (screen == Screen::Home && prevScreen_ != Screen::Home && prevScreen_ != Screen::Donate && prevScreen_ != Screen::Help) {   // voltou ao Inicio: novo sorteio dos filmes do banner
            heroOnEnterHome(t);
        }
        if (screen != Screen::Home && prevScreen_ == Screen::Home) heroOnLeaveHome();
        prevScreen_ = screen;
        heroTick(t);
        return wantsFrames();
    }
    bool wantsFrames() const { return screen != Screen::Help && screen != Screen::Donate; }     // as telas de texto/QR ficam paradas
    // valor que desliza ate 'target' (velocidade em 1/s). Na 1a vez ja nasce no alvo.
    float sm(int id, float target, float speed = 14.f) {
        if (!fxTrans()) { (void)id; (void)speed; return target; }      // sem efeitos: o foco vai direto ao alvo
        auto it = smv_.find(id);
        if (it == smv_.end()) { smv_[id] = target; return target; }
        if (smFrozen_) return it->second;                                                         // 2a passada do mesmo quadro: nao avanca de novo
        float x = speed * animDt, k = x / (1.f + x + 0.5f * x * x);                             // ~ 1 - e^-x
        it->second += (target - it->second) * k;
        if (uiAbs(target - it->second) < 0.003f) it->second = target; else smBusy_ = true;       // ainda deslizando: precisa de mais quadros
        return it->second;
    }
    // O quadro e desenhado em duas passadas (1a: so descobre o que mudou; 2a: pinta so esse trecho). Na 2a, as animacoes ficam congeladas.
    void freezeAnim(bool f) { smFrozen_ = f; }
    // Tem alguma animacao em andamento? (senao a tela fica parada e o app nao redesenha nada)
    bool animating() const { return smBusy_ || (fxTrans() && (animT - fadeAt < 1.1 || animT - heroT0 < 0.5)) || (fxBreath() && screen != Screen::Help && screen != Screen::Donate); }
    // O laco principal pergunta isto: precisa desenhar um quadro agora?
    bool needsFrame(double t) const {
        if (animating()) return true;
        if (fxTrans() && screen == Screen::Home && hero.size() > 1 && (t - heroAuto > kHeroAutoSec || heroProgStep(t) != heroProgDrawn_)) return true;   // o banner passa sozinho (e a barra de tempo anda)
        return false;
    }
    // Coisas que chegam de threads (backdrop/sinopse/logo do banner): chamar de tempos em tempos no laco principal. true = mudou algo.
    bool asyncPoll() {
        bool chg = false;
        if (screen == Screen::Detail && !detailSeries && !detailMetaDone && !detailUrl.empty()) {     // dados do filme chegaram da thread?
            Entry e; e.url = detailUrl; DetailMeta m = detailMeta;
            if (app.movieMeta(e, m)) { detailMeta = m; detailMetaDone = true; chg = true; }
        }
        kickPreApply();
        if (screen != Screen::Home) return chg;
        const int v = heroInfoVer_; const size_t n = hero.size();
        heroRebuild(); heroApplyInfo();
        return chg || v != heroInfoVer_ || n != hero.size();
    }
    float pulse() const { return fxBreath() ? 0.80f + 0.20f * uiSin((float)animT * 3.2f) : 0.90f; }   // brilho do foco (fixo; "respirando" so no nivel de efeitos 2)
    int pk(int base) const { return (int)(base * pulse()); }
    static bool looksLikeError(const std::string &m) {
        return m.find("Falha") != std::string::npos || m.find("offline") != std::string::npos || m.find("inválido") != std::string::npos ||
               m.find("não parece") != std::string::npos || m.find("Erro") != std::string::npos || m.find("erro") != std::string::npos;
    }
    int cursor[4] = {0, 0, 0, 0};
    int scroll[4] = {0, 0, 0, 0};
    int level = 0;            // so Series: 0 series, 1 temporadas, 2 episodios
    int catCur[4] = {0, 0, 0, 0}, catScroll[4] = {0, 0, 0, 0};   // categoria escolhida (barra da esquerda) em cada aba
    bool inItems = false;     // false = foco na barra de categorias, true = foco nos itens (Filmes/Series/Canais)
    std::string curSeries;
    // "Assistido recentemente" (Filmes e Series): vem do historico gravado pelo player; clicar retoma no minuto em que parou.
    std::vector<WatchRec> recMovies;               // mesma ordem dos itens da categoria de Filmes
    std::map<std::string, WatchRec> recSeries;     // nome da serie -> episodio em andamento
    std::string recSig;                            // assinatura do que ja foi montado (evita refazer a toa)
    int curSeason = 0;
    std::string kickLast;     // ultimo @ pesquisado
    // Tela Kick: 0 = menu | 1 = Lives agora (API oficial) | 2 = Favoritos | 3 = Historico
    int kickView = 0;
    std::vector<kickapi::Live> kickList;              // itens da visao atual (1..3)
    std::vector<std::string> kickFavs, kickHist;      // guardados em "kickfav" / "kickhist"
    int kickChip = 0, kickSel = 0, kickRowScroll = 0;  // tela Kick em grade: aba (0 ao vivo, 1 seguindo, 2 historico, 3 digitar), cartao e linha de cima
    bool kickInChips = true;                           // foco na barra de abas (senao na grade)
    double kickLoadedAt = -1e9;                        // quando a lista de lives foi baixada (relogio da UI)
    std::vector<kickapi::Live> kickCache; double kickCacheAt = -1000;       // lives baixadas ha pouco: trocar de aba nao refaz a consulta de rede
    std::string kickErr, kickCoverSig;                 // motivo da falha da lista | assinatura do ultimo pedido de miniaturas
    enum { kKCols = 5, kKRows = 2 };                   // grade de cartoes 5 x 2
    std::string m3uUrl;       // lista M3U atual
    std::vector<std::string> m3uLists;   // listas IPTV guardadas (a escolhida e m3uUrl)
    bool addingList = false;             // o teclado esta aberto para ADICIONAR uma lista (comeca vazio; vazio+OK nao remove nada)
    int srcCur = 1, srcScroll = 0;       // tela Fontes: linha escolhida / primeira linha visivel
    std::string defaultUrl;   // lista padrao do app (defaultlist.hpp). Preenchida = a lista e fixa: nao da para adicionar outra, so atualizar
    bool reloadRequested = false;   // o botao ATUALIZAR foi apertado: a plataforma baixa a lista de novo (veja o laco principal)
    std::string timeText, dateText;   // relogio (a plataforma atualiza)
    int textKind = 0;         // 0 nada, 1 = @streamer, 2 = endereco M3U, 3 = busca, 4 = usuario do app, 5 = senha do app
    std::string loginPass;    // senha digitada: SO na memoria (nunca vai para o disco; pedida a cada abertura do app)
    bool loginShow = false;   // olho: mostra a senha em vez de bolinhas
    int loginFocus = 0;       // 0 usuario, 1 senha, 2 olho, 3 botao Entrar
    std::string searchQ;
    std::vector<uint32_t> searchHits;
    // Pagina de detalhes (filme / serie)
    bool detailSeries = false;
    std::string detailTitle, detailLogo, detailUrl, detailGroup;   // titulo ja limpo (sem ano/qualidade); detailGroup = categoria
    int detailSeasonIdx = 0;
    int detailFocus = 0;       // 0 Assistir, 1 temporadas, 2 episodios
    int detailEpCur = 0;
    // Aberta por "Assistido recentemente": dois botoes ("Continuar de MM:SS" e "Assistir do inicio"); detailBtn: 0 continuar, 1 inicio
    long long detailResumeSec = 0; std::string detailResumeUrl, detailResumeTitle, detailResumeEp; int detailBtn = 0;   // detailResumeEp: "T1 E3" (so serie)
    int detailEpScroll = 0, detailSeaScroll = 0;   // primeiro cartao / aba visivel
    std::vector<int> detailSeasons;
    DetailMeta detailMeta;
    bool detailMetaDone = false;                          // os dados do painel (sinopse/generos/nota) ja entraram na pagina de detalhes do filme
    // Gancho opcional: preenche sinopse/nota/generos/duracao (ex.: TMDB). Chamado ao abrir a pagina, ja com o que da para tirar do nome.
    std::function<bool(const std::string &title, bool series, DetailMeta &)> metaLookup;
    static const int kDetEps = 5, kDetTabs = 5;    // cartoes e abas visiveis por vez
    static const int kRows = 10;
    static const int ImgW = 148, ImgH = 222;       // tamanho do poster (igual ao da miniatura em imgcache.hpp)
    static const int kCols = 8, kGridRows = 3;     // grade de posters (Filmes, Series, Canais)

    explicit UI(App &a) : app(a) {}

    static Tab tileTab(int col) { static const Tab m[4] = {Tab::Kick, Tab::Movies, Tab::Series, Tab::Channels}; return m[col & 3]; }
    // L1/R1 entre as listas: Filmes -> Series -> Canais (a Kick TV abre so pelo banner)
    static Tab cycleTab(Tab t, int dir) {
        static const Tab m[3] = {Tab::Movies, Tab::Series, Tab::Channels};
        int cur = -1; for (int i = 0; i < 3; i++) if (m[i] == t) cur = i;
        if (cur < 0) return dir > 0 ? Tab::Movies : Tab::Channels;
        return m[(cur + (dir > 0 ? 1 : 2)) % 3];
    }
    static int tabTile(Tab t) { for (int i = 0; i < 4; i++) if (tileTab(i) == t) return i; return 0; }

    // Dados guardados da ultima vez
    void loadSaved() {
        kickLast = kickSlug(app.pf.loadSetting("kick"));
        kickFavs = kickapi::splitSlugs(app.pf.loadSetting("kickfav"));
        kickHist = kickapi::splitSlugs(app.pf.loadSetting("kickhist"));
        m3uUrl = app.pf.loadSetting("m3u");
        if (defaultUrl.empty() && app.pf.loadSetting("listmig") != "2") {      // versao nova: apaga as listas antigas salvas e fica so a lista do app (1 vez)
            const auto d = defaultListUrls();
            if (!d.empty()) {
                m3uUrl = d.front();
                app.pf.saveSetting("m3u", m3uUrl);
                app.pf.saveSetting("m3ulists", d.front() + "\n");
                app.pf.saveSetting("m3useed", "1");
                app.pf.cacheClear();                                           // copia local da lista antiga nao serve mais
                app.pf.saveSetting("listmig", "2");
            }
        }
        if (!defaultUrl.empty()) m3uUrl = defaultUrl;       // lista fixa (so se a plataforma preencher defaultUrl; o app nao preenche mais)
        m3uLists.clear();
        { const std::string raw = app.pf.loadSetting("m3ulists"); size_t st = 0;      // uma URL por linha
          while (st <= raw.size()) {
              size_t e = raw.find('\n', st); if (e == std::string::npos) e = raw.size();
              std::string u = raw.substr(st, e - st);
              while (!u.empty() && (u.back() == '\r' || u.back() == ' ')) u.pop_back();
              if (!u.empty() && std::find(m3uLists.begin(), m3uLists.end(), u) == m3uLists.end() && m3uLists.size() < kMaxLists) m3uLists.push_back(u);
              st = e + 1;
          } }
        if (!m3uUrl.empty() && defaultUrl.empty()) addSavedList(m3uUrl, false);
        if (defaultUrl.empty() && app.pf.loadSetting("m3useed") != "1") {      // 1a vez: as listas do app entram na escolha (podem ser trocadas/removidas)
            const auto d = defaultListUrls();
            for (const auto &u : d) addSavedList(u, false);
            if (m3uUrl.empty() && !d.empty()) m3uUrl = d.front();
            saveLists(); app.pf.saveSetting("m3useed", "1");
        }
        if (defaultUrl.empty()) scanFtpLists(true);        // listas colocadas por FTP em /data/kickiptv_listas/
    }
    static constexpr size_t kMaxLists = 8;
    // ---- Listas por FTP: /data/kickiptv_listas/ (ou direto em /data) com lista1..lista8 .txt (link ou "servidor usuario senha") e .m3u/.m3u8 (arquivo da lista) ----
    static std::string ftpNormalize(std::string url) {
        size_t a = url.find_first_not_of(" \t\r\n"), b = url.find_last_not_of(" \t\r\n");
        url = a == std::string::npos ? "" : url.substr(a, b - a + 1);
        if (url.empty()) return url;
        std::vector<std::string> tk; std::string cur;
        for (char c : url) { if (c == ' ' || c == '|' || c == '\t') { if (!cur.empty()) { tk.push_back(cur); cur.clear(); } } else cur += c; }
        if (!cur.empty()) tk.push_back(cur);
        if (tk.size() == 3 && url.find("get.php") == std::string::npos) {
            std::string host = tk[0];
            if (host.compare(0, 7, "http://") != 0 && host.compare(0, 8, "https://") != 0) host = "http://" + host;
            while (!host.empty() && host.back() == '/') host.pop_back();
            return host + "/get.php?username=" + tk[1] + "&password=" + tk[2] + "&type=m3u_plus&output=ts";
        }
        if (url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) url = "http://" + url;
        return url;
    }
    // true = entrou alguma lista nova. 'choose' = se nao ha lista escolhida, escolhe a primeira encontrada.
    std::set<std::string> ftpSeen_;
    bool scanFtpLists(bool choose) {
        static const char *dirs[] = {"/data/kickiptv_listas/", "/data/"};
        bool added = false;
        std::vector<std::pair<std::string, std::string>> cands;           // {base, caminho do .txt}
        for (const char *d : dirs) for (int i = 1; i <= 8; i++) { const std::string b = std::string(d) + "lista" + std::to_string(i); cands.push_back({b, b + ".txt"}); }
        cands.push_back({"/data/kickiptv_listas", "/data/kickiptv_listas"});            // tolerancia: um ARQUIVO chamado kickiptv_listas (ou .txt) em /data com o link
        cands.push_back({"/data/kickiptv_listas.txt", "/data/kickiptv_listas.txt"});
        for (const auto &cd : cands) {
            const std::string &base = cd.first;
            std::string url;
            const std::string txt = app.pf.readLocalFile(cd.second, 4096);
            if (!txt.empty()) {
                size_t e = txt.find_first_of("\r\n");                       // 1a linha nao vazia
                std::string ln = txt;
                size_t st = 0; while (st < ln.size() && (ln[st] == '\r' || ln[st] == '\n' || ln[st] == ' ' || ln[st] == '\t')) st++;
                ln = ln.substr(st); e = ln.find_first_of("\r\n"); if (e != std::string::npos) ln.resize(e);
                url = ftpNormalize(ln);
            } else if (base.find("lista") != std::string::npos && app.pf.localFileExists(base + ".m3u")) url = "file://" + base + ".m3u";
            else if (base.find("lista") != std::string::npos && app.pf.localFileExists(base + ".m3u8")) url = "file://" + base + ".m3u8";
            if (url.empty()) continue;
            if (!ftpSeen_.count(base)) { ftpSeen_.insert(base); app.pf.diag("ftp-lista-encontrada " + base + (txt.empty() ? " (arquivo m3u)" : " (txt)")); }
            bool have = false; for (auto &u : m3uLists) if (u == url) have = true;
            if (have) continue;
            addSavedList(url, false); added = true;
            if (choose && m3uUrl.empty()) { m3uUrl = url; app.pf.saveSetting("m3u", url); }
        }
        if (added) saveLists();
        return added;
    }
    void saveLists() { std::string s; for (auto &u : m3uLists) s += u + "\n"; app.pf.saveSetting("m3ulists", s); }
    void addSavedList(const std::string &url, bool save = true) {
        if (url.empty() || url.find_first_of("\r\n") != std::string::npos) return;
        for (auto &u : m3uLists) if (u == url) return;
        if (m3uLists.size() >= kMaxLists) m3uLists.erase(m3uLists.begin());
        m3uLists.push_back(url);
        if (save) saveLists();
    }
    void dropSavedList(const std::string &url) {
        for (size_t i = 0; i < m3uLists.size(); i++) if (m3uLists[i] == url) { m3uLists.erase(m3uLists.begin() + i); break; }
        saveLists();
    }
    bool listLocked() const { return !defaultUrl.empty(); }
    bool hasSavedList() const { return !m3uUrl.empty(); }
    static bool isFileList(const std::string &u) { return u.compare(0, 7, "file://") == 0; }
    void loadFileList(const std::string &url) {                      // lista M3U que esta num arquivo local (FTP): le na hora, sem rede
        m3uUrl = url; app.pf.saveSetting("m3u", url);
        if (app.loadM3U(url)) resetBrowse(); else app.say("Nao consegui ler o arquivo da lista (confira se ele esta em /data/kickiptv_listas/)");
    }
    void loadSavedList() {
        if (isFileList(m3uUrl)) { loadFileList(m3uUrl); return; }
        // Categorias do painel NA HORA (so nomes: 3 pedidos leves). Mensagem visivel no rodape.
        std::vector<std::string> urls;
        if (!m3uUrl.empty()) urls.push_back(m3uUrl);
        else for (const auto &u : defaultListUrls()) urls.push_back(u);
        if (urls.empty()) { app.say("Nenhuma lista configurada"); return; }
        m3uUrl = urls[0];
        app.pf.saveSetting("m3u", m3uUrl);
        app.say("Carregando categorias...");
        app.pf.busy("Carregando categorias...");   // redesenha o menu com a mensagem antes da rede
        bool ok = false;
        for (size_t i = 0; i < urls.size(); i++) {
            if (i > 0) {
                app.say("Tentando outro painel (" + std::to_string(i + 1) + "/" + std::to_string(urls.size()) + ")...");
                app.pf.busy("Carregando categorias...");
            }
            // useCache=false: nao usa xtcats; so get_*_categories da rede
            if (app.loadM3U(urls[i], true)) {          // copia local (categorias + itens): abre na hora; o painel so confere em segundo plano
                m3uUrl = urls[i];
                app.pf.saveSetting("m3u", urls[i]);
                ok = true;
                break;
            }
            if (!m3uUrl.empty() && i == 0 && urls.size() == 1) break;
        }
        if (ok) {
            // Categorias abrem sob demanda (App::ensureCategory): so a que o usuario abrir e baixada. Sem baixar o catalogo todo e sem cache local.
            resetBrowse();
        }
    }

    // Itens da tela Kick TV
    enum { KA_TYPE = 0, KA_LAST = 1, KA_LIVES = 2, KA_FAVS = 3, KA_HIST = 4, KA_ENTRY = 100 };
    std::vector<int> kickActions() const {
        std::vector<int> a;
        if (kickView != 0) { for (size_t i = 0; i < kickList.size(); i++) a.push_back(KA_ENTRY + (int)i); return a; }
        a.push_back(KA_TYPE);
        if (!kickLast.empty()) a.push_back(KA_LAST);
        a.push_back(KA_LIVES);
        if (!kickFavs.empty()) a.push_back(KA_FAVS);
        if (!kickHist.empty()) a.push_back(KA_HIST);
        return a;
    }
    const kickapi::Live *kickEntry(int a) const { int i = a - KA_ENTRY; return i >= 0 && i < (int)kickList.size() ? &kickList[i] : nullptr; }
    std::string kickLabel(int a) const {
        if (const kickapi::Live *l = kickEntry(a)) {
            std::string s = "@" + l->slug;
            if (kickapi::contains(kickFavs, l->slug)) s = "* " + s;
            if (kickView == 2 && !l->live) return s + "   (offline)";
            return l->live && l->viewers > 0 ? s + "   " + kickapi::fmtViewers(l->viewers) + " assistindo" : s;
        }
        switch (a) {
        case KA_LAST: return "Assistir @" + kickLast;
        case KA_LIVES: return "Lives agora";
        case KA_FAVS: return "Favoritos (" + std::to_string(kickFavs.size()) + ")";
        case KA_HIST: return "Histórico";
        default: return "Digitar @streamer";
        }
    }
    std::string kickSub(int a) const {
        if (const kickapi::Live *l = kickEntry(a)) {
            std::string s = l->category;
            if (!l->title.empty()) s += (s.empty() ? "" : "  |  ") + l->title;
            if (s.empty()) s = kickView == 1 ? "ao vivo" : (l->live ? "ao vivo agora" : "sem live no momento");
            return s;
        }
        switch (a) {
        case KA_LAST: return "Abrir de novo o último canal pesquisado";
        case KA_LIVES: return "As lives mais assistidas agora (API oficial da Kick)";
        case KA_FAVS: return "Seus streamers favoritos e quem está ao vivo";
        case KA_HIST: return "Os últimos canais que você abriu";
        default: return "Abre o teclado na tela e procura o canal ao vivo";
        }
    }
    std::string kickIcon(int a) const {
        if (const kickapi::Live *l = kickEntry(a)) return kickView == 1 || l->live ? "+" : "-";
        switch (a) { case KA_LAST: return ">"; case KA_LIVES: return "L"; case KA_FAVS: return "*"; case KA_HIST: return "H"; default: return "@"; }
    }
    void kickPersist() {
        app.pf.saveSetting("kickfav", kickapi::joinSlugs(kickFavs));
        app.pf.saveSetting("kickhist", kickapi::joinSlugs(kickHist));
    }
    void kickWatch(const std::string &slug) {
        kickLast = slug;
        kickapi::remember(kickHist, slug);
        app.pf.saveSetting("kick", slug);
        kickPersist();
        app.watchKick(slug);
    }
    // lives no ar, com cache de 5 min (△ ou X no chip "Ao vivo" atualiza na hora) (cada consulta de rede trava a tela enquanto espera)
    // Baixa a lista uma vez com o app parado no menu (chamado pela plataforma ~2 s depois de abrir): entrar na Kick fica instantaneo.
    // Pre-busca das lives da Kick em SEGUNDO PLANO (antes era na thread principal: a tela do Inicio congelava ~1,3 s com a rede da Kick).
    struct KickPre { std::atomic<bool> busy{false}, done{false}; std::mutex m; std::vector<kickapi::Live> v; };
    std::shared_ptr<KickPre> kickPre_;
    void kickPreApply() {
        if (!kickPre_ || !kickPre_->done.exchange(false)) return;
        std::lock_guard<std::mutex> l(kickPre_->m);
        if (kickCache.empty() && !kickPre_->v.empty()) { kickCache = std::move(kickPre_->v); kickCacheAt = animT; }
    }
    void kickPrefetch() {
        if (!app.kickClient.configured() || !kickCache.empty()) return;
        if (kickPre_ && kickPre_->busy.load()) return;
        auto sh = std::make_shared<KickPre>(); kickPre_ = sh; sh->busy = true;
        App *ap = &app;
        std::thread([sh, ap]() {
            try {
                bgPrio();
                std::vector<kickapi::Live> v; std::string e;
                const bool ok = ap->kickClient.lives([ap](const char *m, const std::string &u, const std::string &a, const std::string &b, std::string &o, int &st) {
                    return ap->pf.httpApi(m, u, a, b, o, st);
                }, v, e, 60);
                if (ok) { std::lock_guard<std::mutex> l(sh->m); sh->v = std::move(v); }
            } catch (...) {}
            sh->done = true; sh->busy = false;
        }).detach();
    }
    bool kickFetchLives(std::vector<kickapi::Live> &out, std::string &err) {
        for (int i = 0; i < 500 && kickPre_ && kickPre_->busy.load(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(20));   // pre-busca em andamento: espera (nao consulta duas vezes)
        kickPreApply();
        if (!kickCache.empty() && animT - kickCacheAt < 300.0 && animT >= kickCacheAt) { out = kickCache; return true; }
        if (!app.kickLives(out, err)) return false;
        kickCache = out; kickCacheAt = animT;
        return true;
    }
    static std::string kickLow(std::string x) { for (auto &c : x) if (c >= 'A' && c <= 'Z') c = (char)(c + 32); return x; }
    bool kickOpenView(int v) {
        std::string err;
        std::vector<kickapi::Live> items;
        if (v == 1) {
            if (!kickFetchLives(items, err)) { kickErr = err; app.say("Falha: " + err); return false; }
            kickErr.clear();
            if (items.empty()) { app.say("Nenhuma live no ar agora"); }
        } else {
            const std::vector<std::string> &src = v == 2 ? kickFavs : kickHist;
            for (auto &sl : src) { kickapi::Live l; l.slug = sl; l.live = false; items.push_back(l); }
            if (items.empty()) { app.say(v == 2 ? "Nenhum favorito ainda: aperte □ em um canal" : "Histórico vazio"); return false; }
            // Status ao vivo: cruza com a lista oficial (1 consulta, ou nenhuma se ja esta em cache) em vez de 1 consulta POR canal (travava a tela por varios segundos)
            std::vector<kickapi::Live> all; std::string e2;
            if (app.kickClient.configured() && kickFetchLives(all, e2)) {
                for (auto &it : items) for (auto &a : all) if (kickLow(a.slug) == kickLow(it.slug)) { it = a; it.slug = a.slug; break; }
            } else app.kickRefreshStatus(items, 6);
            if (v == 2) std::stable_sort(items.begin(), items.end(), [](const kickapi::Live &a, const kickapi::Live &b) { return a.live != b.live ? a.live : a.viewers > b.viewers; });
        }
        kickList = items; kickView = v; kickChip = v - 1;
        kickSel = kickRowScroll = 0; kickInChips = kickList.empty(); kickLoadedAt = animT; kickCoverSig.clear();
        if (!items.empty()) app.say(v == 1 ? std::to_string(items.size()) + " lives no ar" : (v == 2 ? "Seguindo: □ remove dos favoritos" : "Histórico: □ favorita"));
        return true;
    }
    // Ao abrir a tela da Kick: lives no ar (se ha chave da API), senao os favoritos, senao o historico.
    void kickEnter() {
        kickSel = kickRowScroll = 0; kickInChips = true; kickCoverSig.clear();
        if (kickView == 1 && !kickList.empty() && animT - kickLoadedAt < 90) { kickInChips = false; return; }     // acabou de baixar: reaproveita
        if (app.kickClient.configured() && kickOpenView(1)) return;
        if (!kickFavs.empty() && kickOpenView(2)) return;
        if (!kickHist.empty() && kickOpenView(3)) return;
        kickView = app.kickClient.configured() ? 1 : 2; kickChip = kickView - 1; kickList.clear(); kickInChips = true;
    }
    const kickapi::Live *kickSelected() const { return kickSel >= 0 && kickSel < (int)kickList.size() ? &kickList[kickSel] : nullptr; }
    void kickToggleFav() {
        const kickapi::Live *l = kickSelected();
        std::string slug = l && !kickInChips ? l->slug : kickLast;
        if (slug.empty()) { app.say("Escolha um canal para favoritar"); return; }
        bool now = kickapi::toggle(kickFavs, slug);
        kickPersist();
        app.say(now ? "@" + slug + " nos favoritos" : "@" + slug + " saiu dos favoritos");
    }
    void handleKick(Input in) {
        const int n = (int)kickList.size(), cols = kKCols;
        if (in == Input::Back) { screen = Screen::Home; return; }
        if (kickInChips) {
            switch (in) {
            case Input::Left: kickChip = std::max(0, kickChip - 1); break;
            case Input::Right: kickChip = std::min(3, kickChip + 1); break;
            case Input::Down: if (n > 0) kickInChips = false; break;
            case Input::Confirm:
                if (kickChip == 3) { textKind = 1; app.pf.requestText("@ do streamer"); }
                else { if (kickChip == 0 && kickView == 1) kickCacheAt = -1000; kickOpenView(kickChip + 1); }     // X no chip "Ao vivo" ja ativo = atualizar
                break;
            default: break;
            }
            return;
        }
        int row = kickSel / cols, col = kickSel % cols, rows = (n + cols - 1) / cols;
        switch (in) {
        case Input::Left: if (col > 0) kickSel--; break;
        case Input::Right: if (col < cols - 1 && kickSel + 1 < n) kickSel++; break;
        case Input::Up: if (row == 0) kickInChips = true; else kickSel -= cols; break;
        case Input::Down: if (row + 1 < rows) kickSel = std::min(n - 1, kickSel + cols); break;
        case Input::PageUp: kickSel = std::max(0, kickSel - cols * kKRows); break;
        case Input::PageDown: kickSel = std::min(n - 1, kickSel + cols * kKRows); break;
        case Input::Confirm: if (const kickapi::Live *l = kickSelected()) { std::string sl = l->slug; kickWatch(sl); } break;
        case Input::Extra: if (kickView == 1) { kickCacheAt = -1000; kickOpenView(1); } break;     // triangulo: atualizar as lives
        default: break;
        }
        row = kickSel / cols;
        if (row < kickRowScroll) kickRowScroll = row;
        if (row >= kickRowScroll + kKRows) kickRowScroll = row - kKRows + 1;
    }
    // miniaturas (16:9) do que esta na tela e das proximas linhas
    static std::string kickThumbKey(const kickapi::Live &l) { return l.thumb.size() > 8 ? coverVariantKey(l.thumb, 336, 189) : std::string(); }
    void kickWantCovers() {
        if (!coverBatch) return;
        std::string sig = std::to_string(kickView) + "|" + std::to_string(kickRowScroll) + "|" + std::to_string(kickList.size()) + "|" + std::to_string(kickLoadedAt);
        if (sig == kickCoverSig) return;
        kickCoverSig = sig;
        std::vector<std::string> front, back;
        const int per = kKCols * kKRows, first = kickRowScroll * kKCols;
        for (int i = first; i < first + per && i < (int)kickList.size(); i++) front.push_back(kickThumbKey(kickList[i]));
        for (int i = first + per; i < first + per * 3 && i < (int)kickList.size(); i++) back.push_back(kickThumbKey(kickList[i]));
        coverBatch(front, back);
    }
    // Capa tvg-logo (filmes, canais, series)
    std::string itemLogo(int i) const {
        const Playlist &p = app.list;
        if (i < 0 || i >= itemCount()) return "";
        if (searching()) {
            uint32_t hi = searchHits[i];
            if (tab == Tab::Movies && hi < p.movies.size()) return p.movies[hi].logo;
            if (tab == Tab::Channels && hi < p.channels.size()) return p.channels[hi].logo;
            if (tab == Tab::Series) return seriesLogo(seriesNameAt(hi));
            return "";
        }
        const Category *c = curCat();
        if (tab == Tab::Movies && c && i < (int)c->items.size())
            return p.movies[c->items[i]].logo;
        if (tab == Tab::Channels && c && i < (int)c->items.size())
            return p.channels[c->items[i]].logo;
        if (tab == Tab::Series && level == 0 && c && i < (int)c->series.size()) {
            return seriesLogo(c->series[i]);
        }
        if (tab == Tab::Series && level == 2) {
            auto it = p.seriesTree.find(curSeries);
            if (it == p.seriesTree.end()) return "";
            auto st = it->second.find(curSeason);
            if (st == it->second.end() || i >= (int)st->second.size()) return "";
            return st->second[i].logo;
        }
        return "";
    }


    // Quantidade de itens e nome de UM item, sem copiar a lista inteira.
    // (Antes, cada aperto de botao e cada quadro copiavam o nome de TODOS os canais: com listas de milhares de canais isso travava.)
    static bool browsable(Tab t) { return t != Tab::Kick; }

    // Episodios sempre em ordem SxxE01, E02... (M3U costuma vir baguncado)
    static std::vector<Entry> sortedEps(const std::vector<Entry> &in) {
        std::vector<Entry> v = in;
        std::sort(v.begin(), v.end(), [](const Entry &a, const Entry &b) {
            if (a.episode != b.episode) return a.episode < b.episode;
            return a.name < b.name;
        });
        return v;
    }

    bool gridMode() const { return browsable(tab) && !(tab == Tab::Series && level > 0); }   // temporadas/episodios continuam em lista
    std::string seriesLogo(const std::string &name) const {
        auto it = app.list.seriesTree.find(name);
        if (it != app.list.seriesTree.end() && !it->second.empty()) {
            const auto &eps = it->second.begin()->second;
            if (!eps.empty() && !eps[0].logo.empty()) return eps[0].logo;
        }
        auto ri = app.list.seriesInfo.find(name);      // painel Xtream: a capa vem na lista de series
        if (ri != app.list.seriesInfo.end() && !ri->second.cover.empty()) return ri->second.cover;
        auto rs = recSeries.find(name);                // "Assistido recentemente": a capa guardada no historico
        return rs == recSeries.end() ? "" : rs->second.logo;
    }
    // pede as capas da tela atual (so quando algo mudou) e das proximas paginas, para ja estarem prontas
    void wantCovers(int firstVisible, int visibleCount) {
        if (!coverBatch) return;
        const Playlist &p = app.list;
        int n = itemCount();
        std::string key = std::to_string((int)tab) + "|" + std::to_string(catCur[(int)tab]) + "|" + std::to_string(level) + "|" + curSeries + "|" +
                          std::to_string(curSeason) + "|" + std::to_string(firstVisible) + "|" + std::to_string(p.channels.size() + p.movies.size() * 7 + p.seriesTree.size() * 13);
        if (key == lastBatchKey) return;
        lastBatchKey = key;
        std::vector<std::string> front, back;
        for (int i = firstVisible; i < firstVisible + visibleCount && i < n; i++) front.push_back(itemLogo(i));
        int per = visibleCount;
        for (int i = firstVisible + visibleCount; i < firstVisible + visibleCount * 3 && i < n; i++) back.push_back(itemLogo(i));   // 2 paginas adiante
        for (int i = std::max(0, firstVisible - per); i < firstVisible; i++) back.push_back(itemLogo(i));                           // e a anterior
        coverBatch(front, back);
    }
    // Todas as capas da lista, em ordem de importancia (as 3 abas intercaladas: primeira categoria de cada uma primeiro).
    // O baixador de fundo guarda isso no disco; depois disso abrir qualquer aba mostra as capas na hora.
    void backgroundCovers() {
        if (!coverBackground) return;
        const Playlist &p = app.list;
        std::string key = std::to_string(p.channels.size()) + "|" + std::to_string(p.movies.size()) + "|" + std::to_string(p.seriesTree.size());
        if (key == lastBgKey) return;
        lastBgKey = key;
        // So as primeiras capas de cada aba (as outras sao baixadas quando aparecem na tela). Antes copiava o endereco de TODAS as
        // capas (centenas de milhares de textos, varias copias) e isso estourava a memoria assim que a lista terminava de carregar.
        // A primeira tela de cada uma das primeiras categorias (abrir uma categoria mostra as capas na hora); o resto baixa ao aparecer.
        const size_t kPerCat = (size_t)(kCols * kGridRows), kMaxCats = 14;
        std::vector<std::string> mv, sr, ch;
        { size_t k = 0; for (const auto &c : p.movieCats) { if (k++ >= kMaxCats) break; for (size_t j = 0; j < c.items.size() && j < kPerCat; j++) mv.push_back(p.movies[c.items[j]].logo); } }
        { size_t k = 0; for (const auto &c : p.seriesCats) { if (k++ >= kMaxCats) break; for (size_t j = 0; j < c.series.size() && j < kPerCat; j++) sr.push_back(seriesLogo(c.series[j])); } }
        { size_t k = 0; for (const auto &c : p.channelCats) { if (k++ >= kMaxCats) break; for (size_t j = 0; j < c.items.size() && j < kPerCat; j++) ch.push_back(p.channels[c.items[j]].logo); } }
        std::vector<std::string> all;
        all.reserve(mv.size() + sr.size() + ch.size());
        for (size_t i = 0; i < std::max(mv.size(), std::max(sr.size(), ch.size())); i++) {   // intercala as 3 listas
            if (i < mv.size()) all.push_back(std::move(mv[i]));
            if (i < sr.size()) all.push_back(std::move(sr[i]));
            if (i < ch.size()) all.push_back(std::move(ch[i]));
        }
        coverBackground(std::move(all));
    }
    // Inicio: ja baixa as primeiras capas de cada aba (quando a lista carrega), para abrir tudo com as capas prontas
    // Capas das primeiras linhas de cada aba (carregam antes de abrir a aba). 'key' muda quando a lista muda.
    std::string homeCoverKey() const {
        const Playlist &p = app.list;
        return "H|" + std::to_string(p.channels.size()) + "|" + std::to_string(p.movies.size()) + "|" + std::to_string(p.seriesTree.size());
    }
    std::vector<std::string> homeCoverList() const {
        const Playlist &p = app.list;
        std::vector<std::string> back;
        const int per = kCols * kGridRows;
        if (!p.movieCats.empty()) for (size_t i = 0; i < p.movieCats[0].items.size() && (int)i < per; i++) back.push_back(p.movies[p.movieCats[0].items[i]].logo);
        if (!p.seriesCats.empty()) for (size_t i = 0; i < p.seriesCats[0].series.size() && (int)i < per; i++) back.push_back(seriesLogo(p.seriesCats[0].series[i]));
        if (!p.channelCats.empty()) for (size_t i = 0; i < p.channelCats[0].items.size() && (int)i < per; i++) back.push_back(p.channels[p.channelCats[0].items[i]].logo);
        return back;
    }
    const std::vector<Category> &cats(Tab t) const {
        const Playlist &p = app.list;
        return t == Tab::Channels ? p.channelCats : t == Tab::Movies ? p.movieCats : p.seriesCats;
    }
    int catCount() const { return browsable(tab) ? (int)cats(tab).size() : 0; }
    const Category *curCat() const {
        if (!browsable(tab)) return nullptr;
        const auto &v = cats(tab); int c = catCur[(int)tab];
        return c >= 0 && c < (int)v.size() ? &v[c] : nullptr;
    }
    std::string catLabel(int i) const { const auto &v = cats(tab); return i >= 0 && i < (int)v.size() ? v[i].name : ""; }
    size_t catSize(int i) const { const auto &v = cats(tab); return i >= 0 && i < (int)v.size() ? v[i].size() : 0; }

    static std::string fmtTime(long long sec) {
        if (sec < 0) sec = 0;
        long long h = sec / 3600, m = (sec % 3600) / 60, s = sec % 60;
        char b[32];
        if (h > 0) snprintf(b, sizeof b, "%lld:%02lld:%02lld", h, m, s); else snprintf(b, sizeof b, "%lld:%02lld", m, s);
        return b;
    }
    // (Re)monta a categoria "Assistido recentemente" no topo de Filmes e de Series, com o historico do player.
    // Filme que nao esta na lista carregada (painel Xtream so baixa a categoria aberta) entra como item avulso, com a URL guardada.
    void refreshRecents() {
        std::vector<WatchRec> recs;
        app.pf.watchList(recs);
        Playlist &p = app.list;
        std::string sig;
        for (const auto &r : recs) { sig += r.id; sig += '|'; sig += std::to_string(r.pos); sig += ';'; }
        sig += std::to_string(p.movieCats.size()) + "," + std::to_string(p.seriesCats.size()) + "," + std::to_string(p.movies.size()) + "," + std::to_string(p.seriesTree.size());
        if (sig == recSig) return;
        auto drop = [&](std::vector<Category> &v, Tab t) { if (!v.empty() && v[0].recent) { v.erase(v.begin()); if (catCur[(int)t] > 0) catCur[(int)t]--; } };
        auto put = [&](std::vector<Category> &v, Tab t, Category &&c) { v.insert(v.begin(), std::move(c)); if (catCur[(int)t] > 0) catCur[(int)t]++; };
        drop(p.movieCats, Tab::Movies); drop(p.seriesCats, Tab::Series);
        recMovies.clear(); recSeries.clear();
        Category cm, cs;
        cm.name = cs.name = "Assistido recentemente"; cm.recent = cs.recent = true;
        const bool hasMv = !p.movieCats.empty(), hasSr = !p.seriesCats.empty();     // sem lista carregada: nada a mostrar
        for (const auto &r : recs) {
            if (r.id.empty()) continue;
            if (!r.isEpisode) {
                if (!hasMv || cm.items.size() >= 30) continue;
                uint32_t idx = (uint32_t)p.movies.size();
                for (size_t i = 0; i < p.movies.size(); i++) if (p.movies[i].url == r.id) { idx = (uint32_t)i; break; }
                if (idx == (uint32_t)p.movies.size()) { Entry e; e.kind = Kind::Movie; e.name = r.title; e.url = r.id; e.logo = r.logo; p.movies.push_back(std::move(e)); }
                cm.items.push_back(idx); recMovies.push_back(r);
            } else if (hasSr && !r.series.empty() && !recSeries.count(r.series) && cs.series.size() < 30) {
                cs.series.push_back(r.series); recSeries[r.series] = r;
            }
        }
        if (!cm.items.empty()) put(p.movieCats, Tab::Movies, std::move(cm));
        if (!cs.series.empty()) put(p.seriesCats, Tab::Series, std::move(cs));
        recSig = sig;
        lastBatchKey.clear();
    }
    // Poster de "Assistido recentemente": faixa com o ponto onde parou + barra de progresso.
    void drawRecentBadge(Renderer &r, int px, int py, int pw, int ph, int idx) const {
        const Category *c = curCat();
        if (!c || !c->recent) return;
        const WatchRec *w = nullptr;
        std::string txt;
        if (tab == Tab::Movies) { if (idx >= 0 && idx < (int)recMovies.size()) w = &recMovies[idx]; }
        else if (tab == Tab::Series && idx >= 0 && idx < (int)c->series.size()) { auto it = recSeries.find(c->series[idx]); if (it != recSeries.end()) w = &it->second; }
        if (!w) return;
        txt = (w->isEpisode ? "T" + std::to_string(w->season < 1 ? 1 : w->season) + " E" + std::to_string(w->episode) + " " : std::string()) + fmtTime(w->pos);
        r.fillRect(px, py + ph - 40, pw, 40, 0xCC000000);
        uiText(r, px + 8, py + ph - 36, uiFit(r, txt, 17, pw - 16), theme::TEXT, 17, true);
        uiText(r, px + 8, py + ph - 20, uiFit(r, "parou aqui", 14, pw - 16), theme::SOFT, 14);
        r.fillRect(px, py + ph - 6, pw, 6, 0x88000000);
        if (w->dur > 0) { long long f = w->pos * pw / w->dur; if (f < 3) f = 3; if (f > pw) f = pw; r.fillRect(px, py + ph - 6, (int)f, 6, theme::GREEN); }
    }


    static bool nameMatch(const std::string &name, const std::string &q) {
        if (q.empty()) return true;
        auto low = [](unsigned char c) -> char {
            return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : (char)c;
        };
        if (q.size() > name.size()) return false;
        for (size_t i = 0; i + q.size() <= name.size(); i++) {
            bool ok = true;
            for (size_t j = 0; j < q.size(); j++)
                if (low((unsigned char)name[i + j]) != low((unsigned char)q[j])) { ok = false; break; }
            if (ok) return true;
        }
        return false;
    }
    bool searching() const { return !searchQ.empty() && browsable(tab); }
    std::string seriesNameAt(uint32_t flatIdx) const {
        uint32_t idx = 0;
        if (app.list.xtream) {                              // painel: busca nas series das categorias ja abertas
            for (const auto &kv : app.list.seriesInfo) { if (idx == flatIdx) return kv.first; idx++; }
            return "";
        }
        for (const auto &kv : app.list.seriesTree) {
            if (idx == flatIdx) return kv.first;
            idx++;
        }
        return "";
    }
    void clearSearch() {
        searchQ.clear(); searchHits.clear();
        int t = (int)tab; cursor[t] = scroll[t] = 0;
    }
    void rebuildSearch() {
        searchHits.clear();
        if (searchQ.empty()) return;
        const Playlist &p = app.list;
        if (tab == Tab::Movies) {
            for (uint32_t i = 0; i < (uint32_t)p.movies.size(); i++)
                if (nameMatch(p.movies[i].name, searchQ)) searchHits.push_back(i);
            // prioriza dublado / portugues e URL com extensao de video
            std::sort(searchHits.begin(), searchHits.end(), [&](uint32_t a, uint32_t b) {
                auto score = [&](uint32_t i) {
                    const Entry &e = p.movies[i];
                    int s = 0;
                    std::string n = e.name; for (char &c : n) c = (char)tolower((unsigned char)c);
                    if (n.find("dublado") != std::string::npos || n.find("portug") != std::string::npos ||
                        n.find("pt-br") != std::string::npos || n.find("ptbr") != std::string::npos) s += 5;
                    if (n.find("legendado") != std::string::npos) s += 1;
                    if (n.find("english") != std::string::npos || n.find("[en]") != std::string::npos) s -= 3;
                    std::string u = e.url; for (char &c : u) c = (char)tolower((unsigned char)c);
                    if (u.find(".mp4") != std::string::npos || u.find(".mkv") != std::string::npos) s += 2;
                    if (e.url.empty()) s -= 10;
                    return s;
                };
                int sa = score(a), sb = score(b);
                if (sa != sb) return sa > sb;
                return p.movies[a].name < p.movies[b].name;
            });
        } else if (tab == Tab::Channels) {
            for (uint32_t i = 0; i < (uint32_t)p.channels.size(); i++)
                if (nameMatch(p.channels[i].name, searchQ)) searchHits.push_back(i);
        } else if (tab == Tab::Series) {
            uint32_t idx = 0;
            if (p.xtream) { for (const auto &kv : p.seriesInfo) { if (nameMatch(kv.first, searchQ)) searchHits.push_back(idx); idx++; } }
            else for (const auto &kv : p.seriesTree) {
                if (nameMatch(kv.first, searchQ)) searchHits.push_back(idx);
                idx++;
            }
        }
        level = 0; inItems = true;
        int t = (int)tab; cursor[t] = scroll[t] = 0;
    }
    void startSearch() {
        textKind = 3;                                  // funciona de qualquer tela: no Inicio/Kick procura em Filmes, Series e Canais
        app.pf.requestText(searchQ.empty() ? "Buscar..." : searchQ);
    }

    // Itens da direita (da categoria escolhida), sem copiar a lista inteira.
    int itemCount() const {
        const Playlist &p = app.list;
        if (tab == Tab::Kick) return (int)kickActions().size();
        if (searching()) return (int)searchHits.size();
        const Category *c = curCat();
        if (!c) return 0;
        if (tab != Tab::Series) return (int)c->items.size();
        if (level == 0) return (int)c->series.size();
        auto it = p.seriesTree.find(curSeries);
        if (it == p.seriesTree.end()) return 0;
        if (level == 1) return (int)it->second.size();
        auto st = it->second.find(curSeason);
        return st == it->second.end() ? 0 : (int)st->second.size();
    }
    std::string itemLabel(int i) const {
        const Playlist &p = app.list;
        if (i < 0 || i >= itemCount()) return "";
        if (tab == Tab::Kick) return kickLabel(kickActions()[i]);
        if (searching()) {
            uint32_t hi = searchHits[i];
            if (tab == Tab::Movies && hi < p.movies.size()) return p.movies[hi].name;
            if (tab == Tab::Channels && hi < p.channels.size()) return p.channels[hi].name;
            if (tab == Tab::Series) return seriesNameAt(hi);
            return "";
        }
        const Category *c = curCat();
        if (tab == Tab::Channels) return p.channels[c->items[i]].name;
        if (tab == Tab::Movies) return p.movies[c->items[i]].name;
        if (level == 0) return c->series[i];
        auto &seasons = p.seriesTree.find(curSeries)->second;
        if (level == 1) { auto it = seasons.begin(); std::advance(it, i); int sn = it->first; return "Temporada " + std::to_string(sn < 1 ? 1 : sn); }
        auto eps = sortedEps(seasons.find(curSeason)->second);
        if (i < 0 || i >= (int)eps.size()) return "";
        const Entry &e = eps[i];
        return e.episode ? "Ep " + std::to_string(e.episode) + " - " + e.name : e.name;
    }
    std::vector<std::string> labels() const {         // so para testes/compatibilidade (copia tudo)
        std::vector<std::string> v;
        for (int i = 0, n = itemCount(); i < n; i++) v.push_back(itemLabel(i));
        return v;
    }

    // texto confirmado no teclado
    void onText(const std::string &raw) {
        int kind = textKind; textKind = 0;
        if (kind == 4) {                                   // usuario: so guarda (a verificacao vem no botao Entrar)
            app.loginG.setLogin(raw);
            app.loginG.saveToDisk(app.pf);
            screen = Screen::Login;
            if (app.loginG.hasSavedLogin() && loginPass.empty()) loginFocus = 1;
            return;
        }
        if (kind == 5) {                                   // senha: so na memoria
            loginPass = raw;
            if (loginPass.size() > 64) loginPass.resize(64);
            screen = Screen::Login;
            if (!loginPass.empty()) loginFocus = 3;
            return;
        }
        if (kind == 2) {
            const bool adding = addingList; addingList = false;
            if (adding && raw.find_first_not_of(" \t\r\n") == std::string::npos) return;     // adicionar sem digitar nada: ignora
            setM3U(raw); return;
        }
        if (kind == 3) {
            size_t a = raw.find_first_not_of(" \t\r\n");
            size_t b = raw.find_last_not_of(" \t\r\n");
            searchQ = a == std::string::npos ? "" : raw.substr(a, b - a + 1);
            if (searchQ.empty()) { clearSearch(); app.say("Busca limpa"); return; }
            searchEverywhere();
            return;
        }
        kickLast = kickSlug(raw);
        if (kickLast.empty() && !raw.empty()) { app.say("@ invalido"); return; }
        if (!kickLast.empty()) kickWatch(kickLast);
    }
    // Conta os resultados em Filmes, Series e Canais; fica na aba atual se ela tem resultado (ou se ja estava numa lista), senao vai para a que tem mais.
    void searchEverywhere() {
        static const Tab ts[3] = {Tab::Movies, Tab::Series, Tab::Channels};
        static const char *nm[3] = {"Filmes", "Séries", "Canais"};
        size_t cnt[3] = {0, 0, 0};
        Tab keep = tab;
        for (int i = 0; i < 3; i++) { tab = ts[i]; rebuildSearch(); cnt[i] = searchHits.size(); }
        int best = -1, cur = -1;
        for (int i = 0; i < 3; i++) { if (ts[i] == keep) cur = i; if (cnt[i] > 0 && (best < 0 || cnt[i] > cnt[best])) best = i; }
        int pick = (screen == Screen::List && cur >= 0) ? cur : (best >= 0 ? best : (cur >= 0 ? cur : 0));
        tab = ts[pick]; screen = Screen::List; rebuildSearch();
        std::string m = "Busca \"" + searchQ + "\": ";
        for (int i = 0; i < 3; i++) m += std::string(i ? ", " : "") + nm[i] + " " + std::to_string(cnt[i]);
        if (cnt[0] + cnt[1] + cnt[2] > 0) m += "  (L1/R1 troca de aba)";
        else if (app.lazyBrowse()) m += "  (so nas categorias ja abertas)";
        app.say(m);
    }
    // L1/R1 durante uma busca: muda de aba (Filmes/Series/Canais) mantendo o texto buscado
    void switchTabKeepSearch(int dir) {
        static const Tab ts[3] = {Tab::Movies, Tab::Series, Tab::Channels};
        int cur = 0; for (int i = 0; i < 3; i++) if (ts[i] == tab) cur = i;
        tab = ts[(cur + (dir > 0 ? 1 : 2)) % 3];
        rebuildSearch();
        app.say(std::to_string(searchHits.size()) + " resultado(s) para \"" + searchQ + "\"");
    }
    std::string textInitial() const {
        if (textKind == 2) return std::string();                           // o endereco da lista nunca volta para a tela (so "Lista IPTV N")
        if (textKind == 3) return searchQ;
        if (textKind == 4) return app.loginG.currentLogin();
        if (textKind == 5) return std::string();                           // a senha nunca volta para a tela do teclado
        return kickLast;
    }

    void setM3U(std::string url) {
        size_t a = url.find_first_not_of(" \t\r\n"), b = url.find_last_not_of(" \t\r\n");
        url = a == std::string::npos ? "" : url.substr(a, b - a + 1);
        if (url.empty()) {                       // campo vazio = remover a lista
            if (!m3uUrl.empty()) dropSavedList(m3uUrl);
            m3uUrl.clear(); app.list = Playlist(); app.clearXtream(); app.pf.saveSetting("m3u", ""); app.pf.cacheClear();
            resetBrowse();
            app.say("Lista M3U removida");
            return;
        }
        {   // atalho: "servidor usuario senha" (separados por espaco ou |) vira o link M3U do painel Xtream
            std::vector<std::string> tk; std::string cur;
            for (char c : url) { if (c == ' ' || c == '|' || c == '\t') { if (!cur.empty()) { tk.push_back(cur); cur.clear(); } } else cur += c; }
            if (!cur.empty()) tk.push_back(cur);
            if (tk.size() == 3 && url.find("get.php") == std::string::npos) {
                std::string host = tk[0];
                if (host.compare(0, 7, "http://") != 0 && host.compare(0, 8, "https://") != 0) host = "http://" + host;
                while (!host.empty() && host.back() == '/') host.pop_back();
                url = host + "/get.php?username=" + tk[1] + "&password=" + tk[2] + "&type=m3u_plus&output=ts";
            }
        }
        if (url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) url = "http://" + url;
        // A lista digitada fica SALVA antes de baixar: se o download falhar (rede, servidor lento), ela continua na lista de escolha
        // e o usuario so precisa recarregar, em vez de digitar tudo de novo.
        m3uUrl = url; app.pf.saveSetting("m3u", url); addSavedList(url);
        if (app.loadM3U(url)) {
            resetBrowse();
        } else {
            app.say("Lista salva, mas nao carregou agora - escolha-a em Fonte para tentar de novo");
        }
    }

    // Todas as capas de filmes, series e canais (categoria por categoria). Chamar de novo enquanto baixa = cancela.
    void bulkCovers() {
        if (coverBulkActive && coverBulkActive()) { if (coverBulkStop) coverBulkStop(); app.say("Download de capas cancelado (as ja baixadas ficam salvas)"); return; }
        if (!coverBulk) return;
        const Playlist &p = app.list;
        std::vector<std::string> all;
        for (const auto &c : p.movieCats) for (uint32_t i : c.items) all.push_back(p.movies[i].logo);
        for (const auto &c : p.seriesCats) for (const auto &n : c.series) all.push_back(seriesLogo(n));
        for (const auto &c : p.channelCats) for (uint32_t i : c.items) all.push_back(p.channels[i].logo);
        if (all.empty()) { app.say("Carregue uma lista M3U primeiro"); return; }
        size_t n = all.size();
        coverBulk(std::move(all));
        app.say("Baixando capas de todas as categorias (" + std::to_string(n) + " itens)...  TRIANGULO cancela");
    }

    // categoria de um filme / serie (quando aberto pela busca)
    std::string movieCategoryOf(uint32_t idx) const {
        for (const auto &c : app.list.movieCats) { if (c.recent) continue; for (uint32_t i : c.items) if (i == idx) return c.name; }
        return "";
    }
    std::string seriesCategoryOf(const std::string &name) const {
        for (const auto &c : app.list.seriesCats) { if (c.recent) continue; for (const auto &n : c.series) if (n == name) return c.name; }
        return "";
    }

    void handle(Input in) { handleImpl(in); }
    void handleImpl(Input in) {
        // Login proprio: sem liberacao so permite a tela de login (e o teclado).
        if (!loginUnlocked()) {
            screen = Screen::Login;
            donateSplash = false;
            if (app.loginG.isChecking()) return;
            switch (in) {
            case Input::Up:    loginFocus = loginFocus == 3 ? 1 : (loginFocus == 2 ? 0 : (loginFocus > 0 ? loginFocus - 1 : 0)); break;
            case Input::Down:  loginFocus = loginFocus == 0 ? 1 : 3; break;
            case Input::Right: if (loginFocus == 1) loginFocus = 2; break;
            case Input::Left:  if (loginFocus == 2) loginFocus = 1; break;
            case Input::Extra: loginShow = !loginShow; break;                   // triangulo: mostrar/ocultar a senha
            case Input::Confirm:
                if (loginFocus == 0) requestAppLogin();
                else if (loginFocus == 1) requestAppPassword();
                else if (loginFocus == 2) loginShow = !loginShow;
                else submitLoginForm();
                break;
            default: break;
            }
            return;
        }
        if (donateSplash) { if (in == Input::Back || in == Input::Confirm) donateSplash = false; return; }      // aviso de doacao (popup): X ou O fecha; o resto espera
        if (in == Input::Fav) { if (screen == Screen::Kick) kickToggleFav(); else if (screen == Screen::Source) sourceRemove(); else if (screen == Screen::List) recentRemove(); return; }
        if (screen == Screen::Detail) { handleDetail(in); return; }
        if (screen == Screen::Donate) { if (in == Input::Back || in == Input::Confirm) screen = Screen::Home; return; }
        if (screen == Screen::Source) { handleSource(in); return; }
        if (in == Input::Extra) { startSearch(); return; }
        if (screen == Screen::Help) {
            if (in == Input::Back || in == Input::Confirm) { screen = Screen::Home; return; }
            if (in == Input::Up) helpScroll = std::max(0, helpScroll - 1);
            if (in == Input::Down) helpScroll = std::min(12, helpScroll + 1);
            return;
        }
        if (screen == Screen::Home) { handleHome(in); return; }
        int t = (int)tab;
        switch (in) {
        case Input::PrevTab: if (searching()) { switchTabKeepSearch(-1); return; } openTab(cycleTab(tab, -1)); return;
        case Input::NextTab: if (searching()) { switchTabKeepSearch(1); return; } openTab(cycleTab(tab, 1)); return;
        default: break;
        }
        if (screen == Screen::Kick && tab == Tab::Kick) { handleKick(in); return; }
        if (!browsable(tab)) { handleItems(in); return; }
        if (searching()) { inItems = true; handleItems(in); return; }
        if (inItems) {
            if (in == Input::Left && !(gridMode() && cursor[t] % kCols != 0)) { goBack(); return; }   // 1a coluna: volta para as categorias (ou um nivel acima em Series)
            handleItems(in); return;
        }
        // ---- foco na barra de categorias ----
        int n = catCount(), before = catCur[t];
        switch (in) {
        case Input::Up: catCur[t] = std::max(0, catCur[t] - 1); break;
        case Input::Down: catCur[t] = std::min(std::max(0, n - 1), catCur[t] + 1); break;
        case Input::PageUp: catCur[t] = std::max(0, catCur[t] - kRows); break;
        case Input::PageDown: catCur[t] = std::min(std::max(0, n - 1), catCur[t] + kRows); break;
        case Input::Right: case Input::Confirm:
            if (curCat() && curCat()->unloaded()) {                       // painel Xtream: baixa so os itens desta categoria
                if (!app.ensureCategory(tab, catCur[t])) return;
                cursor[t] = scroll[t] = 0;
            }
            if (itemCount() > 0) inItems = true;
            return;
        case Input::Back: screen = Screen::Home; return;
        default: return;
        }
        if (catCur[t] != before) { cursor[t] = scroll[t] = 0; level = 0; wantAutoOpen(); }   // outra categoria: itens desde o comeco
        if (catCur[t] < catScroll[t]) catScroll[t] = catCur[t];
        if (catCur[t] >= catScroll[t] + kRows) catScroll[t] = catCur[t] - kRows + 1;
    }

    // Painel Xtream: a categoria sob o cursor abre sozinha depois que o cursor para nela (~0,3 s), sem apertar X.
    // Chamar uma vez por quadro (laco principal). true = carregou algo: redesenhar.
    bool autoOpenTick() {
        if (!autoWant) return false;
        if (screen != Screen::List || inItems || searching() || !browsable(tab) || !app.lazyBrowse()) { autoWant = false; return false; }
        if (++autoFrames < 18) return false;
        autoWant = false;
        const Category *c = curCat();
        if (!c || !c->unloaded()) return false;
        int t = (int)tab;
        app.ensureCategory(tab, catCur[t]);
        cursor[t] = scroll[t] = 0;
        return true;
    }

    // ---------- Desenho ----------
    std::function<void(const char *)> dbg;         // diagnostico: o PS4 grava cada etapa do 1o desenho (para achar onde cai)

    void render(Renderer &r) {
        if (dbg) dbg("ui-render-ini");
        backgroundCovers();
        if (dbg) dbg("ui-capas-ok");
        uiHeader(r, timeText, dateText);
        // Chip da fonte ativa (sempre visivel): IPTV
        {
            using namespace theme;
            const char *lab = "IPTV";
            const int fs = 18;
            const int tw = sansWidth(lab, fs, SansBold);
            const int pw = tw + 28, ph = 30;
            const int px = 73 + uiLogoWidth(69) + 28, py = 58;
            r.roundRect(px, py, pw, ph, 14, 0xFF0A2A14);
            r.roundRect(px, py, 6, ph, 3, GREEN);
            sansDraw(r, px + 16, py + 6, lab, GREEN, fs, SansBold);
        }
        drawAmbient(r);                                     // particulas e brilho dos riscos de neon (atras do conteudo)
        if (dbg) dbg("ui-header-ok");
        if (screen == Screen::Login) { renderLogin(r); if (dbg) dbg("ui-login-ok"); return; }
        if (screen == Screen::Home) renderHome(r);          // o Inicio anima a propria entrada, bloco por bloco
        else {
            const float age = (float)(animT - fadeAt), e = fxTrans() ? uiEaseOut(age / 0.34f) : 1.f;
            auto body = [&](Renderer &q) {
                if (screen == Screen::Help) renderHelp(q); else if (screen == Screen::Donate) renderDonate(q); else if (screen == Screen::Source) renderSource(q);
                else if (screen == Screen::Detail) renderDetail(q); else renderList(q);
            };
            if (e < 1.f) { UiFx fx(r, (int)((1.f - e) * 56.f * (float)trDir), 0, e); body(fx); }     // desliza e aparece
            else body(r);
        }
        if (dbg) dbg("ui-corpo-ok");
        if (screen != Screen::Detail) renderFooter(r);      // a pagina de detalhes desenha o proprio rodape
        if (dbg) dbg("ui-rodape-ok");
        if (donateSplash) renderDonatePopup(r);
    }
    // Popup de doacao na abertura: escurece a tela e mostra um cartao com o QR Code (X vermelho fecha)
    void renderDonatePopup(Renderer &r) {
        using namespace theme;
        const int W = r.width(), H = r.height();
        r.fillRect(0, 0, W, H, 0xD8000000);
        const int cw = 1180, ch = 600, cx = (W - cw) / 2, cy = (H - ch) / 2;
        uiGlow(r, cx, cy, cw, ch, 30, GREEN, 18, pk(90), false);
        r.roundRect(cx, cy, cw, ch, 30, 0xFF121212);
        QrCode q;
        const bool ok = qrEncode(donateUrl, q);
        const int quiet = 4, box = 440, bx = cx + 60, by = cy + (ch - box) / 2;
        r.roundRect(bx, by, box, box, 22, 0xFFFFFFFF);
        if (ok) {
            const int scale = box / (q.size + 2 * quiet);
            const int qs = scale * q.size, ox = bx + (box - qs) / 2, oy = by + (box - qs) / 2;
            for (int y = 0; y < q.size; y++)
                for (int x = 0; x < q.size;) {
                    if (!q.dark(x, y)) { x++; continue; }
                    int e = x; while (e < q.size && q.dark(e, y)) e++;
                    r.fillRect(ox + x * scale, oy + y * scale, (e - x) * scale, scale, 0xFF000000);
                    x = e;
                }
        } else uiCenterHeavy(r, bx + box / 2, by + box / 2 - 16, "QR indisponivel", 0xFF000000, 28);
        const int tx = bx + box + 60;
        uiHeavy(r, tx, cy + 120, "Faça uma doação!", GREEN, 44);
        uiText(r, tx, cy + 190, "Fazer tudo sozinho dá muito trabalho.", TEXT, 26);
        uiText(r, tx, cy + 232, "Sua doação ajuda no desenvolvimento do app.", TEXT, 26);
        uiText(r, tx, cy + 274, "Aponte a câmera do celular para o QR Code. Obrigado!", SOFT, 22);
        uiHeavy(r, tx, cy + ch - 110, "Aperte X ou O para fechar", 0xFFFFFFFF, 28);
        uiText(r, tx, cy + 340, uiFit(r, donateUrl, 24, cx + cw - 40 - tx), GREEN, 24, true);
        const int bw = 120, bh = 56, bx2 = cx + cw - 30 - bw, by2 = cy + 28;      // botao vermelho com X
        r.roundRect(bx2, by2, bw, bh, 16, RED);
        for (int k = -11; k <= 11; k++) { r.fillRect(bx2 + 34 + k, by2 + bh / 2 + k - 2, 5, 5, 0xFFFFFFFF); r.fillRect(bx2 + 34 + k, by2 + bh / 2 - k - 2, 5, 5, 0xFFFFFFFF); }
        uiHeavy(r, bx2 + 56, by2 + 10, "Fechar", 0xFFFFFFFF, 26);
    }

private:

    bool autoWant = false; int autoFrames = 0;
    void wantAutoOpen() { autoFrames = 0; autoWant = app.lazyBrowse() && browsable(tab) && curCat() && curCat()->unloaded(); }
    void openTab(Tab t) { tab = t; screen = t == Tab::Kick ? Screen::Kick : Screen::List; level = 0; inItems = false; searchQ.clear(); searchHits.clear(); if (t == Tab::Movies || t == Tab::Series) refreshRecents(); wantAutoOpen(); if (t == Tab::Kick) kickEnter(); }
    void resetBrowse() {
        for (int i = 0; i < 4; i++) cursor[i] = scroll[i] = catCur[i] = catScroll[i] = 0;
        level = 0; inItems = false;
    }
    // O (ou seta esquerda): Series sobe um nivel; depois os itens voltam para as categorias; nas categorias volta ao inicio.
    void goBack() {
        int t = (int)tab;
        if (searching()) { clearSearch(); app.say("Busca limpa"); return; }
        if (screen == Screen::Kick && kickView != 0) { kickView = 0; kickList.clear(); cursor[t] = scroll[t] = 0; return; }   // de uma lista volta ao menu da Kick
        if (screen == Screen::Kick || !browsable(tab)) { screen = Screen::Home; return; }
        if (!inItems) { screen = Screen::Home; return; }
        if (tab == Tab::Series && level > 0) { level--; cursor[t] = 0; scroll[t] = 0; }
        else inItems = false;
    }
    void handleItems(Input in) {
        int t = (int)tab, n = itemCount();
        if (gridMode()) {                                  // grade de posters: setas andam de 1 em 1 (esq/dir) e de linha em linha (cima/baixo)
            int cur = cursor[t];
            switch (in) {
            case Input::Up: if (cur >= kCols) cur -= kCols; break;
            case Input::Down: if (cur + kCols < n) cur += kCols; else if (cur / kCols < (n - 1) / kCols) cur = n - 1; break;
            case Input::Left: if (cur % kCols > 0) cur--; break;
            case Input::Right: if (cur + 1 < n && cur % kCols < kCols - 1) cur++; break;
            case Input::PageUp: cur = std::max(0, cur - kCols * kGridRows); break;
            case Input::PageDown: cur = std::min(std::max(0, n - 1), cur + kCols * kGridRows); break;
            case Input::Back: goBack(); return;
            case Input::Confirm: confirm(n); return;
            default: return;
            }
            cursor[t] = cur;
            int row = cur / kCols;
            if (row < scroll[t]) scroll[t] = row;
            if (row >= scroll[t] + kGridRows) scroll[t] = row - kGridRows + 1;
            return;
        }
        switch (in) {
        case Input::Up: cursor[t] = std::max(0, cursor[t] - 1); break;
        case Input::Down: cursor[t] = std::min(std::max(0, n - 1), cursor[t] + 1); break;
        case Input::PageUp: cursor[t] = std::max(0, cursor[t] - kRows); break;
        case Input::PageDown: cursor[t] = std::min(std::max(0, n - 1), cursor[t] + kRows); break;
        case Input::Left: case Input::Right: return;
        case Input::Back: goBack(); return;
        case Input::Confirm: confirm(n); return;
        default: return;
        }
        if (cursor[t] < scroll[t]) scroll[t] = cursor[t];
        if (cursor[t] >= scroll[t] + kRows) scroll[t] = cursor[t] - kRows + 1;
    }
public:
    void requestM3U() { textKind = 2; app.pf.requestText("Endereço da lista M3U"); }
    void requestAppLogin() {
        textKind = 4;
        app.pf.requestText("Usuario do app");
    }
    void requestAppPassword() {
        textKind = 5;
        app.pf.requestText("Senha do app");
    }
    // Botao Entrar: exige usuario e senha. (Por enquanto a verificacao no servidor usa so o usuario: status_login nao mudou.)
    void submitLoginForm() {
        if (app.loginG.currentLogin().empty()) { app.say("Digite o usuario"); loginFocus = 0; return; }
        if (loginPass.empty()) { app.say("Digite a senha"); loginFocus = 1; return; }
        app.loginG.setPass(loginPass);                                   // so na memoria; vai no POST (campo "s")
        submitAppLogin(app.loginG.currentLogin());
    }
    bool loginUnlocked() const { return app.loginG.isOpen(); }
    void enforceLoginGate() {
        if (loginUnlocked()) {
            if (screen == Screen::Login) screen = Screen::Home;
            return;
        }
        screen = Screen::Login;
        donateSplash = false;
    }
    void submitAppLogin(const std::string &raw) {
        app.loginG.setLogin(raw);
        app.loginG.saveToDisk(app.pf);
        if (!app.loginG.hasSavedLogin()) {
            app.say("Digite um login valido");
            return;
        }
        app.say("Verificando login...");
        app.loginG.startCheck(app.pf, false, {});
    }
private:
    // Botao ATUALIZAR: baixa a lista de novo (painel Xtream: reconecta e atualiza as categorias).
    void requestReload() {
        if (m3uUrl.empty()) { app.say("Nenhuma lista configurada neste app"); return; }
        if (isFileList(m3uUrl)) { loadFileList(m3uUrl); return; }
        // Flag obrigatorio (test_ui): a plataforma ve reloadRequested e chama startBackgroundReload.
        reloadRequested = true;
        app.invalidateItemsCache();             // ATUALIZAR: a copia local do catalogo vale so ate aqui (baixa tudo de novo e grava outra)
        heroLocked_ = false; heroSig.clear();
        heroPool_.clear(); heroPend_.clear(); heroShown_.clear(); heroIdxN_ = 0; heroMatchT_ = -10;
        app.say("Atualizando lista em segundo plano...");
    }

    void handleHome(Input in) {
        switch (in) {
        case Input::Up: homeRow = std::max(0, homeRow - 1); break;
        case Input::Down: homeRow = std::min(3, homeRow + 1); break;
        case Input::Left:
            if (homeRow == 0) heroMove(-1);
            else if (homeRow == 1) homeCol = std::max(0, homeCol - 1);
            else if (homeRow == 3) homeCol3 = 0;
            break;
        case Input::Right:
            if (homeRow == 0) heroMove(1);
            else if (homeRow == 1) homeCol = std::min(3, homeCol + 1);
            else if (homeRow == 3 && hasDonate()) homeCol3 = 1;
            break;
        case Input::PrevTab: if (homeRow == 0) heroMove(-1); else if (homeRow == 1) homeCol = std::max(0, homeCol - 1); break;
        case Input::NextTab: if (homeRow == 0) heroMove(1); else if (homeRow == 1) homeCol = std::min(3, homeCol + 1); break;
        case Input::Confirm:
            if (homeRow == 0) heroOpen();
            else if (homeRow == 1) openTab(tileTab(homeCol));
            else if (homeRow == 2) { scanFtpLists(false); screen = Screen::Source; srcCur = 1; srcScroll = 0; addingList = false; }
            else if (homeCol3 == 1 && hasDonate()) screen = Screen::Donate;
            else { screen = Screen::Help; helpScroll = 0; }
            break;
        default: break;
        }
        if (homeRow != 3 || !hasDonate()) homeCol3 = 0;
    }

    // ---------- Tela "Fontes": somente Lista IPTV / painel Xtream  ----------
    struct SrcRow { int kind; int idx; std::string a, b; };   // kind: 0 titulo | 2 lista | 3 adicionar lista | 4 atualizar
    std::vector<SrcRow> srcRows() const {
        std::vector<SrcRow> v;
        v.push_back({0, 0, "LISTAS IPTV / PAINEL XTREAM", ""});
        if (listLocked()) v.push_back({4, 0, "Lista do app (fixa)", "Atualizar"});
        else {
            for (size_t i = 0; i < m3uLists.size(); i++) v.push_back({2, (int)i, "Lista IPTV " + std::to_string(i + 1), m3uLists[i] == m3uUrl ? "ativa" : ""});   // so o numero: o endereco (usuario/senha) fica salvo mas nunca aparece
            v.push_back({3, 0, "+  Adicionar lista IPTV", ""});
            v.push_back({0, 0, "Por FTP: /data/kickiptv_listas/lista1.txt (link) ou lista1.m3u (arquivo)", ""});
            if (!m3uUrl.empty()) v.push_back({4, 0, "Atualizar a lista ativa", ""});
        }
        return v;
    }
    static constexpr int kSrcVisible = 10;
    void srcMove(int d) {
        auto rows = srcRows(); int n = (int)rows.size();
        int i = std::max(0, std::min(n - 1, srcCur));
        for (int k = 0; k < n; k++) { int j = i + d; if (j < 0 || j >= n) break; i = j; if (rows[j].kind != 0) { srcCur = j; break; } }
        int top = srcCur; while (top > 0 && rows[top - 1].kind == 0) top--;      // o titulo da secao fica junto
        if (top < srcScroll) srcScroll = top;
        if (srcCur >= srcScroll + kSrcVisible) srcScroll = srcCur - kSrcVisible + 1;
    }
    void handleSource(Input in) {
        if (textKind == 0) addingList = false;
        scanFtpLists(false);                                     // lista nova colocada por FTP aparece sem reabrir o app
        auto rows = srcRows();
        if (srcCur < 0 || srcCur >= (int)rows.size() || rows[srcCur].kind == 0) {
            srcCur = 0;
            for (int i = 0; i < (int)rows.size(); i++) if (rows[i].kind != 0) { srcCur = i; break; }
        }
        switch (in) {
        case Input::Back: screen = Screen::Home; return;
        case Input::Up: srcMove(-1); return;
        case Input::Down: srcMove(1); return;
        case Input::PageUp: for (int i = 0; i < 5; i++) srcMove(-1); return;
        case Input::PageDown: for (int i = 0; i < 5; i++) srcMove(1); return;
        case Input::Left: case Input::Right: return;  // sem troca de fonte (só IPTV)
        case Input::Confirm: break;
        default: return;
        }
        const SrcRow &r = rows[srcCur];
        switch (r.kind) {
        case 2:
            if (r.idx >= 0 && r.idx < (int)m3uLists.size()) {
                m3uUrl = m3uLists[r.idx]; app.pf.saveSetting("m3u", m3uUrl);
                app.say("Lista escolhida - carregando...");
                requestReload();
            }
            break;
        case 3: addingList = true; requestM3U(); break;
        case 4: requestReload(); break;
        default: break;
        }
    }
    void sourceRemove() {                                          // □ numa lista IPTV: remove
        auto rows = srcRows();
        if (srcCur < 0 || srcCur >= (int)rows.size()) return;
        const SrcRow &r = rows[srcCur];
        if (r.kind == 2 && r.idx >= 0 && r.idx < (int)m3uLists.size()) {
            const std::string u = m3uLists[r.idx];
            if (u == m3uUrl) setM3U(""); else { dropSavedList(u); app.say("Lista removida"); }
        } else return;
        auto n = srcRows(); if (srcCur >= (int)n.size()) srcCur = (int)n.size() - 1;
        if (srcCur < 0 || n[srcCur].kind == 0) srcMove(-1);
    }
    void renderSource(Renderer &r) {
        using namespace theme;
        const int W = r.width();
        uiKMark(r, 73, 146, 40, 41, GREEN);
        uiHeavy(r, 130, 152, "FONTES", TEXT, 36);
        uiText(r, 130, 196, "Escolha de onde vêm os filmes e séries e gerencie suas listas.", MUTED, 20);
        r.fillRect(73, 232, W - 146, 2, 0xFF1C1C1C);
        auto rows = srcRows();
        const int x = 73, w = W - 146, rh = 64, gap = 8;
        int y = 256;
        for (int i = srcScroll; i < (int)rows.size() && i < srcScroll + kSrcVisible + 1; i++) {
            const SrcRow &s = rows[i];
            if (s.kind == 0) { uiText(r, x + 6, y + 14, s.a, GREEN, 20, true); y += 44; continue; }
            const bool sel = i == srcCur;
            uiFrame(r, x, y, w, rh, 18, sel ? 4 : 2, sel ? GREEN : 0xFF2A2A2A, sel ? SEL : 0xFF0D0D0D);
            const bool addRow = s.kind == 3 || s.kind == 5;
            const int rightW = s.b.empty() ? 0 : r.textWidth(s.b, 22) + 40;
            const std::string label = uiFit(r, s.a, 24, w - 80 - rightW);
            uiText(r, x + 28, y + 17, label, addRow ? GREEN : TEXT, 24, s.kind == 1 || addRow);
            if (!s.b.empty()) uiText(r, x + w - 28 - (rightW - 40), y + 19, s.b, (s.b == "ativa" || s.kind == 1) ? GREEN : SOFT, 22, s.kind == 1);
            y += rh + gap;
        }
    }

    std::string noListMsg() const { return listLocked() ? "A lista ainda não carregou" : "Nenhuma lista M3U adicionada"; }
    std::string noListHint() const { return listLocked() ? "Volte ao início e abra FONTES para atualizar a lista" : "Volte ao início e abra FONTES para escolher ou adicionar a sua"; }
    std::string emptyMsg() const {
        const Category *c = curCat();
        return c && c->unloaded() ? "Aperte X para abrir a categoria" : "Nada por aqui ainda";
    }
    std::string listSummary() const {
        const Playlist &p = app.list;
        if (p.xtream) return "Painel IPTV  |  " + std::to_string(p.channelCats.size()) + " categorias de canais  |  " + std::to_string(p.movieCats.size()) + " de filmes  |  " + std::to_string(p.seriesCats.size()) + " de séries";
        if (p.channels.empty() && p.movies.empty() && p.seriesTree.empty()) {
            if (listLocked()) return "Lista ainda não carregada - aperte X para atualizar";
            return m3uUrl.empty() ? "Adicione sua lista de IPTV" : "Lista sem itens - X para trocar";
        }
        return std::to_string(p.channels.size()) + " canais  |  " + std::to_string(p.movies.size()) + " filmes  |  " + std::to_string(p.seriesTree.size()) + " séries";
    }


    // ---------- Tela "Comandos e ajuda": cartoes por assunto, cada botao do controle em um "chip" ----------
    struct HelpItem { std::vector<std::string> keys; const char *desc; };
    // chip de botao (retangulo arredondado com o nome); devolve a largura. △ e □ sao desenhados (a fonte nao tem esses caracteres)
    static int helpChip(Renderer &r, int x, int cy, const std::string &k) {
        using namespace theme;
        int w = (k == "△" || k == "□") ? 56 : r.textWidth(k, 20) + 30;
        if (w < 56) w = 56;
        r.roundRect(x, cy - 20, w, 40, 12, KEY);
        if (k == "△") uiGlyphTriangle(r, x + w / 2, cy, 20, TEXT);
        else if (k == "□") { r.roundRect(x + w / 2 - 10, cy - 10, 20, 20, 4, TEXT); r.roundRect(x + w / 2 - 7, cy - 7, 14, 14, 2, KEY); }
        else uiCenter(r, x + w / 2, cy, k, TEXT, 20, true);
        return w;
    }
    static std::vector<std::string> helpWrap(const Renderer &r, const std::string &t, int size, int maxW) {
        std::vector<std::string> out; std::string cur;
        size_t i = 0;
        while (i < t.size()) {
            size_t j = t.find(' ', i); if (j == std::string::npos) j = t.size();
            std::string w = t.substr(i, j - i);
            std::string tryS = cur.empty() ? w : cur + " " + w;
            if (!cur.empty() && r.textWidth(tryS, size) > maxW) { out.push_back(cur); cur = w; } else cur = tryS;
            i = j + 1;
        }
        if (!cur.empty()) out.push_back(cur);
        return out;
    }
    // uma linha: chips dos botoes a esquerda, explicacao (ate 2 linhas) a direita
    static void helpRow(Renderer &r, int x, int cy, int keyCol, int descW, const HelpItem &it) {
        using namespace theme;
        int kx = x;
        for (size_t k = 0; k < it.keys.size(); k++) {
            if (k) { uiText(r, kx + 4, cy - 12, "/", DIM, 22); kx += 22; }
            kx += helpChip(r, kx, cy, it.keys[k]);
        }
        auto ls = helpWrap(r, it.desc, 21, descW);
        if (ls.size() > 2) ls.resize(2);
        int ty = cy - (int)ls.size() * 13;
        for (size_t i = 0; i < ls.size(); i++) uiText(r, x + keyCol, ty + (int)i * 26, ls[i], SOFT, 21);
    }
    static void helpCard(Renderer &r, int x, int y, int w, int h, const char *title, const std::vector<HelpItem> &items, const char *note) {
        using namespace theme;
        uiFrame(r, x, y, w, h, 24, 2, CARD_LINE, CARD);
        r.roundRect(x + 30, y + 30, 6, 34, 3, GREEN);
        uiHeavy(r, x + 52, y + 30, title, TEXT, 28);
        const int keyCol = 196, descW = w - 30 - keyCol - 28;
        int cy = y + 118;
        for (const auto &it : items) { helpRow(r, x + 30, cy, keyCol, descW, it); cy += 76; }
        if (note && note[0]) {
            auto ls = helpWrap(r, note, 19, w - 60);
            if (ls.size() > 3) ls.resize(3);
            int ny = y + h - 26 - (int)ls.size() * 25;
            r.fillRect(x + 30, ny - 14, w - 60, 2, 0xFF242424);
            for (size_t i = 0; i < ls.size(); i++) uiText(r, x + 30, ny + (int)i * 25, ls[i], MUTED, 19);
        }
    }

    void renderHelp(Renderer &r) {
        using namespace theme;
        const int W = r.width(), H = r.height();
        uiBackground(r);
        uiKMark(r, 73, 52, 40, 41, GREEN);
        uiHeavy(r, 130, 58, "COMANDOS E AJUDA", TEXT, 36);
        uiText(r, 130, 104, "Todos os botões do app. Aperte O ou X para voltar.", MUTED, 20);
        r.fillRect(73, 142, W - 146, 2, 0xFF1C1C1C);

        const int gx = 73, gw = W - 146, gap = 24, cw = (gw - 2 * gap) / 3, cy0 = 168, ch = 560;
        helpCard(r, gx, cy0, cw, ch, "NO MENU", {
            {{"D-pad"}, "Navegar entre os itens"},
            {{"X"}, "Selecionar ou abrir"},
            {{"O"}, "Voltar"},
            {{"△"}, "Buscar filmes, séries e canais"},
            {{"L1", "R1"}, "Trocar de aba (ou de temporada numa série)"},
            {{"L2", "R2"}, "Subir / descer uma página da lista"},
        }, nullptr);
        helpCard(r, gx + cw + gap, cy0, cw, ch, "FILME E SÉRIE", {
            {{"OPTIONS"}, "Mostrar ou esconder a barra de tempo"},
            {{"□"}, "Ligar ou desligar o som"},
            {{"△"}, "Opções: proporção da tela, áudio e informações"},
            {{"O"}, "Sair e voltar ao menu"},
        }, "A barra de tempo aparece ao abrir, mostra o minuto atual e a duração, e some sozinha. Qualquer botão traz ela de volta.");
        helpCard(r, gx + 2 * (cw + gap), cy0, cw, ch, "AO VIVO: KICK E CANAIS", {
            {{"L1", "R1"}, "Canal anterior / próximo (nos canais)"},
            {{"OPTIONS"}, "Trocar a qualidade: Fluido, 720p ou 1080p"},
            {{"□"}, "Ligar ou desligar o som"},
            {{"△"}, "Opções: qualidade, proporção e áudio"},
            {{"O"}, "Sair da transmissão"},
        }, nullptr);

        // ---- teclado na tela ----
        {
            const int ky = cy0 + ch + 24, kh = 244;
            uiFrame(r, gx, ky, gw, kh, 24, 2, CARD_LINE, CARD);
            r.roundRect(gx + 30, ky + 30, 6, 34, 3, GREEN);
            uiHeavy(r, gx + 52, ky + 30, "TECLADO NA TELA", TEXT, 28);
            uiText(r, gx + 52 + r.textWidth("TECLADO NA TELA", 28) + 28, ky + 36, "usado para digitar @streamer, links e buscas", MUTED, 20);
            static const HelpItem ks[6] = {
                {{"X"}, "Digitar a tecla escolhida"},
                {{"□"}, "Apagar (segure para apagar rápido)"},
                {{"△"}, "Espaço"},
                {{"L1"}, "Letras maiúsculas"},
                {{"R1"}, "Confirmar o texto"},
                {{"O"}, "Cancelar e voltar"},
            };
            const int colW = (gw - 60) / 3;
            for (int i = 0; i < 6; i++) {
                int col = i % 3, row = i / 3;
                helpRow(r, gx + 30 + col * colW, ky + 118 + row * 72, 84, colW - 84 - 20, ks[i]);
            }
        }
    }

    // Inicio (homeview.hpp): carrossel, atalhos, lista e rodape de comandos/apoiar
    void renderHome(Renderer &r);
    void heroTick(double t);
    void heroMove(int d);
    void heroOpen();
    void heroRebuild();
    void heroMatch();
    void heroPrepare(bool swap);
    void heroOnLeaveHome();
    void heroOnEnterHome(double t);
    void drawAmbient(Renderer &r);
    void drawHeroCard(Renderer &r, int slide, int x, int y, int w, int h, float center, bool focus);
    void drawPeek(Renderer &r, int slide, int x, int y, int w, int h, float dimA, int dir);
    bool heroArt(Renderer &r, const std::string &imgUrl, int vw, int vh, int x, int y, int w, int h, int rt, int rb);
    void heroApplyInfo();
    void requestHomeCovers();
    static void heroChevron(Renderer &r, int cx, int cy, int dir, unsigned c);

    // Tela "Apoiar": QR Code do LivePix (ou da pagina de doacao) + explicacao
    void renderDonate(Renderer &r) {
        using namespace theme;
        const int W = r.width();
        uiKMark(r, 73, 146, 40, 41, GREEN);
        uiHeavy(r, 130, 152, "APOIE O KICK IPTV", TEXT, 36);
        r.fillRect(73, 196, W - 146, 2, 0xFF1C1C1C);
        QrCode q;
        const bool ok = qrEncode(donateUrl, q);
        const int quiet = 4, box = 640, bx = 150, by = 260;
        uiGlow(r, bx, by, box, box, 28, GREEN, 18, pk(110), false);
        r.roundRect(bx, by, box, box, 28, 0xFFFFFFFF);
        if (ok) {
            int scale = box / (q.size + 2 * quiet);                // 4 modulos de margem branca (leitores pedem isso)
            int qs = scale * q.size, ox = bx + (box - qs) / 2, oy = by + (box - qs) / 2;
            for (int y = 0; y < q.size; y++)
                for (int x = 0; x < q.size;) {                     // junta modulos escuros vizinhos: menos retangulos
                    if (!q.dark(x, y)) { x++; continue; }
                    int e = x; while (e < q.size && q.dark(e, y)) e++;
                    r.fillRect(ox + x * scale, oy + y * scale, (e - x) * scale, scale, 0xFF000000);
                    x = e;
                }
        } else uiCenterHeavy(r, bx + box / 2, by + box / 2 - 16, "QR indisponivel", 0xFF000000, 32);
        const int tx = 880;
        uiHeavy(r, tx, 268, "Gostou do app?", GREEN, 44);
        uiText(r, tx, 330, "Ajude a manter e melhorar o Kick IPTV.", TEXT, 28);
        uiText(r, tx, 372, "A contribuicao e opcional, mas ajuda muito. Obrigado!", SOFT, 24);
        static const char *steps[3] = {"1.  Abra a camera do celular", "2.  Aponte para o QR Code ao lado", "3.  Escolha o valor e pague com Pix"};
        for (int i = 0; i < 3; i++) {
            r.roundRect(tx, 450 + i * 74, 56, 56, 28, GREEN);
            uiCenterHeavy(r, tx + 28, 450 + i * 74 + 28, std::to_string(i + 1), BLACK, 28);
            uiText(r, tx + 82, 450 + i * 74 + 14, steps[i] + 4, TEXT, 26, true);
        }
        uiText(r, tx, 692, "Ou acesse:", MUTED, 22);
        uiText(r, tx, 726, uiFit(r, donateUrl, 28, W - tx - 100), GREEN, 28, true);
        if (!donatePix.empty()) {
            uiText(r, tx, 790, "Chave Pix:", MUTED, 22);
            uiText(r, tx, 824, uiFit(r, donatePix, 28, W - tx - 100), TEXT, 28, true);
        }
    }

    // Filmes / Series / Canais: barra de categorias (esquerda) + itens da categoria (direita)
    void renderBrowse(Renderer &r) {
        using namespace theme;
        const int W = r.width();
        int t = (int)tab, n = itemCount(), nc = catCount();
        const Category *cat = curCat();
        // titulo: FILMES > Comedia > ...
        std::vector<std::string> parts;
        parts.push_back(tab == Tab::Channels ? "CANAIS" : tab == Tab::Movies ? "FILMES" : "SÉRIES");
        if (searching()) parts.push_back("Busca: " + searchQ);
        else if (cat) parts.push_back(cat->name);
        if (tab == Tab::Series && inItems && level >= 1) parts.push_back(curSeries);
        if (tab == Tab::Series && inItems && level >= 2) parts.push_back("Temporada " + std::to_string(curSeason));
        uiKMark(r, 73, 146, 40, 41, GREEN);
        {
            int tx = 130, maxX = W - 360;
            for (size_t i = 0; i < parts.size(); i++) {
                bool last = i + 1 == parts.size();
                std::string seg = uiFit(r, parts[i], 36, std::max(80, (maxX - tx) / (int)(parts.size() - i)));
                uiHeavy(r, tx, 152, seg, last && parts.size() > 1 ? GREEN : TEXT, 36);
                tx += r.textWidth(seg, 36);
                if (!last) { uiText(r, tx + 16, 152, ">", MUTED, 36, true); tx += 16 + r.textWidth(">", 36) + 16; }
            }
        }
        r.fillRect(73, 196, W - 146, 2, 0xFF1C1C1C);
        { std::string c = std::to_string(n) + (n == 1 ? " item" : " itens");
          uiText(r, W - 73 - r.textWidth(c, 22), 158, c, MUTED, 22); }

        const int y0 = 218, rh = 64, pitch = 74;
        // ---- categorias ----
        const int cx = 73, cw = 430;
        for (int row = 0; row < kRows; row++) {
            int idx = catScroll[t] + row;
            if (idx >= nc) break;
            int y = y0 + row * pitch;
            bool cur = idx == catCur[t], sel = cur && !inItems;
            if (sel) uiGlow(r, cx, y, cw, rh, 18, GREEN, 10, pk(110), false);
            uiFrame(r, cx, y, cw, rh, 18, sel ? 3 : 2, sel ? GREEN : CARD_LINE, sel ? SEL : CARD);
            if (cur && !sel) r.roundRect(cx + 10, y + 14, 5, rh - 28, 2, GREEN);        // categoria aberta (foco nos itens)
            std::string cnt = cats(tab)[idx].unloaded() ? std::string() : std::to_string(catSize(idx));
            int cwid = r.textWidth(cnt, 20);
            uiText(r, cx + cw - 22 - cwid, y + (rh - 20) / 2, cnt, sel ? SOFT : MUTED, 20);
            unsigned tc = cur ? (sel ? TEXT : GREEN) : SOFT;
            uiText(r, cx + 30, y + (rh - 26) / 2, uiFit(r, catLabel(idx), 26, cw - 30 - 40 - cwid), tc, 26, cur);
        }
        if (nc > kRows) {
            int th = kRows * pitch - 10;
            r.roundRect(cx + cw + 8, y0, 6, th, 3, CARD2);
            int kh = std::max(40, th * kRows / nc);
            r.roundRect(cx + cw + 8, y0 + (th - kh) * catScroll[t] / std::max(1, nc - kRows), 6, kh, 3, GREEN_DK);
        }
        // ---- itens em GRADE de posters (Filmes, Series, Canais) ----
        if (gridMode()) {
            const int gx0 = cx + cw + 36, gw = W - 73 - 28 - gx0;
            const int pw = ImgW, ph = ImgH, gap = (gw - kCols * pw) / (kCols - 1), pitchY = ph + 40;
            wantCovers(scroll[t] * kCols, kCols * kGridRows);
            for (int row = 0; row < kGridRows; row++)
                for (int col = 0; col < kCols; col++) {
                    int idx = (scroll[t] + row) * kCols + col;
                    if (idx >= n) break;
                    int px = gx0 + col * (pw + gap), py = y0 + row * pitchY;
                    bool sel = inItems && idx == cursor[t];
                    const std::string label = itemLabel(idx);
                    if (sel) uiGlow(r, px - 4, py - 4, pw + 8, ph + 8, 14, GREEN, 12, pk(120), false);
                    if (sel) r.roundRect(px - 4, py - 4, pw + 8, ph + 8, 14, GREEN);      // moldura verde (fica atras do poster)
                    r.roundRect(px, py, pw, ph, 10, CHIP);
                    bool drew = false;
                    std::string logoUrl = itemLogo(idx);
                    if (!logoUrl.empty() && coverGet) {
                        const uint32_t *pxc = nullptr; int cw2 = 0, ch2 = 0;
                        if (coverGet(logoUrl, pxc, cw2, ch2) && pxc && cw2 > 0 && ch2 > 0) { r.blitImage(px, py, pw, ph, pxc, cw2, ch2); drew = true; }
                    }
                    if (!drew) {
                        std::string ic = "#";
                        for (unsigned char ch : label) if (std::isalnum(ch)) { ic = std::string(1, (char)((ch >= 'a' && ch <= 'z') ? ch - 32 : ch)); break; }
                        uiCenterHeavy(r, px + pw / 2, py + ph / 2, ic, sel ? GREEN : MUTED, 56);
                    }
                    if (sel) {
                        int bx = px + pw - 34, by = py + ph - 34;                       // botao play
                        r.roundRect(bx - 22, by - 22, 44, 44, 22, GREEN);
                        for (int j = 0; j < 22; j++) { int d = 2 * j + 1 - 22; if (d < 0) d = -d; int ww = 18 * (22 - d) / 22; if (ww > 0) r.fillRect(bx - 6, by - 11 + j, ww, 1, BLACK); }
                    }
                    drawRecentBadge(r, px, py, pw, ph, idx);
                    uiText(r, px, py + ph + 10, uiFit(r, label, 20, pw + gap - 6), sel ? TEXT : SOFT, 20, sel);
                }
            if (n > kCols * kGridRows) {
                int rows = (n + kCols - 1) / kCols, th = kGridRows * pitchY - 14;
                r.roundRect(W - 52, y0, 8, th, 4, CARD2);
                int kh = std::max(48, th * kGridRows / rows);
                r.roundRect(W - 52, y0 + (th - kh) * scroll[t] / std::max(1, rows - kGridRows), 8, kh, 4, GREEN_DK);
            }
            if (n == 0) {
                bool noList = app.list.empty();
                uiCenterHeavy(r, W / 2 + 200, y0 + 150, noList ? noListMsg() : emptyMsg(), MUTED, 32);
            }
            return;
        }
        wantCovers(scroll[t], kRows);
        // ---- itens ----
        const int x = cx + cw + 36, rw = W - 73 - 28 - x;
        for (int row = 0; row < kRows; row++) {
            int idx = scroll[t] + row;
            if (idx >= n) break;
            int y = y0 + row * pitch;
            bool sel = inItems && idx == cursor[t];
            if (sel) uiGlow(r, x, y, rw, rh, 18, GREEN, 10, pk(110), false);
            uiFrame(r, x, y, rw, rh, 18, sel ? 3 : 2, sel ? GREEN : CARD_LINE, sel ? SEL : CARD);
            const std::string label = itemLabel(idx);
            std::string ic = "#";
            for (unsigned char ch : label) if (std::isalnum(ch)) { ic = std::string(1, (char)((ch >= 'a' && ch <= 'z') ? ch - 32 : ch)); break; }
            // capa pequena (48x72 escalada para o quadrado) — leve e rapida
            int isW = 40, isH = rh - 16;
            int px = x + 12, py = y + 8;
            r.roundRect(px, py, isW, isH, 8, sel ? GREEN : CHIP);
            bool drew = false;
            std::string logoUrl = itemLogo(idx);
            if (!logoUrl.empty() && coverGet) {
                const uint32_t *pxc = nullptr; int cw = 0, ch = 0;
                if (coverGet(logoUrl, pxc, cw, ch) && pxc && cw > 0 && ch > 0) {
                    r.blitImage(px + 1, py + 1, isW - 2, isH - 2, pxc, cw, ch);
                    drew = true;
                }
            }
            if (!drew)
                uiCenterHeavy(r, px + isW / 2, py + isH / 2, ic, sel ? BLACK : MUTED, 22);
            int tx = px + isW + 16, textMax = rw - (tx - x) - 110;
            uiText(r, tx, y + (rh - 28) / 2, uiFit(r, label, 28, textMax), sel ? TEXT : SOFT, 28, sel);
            if (sel) { r.roundRect(x + rw - 84, y + rh / 2 - 19, 56, 38, 12, KEY); uiCenter(r, x + rw - 56, y + rh / 2, "X", TEXT, 22, true); }
        }
        if (n > kRows) {
            int th = kRows * pitch - 10;
            r.roundRect(W - 52, y0, 8, th, 4, CARD2);
            int kh = std::max(48, th * kRows / n);
            r.roundRect(W - 52, y0 + (th - kh) * scroll[t] / std::max(1, n - kRows), 8, kh, 4, GREEN_DK);
        }
        if (nc == 0) {
            bool noList = app.list.empty();
            uiCenterHeavy(r, W / 2, y0 + 150, noList ? noListMsg() : emptyMsg(), MUTED, 32);
            if (noList) uiCenter(r, W / 2, y0 + 200, noListHint(), DIM, 24);
        }
    }

    // ---- Tela Kick: grade de cartoes no estilo da pagina inicial da Kick ----
    void renderKick(Renderer &r) {
        using namespace theme;
        const int W = r.width(), x0 = 73;
        uiKMark(r, 73, 146, 40, 41, GREEN);
        uiHeavy(r, 130, 152, "KICK TV", TEXT, 36);
        r.fillRect(73, 196, W - 146, 2, 0xFF1C1C1C);
        // abas
        static const char *names[4] = {"Ao vivo", "Seguindo", "Histórico", "@ Digitar canal"};
        int cx = x0;
        for (int i = 0; i < 4; i++) {
            std::string lb = names[i];
            if (i == 1 && !kickFavs.empty()) lb += " (" + std::to_string(kickFavs.size()) + ")";
            const int cw = r.textWidth(lb, 22) + 44, ch = 46, cy = 214;
            const bool cur = kickView == i + 1 && i < 3, foc = kickInChips && kickChip == i;
            if (foc) uiGlow(r, cx, cy, cw, ch, 23, GREEN, 10, pk(120), false);
            r.roundRect(cx, cy, cw, ch, 23, cur ? GREEN : (foc ? 0xFF2A3A24 : CHIP));
            if (foc) uiFrame(r, cx, cy, cw, ch, 23, 3, GREEN, cur ? GREEN : 0xFF1E2A1A);
            uiCenter(r, cx + cw / 2, cy + ch / 2, lb, cur ? BLACK : TEXT, 22, true);
            cx += cw + 14;
        }
        const int n = (int)kickList.size();
        if (n > 0) { std::string c = std::to_string(n) + (kickView == 1 ? " ao vivo" : kickView == 2 ? " canais" : " recentes"); uiText(r, W - 73 - r.textWidth(c, 22), 224, c, MUTED, 22); }
        if (n == 0) {
            std::string a, b;
            if (kickView == 1) {
                a = kickErr.empty() ? "Nenhuma live no ar agora" : "Não deu para carregar as lives";
                b = kickErr.empty() ? "Aperte X em \"Ao vivo\" para tentar de novo." : kickErr;
            } else if (kickView == 2) { a = "Você ainda não segue ninguém"; b = "Aperte □ sobre uma live para favoritar o canal."; }
            else { a = "Nada por aqui ainda"; b = "Os canais que você abrir aparecem nesta aba."; }
            if (!app.kickClient.configured() && kickView == 1) { a = "Lives agora precisa da chave da API da Kick"; b = "Sem a chave, use \"@ Digitar canal\", Seguindo e Histórico."; }
            uiCenterHeavy(r, W / 2, 520, a, TEXT, 34);
            uiCenter(r, W / 2, 580, b, SOFT, 24);
            return;
        }
        kickWantCovers();
        const int cwid = 336, thH = 189, gap = 24, pitch = 345, y0 = 290;
        for (int rr = 0; rr < kKRows; rr++) for (int cc = 0; cc < kKCols; cc++) {
            int idx = (kickRowScroll + rr) * kKCols + cc;
            if (idx >= n) break;
            const kickapi::Live &l = kickList[idx];
            const int x = x0 + cc * (cwid + gap), y = y0 + rr * pitch;
            const bool sel = !kickInChips && idx == kickSel;
            if (sel) uiGlow(r, x - 4, y - 4, cwid + 8, thH + 96 + 8, 18, GREEN, 12, pk(120), false);
            r.roundRect(sel ? x - 4 : x, sel ? y - 4 : y, sel ? cwid + 8 : cwid, sel ? thH + 96 + 8 : thH + 96, 16, sel ? GREEN : CARD_LINE);
            r.roundRect(x, y, cwid, thH + 96, 14, CARD);
            // miniatura (ou um bloco escuro com a inicial enquanto baixa)
            bool drew = false;
            const uint32_t *px = nullptr; int pw = 0, ph = 0;
            std::string key = kickThumbKey(l);
            if (!key.empty() && coverGet && coverGet(key, px, pw, ph) && px && pw > 0 && ph > 0) { r.blitImageRound(x, y, cwid, thH, px, pw, ph, 14, 0); drew = true; }
            if (!drew) {
                r.roundRect(x, y, cwid, thH, 14, 0xFF1A2216);
                std::string ini = l.slug.empty() ? "K" : std::string(1, (char)toupper((unsigned char)l.slug[0]));
                uiCenterHeavy(r, x + cwid / 2, y + thH / 2, ini, 0xFF2E4A24, 64);
            }
            if (!l.live) r.roundRect(x, y, cwid, thH, 14, 0x99000000);
            // etiqueta: ponto vermelho + espectadores (ao vivo) ou OFFLINE
            std::string tag = l.live ? kickapi::fmtViewers(l.viewers) : "OFFLINE";
            int tw = r.textWidth(tag, 20) + (l.live ? 44 : 28);
            r.roundRect(x + 10, y + thH - 40, tw, 30, 15, 0xCC000000);
            if (l.live) { r.roundRect(x + 22, y + thH - 31, 12, 12, 6, 0xFFFF2D3C); uiText(r, x + 42, y + thH - 36, tag, TEXT, 20, true); }
            else uiText(r, x + 24, y + thH - 36, tag, MUTED, 20, true);
            if (kickapi::contains(kickFavs, l.slug)) { r.roundRect(x + cwid - 74, y + 10, 64, 30, 15, GREEN); uiCenter(r, x + cwid - 42, y + 25, "FAV", BLACK, 18, true); }
            // texto: titulo, @canal, categoria
            const int tx = x + 14, tmax = cwid - 28;
            std::string title = l.title.empty() ? "@" + l.slug : l.title;
            uiText(r, tx, y + thH + 10, uiFit(r, title, 22, tmax), TEXT, 22, true);
            uiText(r, tx, y + thH + 42, uiFit(r, "@" + l.slug, 20, tmax), sel ? GREEN : SOFT, 20);
            std::string cat = l.category.empty() ? (l.live ? "ao vivo" : "sem live no momento") : l.category;
            uiText(r, tx, y + thH + 68, uiFit(r, cat, 19, tmax), MUTED, 19);
        }
        // indicador de rolagem
        const int rows = (n + kKCols - 1) / kKCols;
        if (rows > kKRows) {
            const int trackH = kKRows * pitch - 40, th = std::max(40, trackH * kKRows / rows), ty = y0 + (trackH - th) * kickRowScroll / std::max(1, rows - kKRows);
            r.roundRect(W - 52, y0, 6, trackH, 3, 0xFF1C1C1C);
            r.roundRect(W - 52, ty, 6, th, 3, GREEN);
        }
    }

    void renderList(Renderer &r) {
        using namespace theme;
        if (tab == Tab::Kick) { renderKick(r); return; }
        if (browsable(tab)) { renderBrowse(r); return; }
        const int W = r.width();
        int t = (int)tab, n = itemCount();
        bool kick = tab == Tab::Kick;
        // titulo da secao
        std::string title;
        switch (tab) {
        case Tab::Kick: title = kickView == 1 ? "KICK TV  /  LIVES AGORA" : kickView == 2 ? "KICK TV  /  FAVORITOS" : kickView == 3 ? "KICK TV  /  HISTÓRICO" : "KICK TV"; break;
        case Tab::Channels: title = "CANAIS"; break;
        case Tab::Movies: title = "FILMES"; break;
        default: title = level == 0 ? "SÉRIES" : level == 1 ? curSeries : curSeries + "  /  Temporada " + std::to_string(curSeason);
        }
        uiKMark(r, 73, 146, 40, 41, GREEN);
        uiHeavy(r, 130, 152, uiFit(r, title, 36, W - 560), TEXT, 36);
        r.fillRect(73, 196, W - 146, 2, 0xFF1C1C1C);
        if (!kick) {
            std::string c = std::to_string(n) + (n == 1 ? " item" : " itens");
            uiText(r, W - 73 - r.textWidth(c, 22), 158, c, MUTED, 22);
        }

        const int x = 73, rw = W - 146 - 28, rh = kick ? 92 : 64, pitch = kick ? 108 : 74, y0 = 218;
        auto acts = kickActions();
        for (int row = 0; row < kRows; row++) {
            int idx = scroll[t] + row;
            if (idx >= n) break;
            int y = y0 + row * pitch;
            bool sel = idx == cursor[t];
            if (sel) uiGlow(r, x, y, rw, rh, 18, GREEN, 10, pk(110), false);
            uiFrame(r, x, y, rw, rh, 18, sel ? 3 : 2, sel ? GREEN : CARD_LINE, sel ? SEL : CARD);
            const std::string label = itemLabel(idx);
            std::string ic = "#";
            if (kick) ic = kickIcon(acts[idx]);
            else for (unsigned char ch : label) if (std::isalnum(ch)) { ic = std::string(1, (char)((ch >= 'a' && ch <= 'z') ? ch - 32 : ch)); break; }
            int is = rh - 20;
            r.roundRect(x + 14, y + 10, is, is, 14, sel ? GREEN : CHIP);
            uiCenterHeavy(r, x + 14 + is / 2, y + rh / 2, ic, sel ? BLACK : MUTED, kick ? 34 : 28);
            unsigned tc = sel ? TEXT : SOFT;
            int tx = x + 14 + is + 22, textMax = rw - (tx - x) - 110;
            if (kick) {
                uiHeavy(r, tx, y + 14, uiFit(r, label, 30, textMax), tc, 30);
                uiText(r, tx, y + 54, uiFit(r, kickSub(acts[idx]), 21, textMax), MUTED, 21);
            } else {
                uiText(r, tx, y + (rh - 28) / 2, uiFit(r, label, 28, textMax), tc, 28, sel);
            }
            if (sel) { r.roundRect(x + rw - 84, y + rh / 2 - 19, 56, 38, 12, KEY); uiCenter(r, x + rw - 56, y + rh / 2, "X", TEXT, 22, true); }
        }
        if (n == 0) {
            bool noList = app.list.empty();
            uiCenterHeavy(r, W / 2, y0 + 150, noList ? noListMsg() : emptyMsg(), MUTED, 32);
            if (noList) uiCenter(r, W / 2, y0 + 200, noListHint(), DIM, 24);
        }
        // barra de rolagem
        if (n > kRows) {
            int th = kRows * pitch - 10;
            r.roundRect(W - 52, y0, 8, th, 4, CARD2);
            int kh = std::max(48, th * kRows / n);
            int ky = y0 + (th - kh) * scroll[t] / std::max(1, n - kRows);
            r.roundRect(W - 52, ky, 8, kh, 4, GREEN_DK);
        }
        // ajuda (tela Kick)
        if (kick && kickView == 0) {
            int hy = y0 + n * pitch + 10;
            uiFrame(r, x, hy, rw, 190, 18, 2, CARD_LINE, 0xFF0B0B0B);
            uiText(r, x + 30, hy + 20, "Como usar", GREEN, 24, true);
            uiText(r, x + 30, hy + 62, "1. \"Lives agora\" lista quem está no ar; ou digite o @ de um canal (ex.: @dekin021).", SOFT, 22);
            uiText(r, x + 30, hy + 98, "2. Aperte □ em um canal para favoritar. O volta ao menu a qualquer momento.", SOFT, 22);
            uiText(r, x + 30, hy + 134, "3. As lives da Kick abrem direto aqui no PS4, sem navegador.", SOFT, 22);
        }
    }

    // ---- Tela de login (layout de referencia 1672x941, escalado para a tela) ----
    static void loginBlockLetter(Renderer &r, char ch, int x, int y, int c, unsigned col) {
        static const char *K[7] = {"XX..XX", "XX.XX.", "XXXX..", "XXX...", "XXXX..", "XX.XX.", "XX..XX"};
        static const char *I[7] = {"XXX", "XXX", "XXX", "XXX", "XXX", "XXX", "XXX"};
        static const char *C[7] = {".XXXXX", "XXXXXX", "XX....", "XX....", "XX....", "XXXXXX", ".XXXXX"};
        const char **g = ch == 'K' ? K : (ch == 'I' ? I : C);
        for (int ry = 0; ry < 7; ry++)
            for (int rx = 0; g[ry][rx]; rx++)
                if (g[ry][rx] == 'X') r.fillRect(x + rx * c, y + ry * c, c, c, col);
    }
    // "KICK" em blocos; devolve a largura. c = lado do bloco.
    static int loginBlockKick(Renderer &r, int x, int y, int c, unsigned col) {
        int cx = x;
        const char *w = "KICK";
        for (int i = 0; i < 4; i++) {
            loginBlockLetter(r, w[i], cx, y, c, col);
            cx += ((w[i] == 'I') ? 3 : 6) * c + c;
        }
        return cx - c - x;
    }
    static void loginBand(Renderer &r, int W, int H, int x1, int y1, int x2, int y2, int thick, unsigned col) {
        const int ya = y1 < y2 ? y1 : y2, yb = y1 < y2 ? y2 : y1;
        for (int y = ya; y <= yb; y++) {
            if (y < 0 || y >= H) continue;
            const int x = x1 + (int)((long long)(y - y1) * (x2 - x1) / (y2 == y1 ? 1 : (y2 - y1)));
            int xs = x - thick / 2, xe = x + thick / 2;
            if (xs < 0) xs = 0;
            if (xe > W) xe = W;
            if (xe > xs) r.fillRect(xs, y, xe - xs, 1, col);
        }
    }
    void renderLogin(Renderer &r) {
        using namespace theme;
        const int W = r.width(), H = r.height();
        const float s = std::min(W / 1672.f, H / 941.f);
        const int ox = (int)((W - 1672 * s) / 2), oy = (int)((H - 941 * s) / 2);
        auto X = [&](int v) { return ox + (int)(v * s + 0.5f); };
        auto Y = [&](int v) { return oy + (int)(v * s + 0.5f); };
        auto S = [&](int v) { return (int)(v * s + 0.5f); };
        const unsigned BG = 0xFF030604, GRN = 0xFF4DF21D, GRN2 = 0xFF23A112, GRN3 = 0xFF0F4D0B, GHOST = 0xFF0A2A0A, FILL = 0xFF050A06, GREY = 0xFF9BA39B;
        r.fillRect(0, 0, W, H, BG);
        // "K" gigantes apagados e faixas diagonais verdes
        for (int ry = 0; ry < 7; ry++) {
            static const char *K[7] = {"XX..XX", "XX.XX.", "XXXX..", "XXX...", "XXXX..", "XX.XX.", "XX..XX"};
            for (int rx = 0; rx < 6; rx++) if (K[ry][rx] == 'X') {
                r.fillRect(X(33) + rx * S(41), Y(180) + ry * S(41), S(41), S(41), GHOST);
                r.fillRect(X(1395) + rx * S(41), Y(555) + ry * S(41), S(41), S(41), GHOST);
            }
        }
        loginBand(r, W, H, X(0), Y(125), X(135), Y(0), S(34), GRN);
        loginBand(r, W, H, X(0), Y(200), X(215), Y(0), S(22), GRN2);
        loginBand(r, W, H, X(0), Y(300), X(330), Y(0), S(12), GRN3);
        loginBand(r, W, H, X(1672), Y(100), X(1545), Y(0), S(26), GRN2);
        loginBand(r, W, H, X(1672), Y(190), X(1440), Y(0), S(10), GRN3);
        loginBand(r, W, H, X(0), Y(720), X(330), Y(430), S(10), GRN3);
        loginBand(r, W, H, X(0), Y(840), X(420), Y(480), S(26), GRN2);
        loginBand(r, W, H, X(0), Y(900), X(260), Y(670), S(34), GRN);
        loginBand(r, W, H, X(1672), Y(840), X(1560), Y(941), S(30), GRN);
        loginBand(r, W, H, X(1672), Y(760), X(1470), Y(941), S(12), GRN2);

        // logo: KICK (blocos verdes) + IPTV branco + triangulo de play
        const int kw = loginBlockKick(r, X(392), Y(116), S(17), GRN);
        (void)kw;
        sansDraw(r, X(862), Y(242), "IPTV", 0xFFFFFFFF, (float)S(152), SansBold);
        {
            const int L = X(1252), T = Y(128), B = Y(236), R = X(1338), M = (T + B) / 2;
            for (int y = T; y <= B; y++) { const int half = (B - T) / 2; const int d = y < M ? M - y : y - M; const int w = (R - L) * (half - d) / (half ? half : 1); if (w > 0) r.fillRect(L, y, w, 1, GRN); }
            const int L2 = L + S(16), T2 = T + S(30), B2 = B - S(30), R2 = R - S(26), M2 = (T2 + B2) / 2;
            for (int y = T2; y <= B2; y++) { const int half = (B2 - T2) / 2; const int d = y < M2 ? M2 - y : y - M2; const int w = (R2 - L2) * (half - d) / (half ? half : 1); if (w > 0) r.fillRect(L2, y, w, 1, BG); }
        }
        // frase com letras espacadas e tracos dos lados
        {
            const std::string t = "A S S I S T A   O   Q U E   V O C \xC3\x8A   M A I S   G O S T A";
            const float fs = (float)S(24);
            uiSansC(r, X(836), Y(294), t, 0xFFE6E6E6, fs, SansMedium);
            r.fillRect(X(372), Y(294), S(102), std::max(2, S(3)), GRN2);
            r.fillRect(X(1198), Y(294), S(102), std::max(2, S(3)), GRN2);
        }
        const int fx = X(391), fw = S(890), fh = S(105), rad = S(32);
        const int f1y = Y(368), f2y = Y(500), by = Y(636), bh = S(102);
        const bool chk = app.loginG.isChecking();
        auto field = [&](int y, bool foc) {
            if (foc) uiGlow(r, fx, y, fw, fh, rad, GRN, S(14), 110, false);
            uiFrame(r, fx, y, fw, fh, rad, foc ? std::max(3, S(4)) : std::max(2, S(2)), foc ? 0xFF8CFF6A : GRN2, FILL);
        };
        field(f1y, loginFocus == 0 && !chk);
        field(f2y, (loginFocus == 1 || loginFocus == 2) && !chk);
        // icones (usuario / cadeado / olho)
        {
            const int ix = X(433), iy = f1y + S(26);                       // usuario
            r.roundRect(ix + S(10), iy, S(24), S(24), S(12), 0xFFFFFFFF);
            r.roundRect(ix, iy + S(29), S(44), S(30), S(15), 0xFFFFFFFF);
            r.fillRect(ix, iy + S(46), S(44), S(13), 0xFFFFFFFF);
            const int lx = X(433), ly = f2y + S(22);                       // cadeado
            uiFrame(r, lx + S(7), ly, S(30), S(34), S(15), std::max(3, S(5)), 0xFFFFFFFF, FILL);
            r.roundRect(lx, ly + S(22), S(44), S(36), S(7), 0xFFFFFFFF);
            r.roundRect(lx + S(19), ly + S(34), S(6), S(14), S(3), FILL);
            const int ex = X(1196), ey = f2y + fh / 2 - S(14), ew = S(54), eh = S(30);   // olho
            const unsigned ec = (loginFocus == 2 && !chk) ? GRN : 0xFFFFFFFF;
            uiFrame(r, ex, ey, ew, eh, eh / 2, std::max(3, S(4)), ec, FILL);
            r.roundRect(ex + ew / 2 - S(7), ey + eh / 2 - S(7), S(14), S(14), S(7), ec);
            if (!loginShow) {                                               // cortado = senha oculta
                for (int k = -S(22); k <= S(22); k++) { r.fillRect(ex + ew / 2 + k - S(2), ey + eh / 2 + k * 2 / 3 - S(2), S(5), S(5), BG); }
                for (int k = -S(22); k <= S(22); k++) { r.fillRect(ex + ew / 2 + k, ey + eh / 2 + k * 2 / 3, S(3), S(3), ec); }
            }
        }
        // textos dos campos
        {
            const float fs = (float)S(40);
            const int tx = X(535);
            const std::string u = app.loginG.currentLogin();
            if (u.empty()) uiSansL(r, tx, f1y + fh / 2, "Usu\xC3\xA1rio", GREY, fs, SansRegular);
            else uiSansL(r, tx, f1y + fh / 2, uiFit(r, u, (int)fs, S(640)), 0xFFFFFFFF, fs, SansMedium);
            if (loginPass.empty()) uiSansL(r, tx, f2y + fh / 2, "Senha", GREY, fs, SansRegular);
            else {
                std::string shown;
                if (loginShow) shown = loginPass;
                else { const size_t n = std::min<size_t>(loginPass.size(), 24); for (size_t i = 0; i < n; i++) shown += "\xE2\x80\xA2"; }
                uiSansL(r, tx, f2y + fh / 2, shown, 0xFFFFFFFF, fs, SansMedium);
            }
        }
        // botao Entrar
        {
            const bool foc = loginFocus == 3 || chk;
            if (foc) uiGlow(r, fx, by, fw, bh, S(36), GRN, S(18), 140, false);
            r.roundRect(fx, by, fw, bh, S(36), foc ? 0xFFFFFFFF : 0xFF8CFF6A);
            const int bw2 = std::max(2, S(3));
            r.roundRect(fx + bw2, by + bw2, fw - 2 * bw2, bh - 2 * bw2, S(36) - bw2, 0xFF55F530);
            r.gradient(fx + S(30), by + bw2, fw - S(60), bh / 2, 0xFF6BFF47, 0xFF55F530);
            const std::string lab = chk ? "Verificando..." : "Entrar";
            const float fs = (float)S(52);
            const int tw = sansWidth(lab, fs, SansBold);
            const int icw = chk ? 0 : S(86);
            const int cx0 = fx + fw / 2 - (tw + icw) / 2;
            if (!chk) {                                                      // icone: seta entrando no colchete
                const int ax = cx0, ay = by + bh / 2;
                const unsigned ik = 0xFF0A1A06;
                r.fillRect(ax, ay - S(3), S(30), S(6), ik);                  // haste
                for (int k = 0; k <= S(14); k++) { r.fillRect(ax + S(30) - k, ay - k, S(4), 1, ik); r.fillRect(ax + S(30) - k, ay + k, S(4), 1, ik); }
                r.fillRect(ax + S(57), ay - S(26), S(5), S(52), ik);         // colchete "]"
                r.fillRect(ax + S(38), ay - S(26), S(24), S(5), ik);
                r.fillRect(ax + S(38), ay + S(21), S(24), S(5), ik);
            }
            uiSansL(r, cx0 + icw, by + bh / 2, lab, 0xFF0A1A06, fs, SansBold);
        }
        // rodape: KICK IPTV pequeno com tracos
        {
            const int cy = Y(817), c = std::max(2, S(4));
            const float fs = (float)S(46);
            const int iw = sansWidth("IPTV", fs, SansBold);
            const int kk = (6 + 1 + 3 + 1 + 6 + 1 + 6) * c;
            const int total = kk + S(14) + iw;
            const int sx = X(836) - total / 2;
            loginBlockKick(r, sx, cy - 7 * c / 2, c, GRN);
            uiSansL(r, sx + kk + S(14), cy, "IPTV", 0xFFFFFFFF, fs, SansBold);
            r.fillRect(X(450), cy, S(250), std::max(2, S(2)), GRN3);
            r.fillRect(X(972), cy, S(250), std::max(2, S(2)), GRN3);
        }
        // estado (verificando / recusado / dica)
        {
            std::string st;
            const std::string q = app.loginG.currentLogin();
            if (chk) st = "Verificando...";
            else if (!q.empty() && !app.loginG.isOpen() && app.loginG.lastCheckMs.load() != 0) {
                const int hs = app.loginG.lastHttp.load();
                if (!app.loginG.lastNetOk.load()) st = "Sem rede ou servidor offline";
                else if (hs == 200) { const std::string mt = loginguard::motivoText(app.loginG.currentMotivo()); st = mt.empty() ? "Acesso nao liberado" : mt; }
                else if (hs > 0) st = "Erro HTTP " + std::to_string(hs);
                else st = "Nao foi possivel verificar";
            } else if (!app.lastStatus.empty() && app.lastStatus != "Pronto" && app.lastStatus.compare(0, 5, "Build") != 0) st = app.lastStatus;
            else st = "X escolher   |   Triangulo: mostrar/ocultar senha";
            uiSansC(r, W / 2, Y(900), st, st.compare(0, 6, "Acesso") == 0 || st.compare(0, 7, "Usuario") == 0 || st.compare(0, 6, "Muitas") == 0 || st.compare(0, 6, "Limite") == 0 || st.compare(0, 3, "Sem") == 0 || st.compare(0, 4, "Erro") == 0 ? 0xFFFF6B6B : 0xFFB9C0B9, (float)S(24), SansRegular);
        }
    }

    void renderFooter(Renderer &r) {
        using namespace theme;
        const int W = r.width(), cy = 1043;
        std::vector<std::pair<std::string, std::string>> hints;
        if (screen == Screen::Donate) hints = {{"O", "Voltar"}};
        else if (screen == Screen::Source) hints = {{"X", "Selecionar"}, {"[]", "Remover"}, {"O", "Voltar"}};
        else if (screen == Screen::Home) hints = {{"D-pad", "Navegar"}, {"X", "Selecionar"}};
        else if (browsable(tab) && !inItems) hints = {{"L1/R1", "Abas"}, {"X", "Abrir"}, {"O", "Início"}};
        else if (browsable(tab) && inItems && !searching() && level == 0 && curCat() && curCat()->recent) hints = {{"X", "Continuar"}, {"[]", "Remover"}, {"O", "Categorias"}};
        else if (browsable(tab)) hints = {{"X", "Selecionar"}, {"O", searching() ? "Limpar busca" : "Categorias"}};
        else if (screen == Screen::Kick) hints = kickInChips ? std::vector<std::pair<std::string, std::string>>{{"X", "Abrir"}, {"O", "Início"}} : std::vector<std::pair<std::string, std::string>>{{"X", "Assistir"}, {"[]", "Favoritar"}, {"O", "Início"}};
        else hints = {{"L1/R1", "Abas"}, {"X", "Selecionar"}, {"O", "Voltar"}};
        int hintsRight = W - 73;
        if (screen != Screen::Donate && screen != Screen::Help && screen != Screen::Source) {         // botao da lupa (canto inferior direito): mesmo que apertar △ (ou clicar o touchpad)
            const bool on = searching();
            const int pw = on ? 250 : 214, ph = 48, px = W - 73 - pw, py = cy - ph / 2;
            r.roundRect(px, py, pw, ph, 24, on ? GREEN : KEY);
            uiIconSearch(r, px + 32, cy, 28, on ? BLACK : TEXT);
            uiText(r, px + 58, cy - 11, on ? "Nova busca" : "Buscar", on ? BLACK : TEXT, 21, true);
            r.roundRect(px + pw - 44, cy - 15, 34, 30, 10, on ? 0x40000000 : 0xFF3C424C);
            uiGlyphTriangle(r, px + pw - 27, cy, 17, on ? BLACK : TEXT);
            hintsRight = px - 26;
        }
        int hx = uiHints(r, hintsRight, cy, hints);
        const std::string &st = app.lastStatus;
        unsigned dot = AMBER;
        if (st.find("Falha") != std::string::npos || st.find("offline") != std::string::npos || st.find("invalido") != std::string::npos || st.find("Aviso") != std::string::npos) dot = RED;
        else if (st.compare(0, 10, "Assistindo") == 0 || st == "Pronto" || st.compare(0, 6, "Canais") == 0) dot = GREEN;
        std::string shown = st;
        if (screen == Screen::Home && loginUnlocked()) {            // validade do acesso (so aparece se o painel definiu prazo)
            const int64_t rs = app.loginG.restamNow();
            const std::string vt = app.loginG.validityNow();
            if (!vt.empty()) {
                if (rs < 7 * 86400) dot = AMBER;
                shown = (st.empty() || st == "Pronto") ? vt : st + "   |   " + vt;
                if (rs < 86400) shown += "  (renove!)";
            }
        }
        r.roundRect(73, cy - 6, 12, 12, 6, dot);
        uiText(r, 98, cy - 11, uiFit(r, shown, 22, hx - 98 - 30), SOFT, 22);
    }

public:
    void onListUpdated() { resetBrowse(); }                  // lista recarregada em segundo plano: volta o cursor ao inicio
    // Pagina de detalhes (detailpage.hpp)
    void openMovieDetail(const Entry &e, const std::string &category);
    void openSeriesDetail(const std::string &name, const std::string &category);
    void playSeriesEpisode(int epIndex, long long startSec = 0);
    bool resumeEpisode(long long startSec);          // serie aberta por "Assistido recentemente": toca o episodio salvo (false = nao achou)
    // Toca o item de "Assistido recentemente" no minuto salvo (serie: abre a serie so para ter a lista de episodios do proximo/anterior).
    // Quadrado em "Assistido recentemente": tira o filme (ou a serie inteira) do historico.
    void recentRemove() {
        if (!inItems || searching() || level != 0 || (tab != Tab::Movies && tab != Tab::Series)) return;
        const Category *cat = curCat();
        if (!cat || !cat->recent) return;
        const int t = (int)tab, c = cursor[t];
        if (tab == Tab::Movies) {
            if (c < 0 || c >= (int)recMovies.size()) return;
            app.pf.watchRemove(recMovies[c].id, "");
        } else {
            if (c < 0 || c >= (int)cat->series.size()) return;
            const std::string nm = cat->series[c];
            auto it = recSeries.find(nm);
            app.pf.watchRemove(it != recSeries.end() ? it->second.id : std::string(), nm);
        }
        recSig.clear();
        refreshRecents();
        const Category *nc = curCat();
        if (!nc || !nc->recent) { inItems = false; cursor[t] = scroll[t] = 0; }
        else { const int n = itemCount(); if (cursor[t] >= n) cursor[t] = std::max(0, n - 1); if (scroll[t] > cursor[t]) scroll[t] = cursor[t]; }
        app.say("Removido de \"Assistido recentemente\"");
    }
    void playRecent(int c) {
        const Category *cat = curCat();
        if (!cat) return;
        if (tab == Tab::Movies) {
            if (c < 0 || c >= (int)recMovies.size()) return;
            const WatchRec r = recMovies[c];
            if (cat->items[c] < app.list.movies.size()) {       // abre os detalhes com os 2 botoes: Continuar de MM:SS / Assistir do inicio
                openMovieDetail(app.list.movies[cat->items[c]], "");
                detailResumeSec = r.pos; detailResumeUrl = r.id; detailResumeTitle = r.title; detailBtn = 0; detailFocus = 0;
                return;
            }
            app.pf.watchBegin(r);
            app.pf.playAt(r.id, r.title, r.pos);
            app.say("Continuando de " + fmtTime(r.pos));
            return;
        }
        if (tab != Tab::Series || c < 0 || c >= (int)cat->series.size()) return;
        const std::string nm = cat->series[c];
        auto it = recSeries.find(nm);
        if (it == recSeries.end()) return;
        const WatchRec r = it->second;
        const bool known = app.list.seriesTree.count(nm) || app.list.seriesInfo.count(nm);
        if (known && app.ensureSeries(nm) && app.list.seriesTree.count(nm)) {
            openSeriesDetail(nm, "");
            for (int si = 0; si < (int)detailSeasons.size(); si++) {          // acha o episodio salvo e deixa a pagina nele, com os 2 botoes
                detailSeasonIdx = si; curSeason = detailSeasons[si];
                auto eps = detailEpisodes();
                for (int ei = 0; ei < (int)eps.size(); ei++)
                    if (eps[ei].url == r.id) {
                        detailEpCur = ei;
                        detailEpScroll = ei >= kDetEps ? ei - kDetEps + 1 : 0;
                        detailSeaScroll = si >= kDetTabs ? si - kDetTabs + 1 : 0;
                        detailResumeSec = r.pos; detailResumeUrl = r.id; detailResumeTitle = r.title; detailBtn = 0; detailFocus = 0;
                        detailResumeEp = "T" + std::to_string(detailSeasons[si]) + " E" + std::to_string(ei + 1);      // mostra em qual episodio parou
                        return;
                    }
            }
            detailSeasonIdx = 0; detailSeaScroll = 0; if (!detailSeasons.empty()) curSeason = detailSeasons[0];
        }
        app.pf.watchBegin(r);                                // serie fora da lista (ou episodio nao achado): toca so o episodio salvo
        app.pf.playAt(r.id, r.title, r.pos);
        app.say("Continuando de " + fmtTime(r.pos));
    }
    void handleDetail(Input in);
    void renderDetail(Renderer &r);
    std::vector<Entry> detailEpisodes() const;
    void wantDetailCovers(const std::string &poster, const std::vector<std::string> &front, const std::vector<std::string> &back);
private:

    // Toca o canal e entrega a lista da categoria (ou da busca) ao player: L1/R1 durante o video troca para o canal anterior/proximo.
    void playChannelFrom(const std::vector<uint32_t> &idx, int pos) {
        const Playlist &p = app.list;
        if (pos < 0 || pos >= (int)idx.size() || idx[pos] >= p.channels.size()) return;
        const Entry &e = p.channels[idx[pos]];
        if (e.url.empty()) { app.say("Canal sem link"); return; }
        app.pf.play(e.url, e.name);
        const int a = std::max(0, pos - 1000), b = std::min((int)idx.size(), pos + 1001);     // janela: categorias enormes nao viram uma lista gigante
        std::vector<std::string> urls, titles; int cur = 0;
        for (int i = a; i < b; i++) {
            if (idx[i] >= p.channels.size() || p.channels[idx[i]].url.empty()) continue;
            if (i == pos) cur = (int)urls.size();
            urls.push_back(p.channels[idx[i]].url); titles.push_back(p.channels[idx[i]].name);
        }
        app.pf.setEpisodeList(urls, titles, cur);
    }

    void confirm(int n) {
        int t = (int)tab, c = cursor[t];
        const Playlist &p = app.list;
        if (tab == Tab::Kick) {
            auto acts = kickActions();
            if (c >= (int)acts.size()) return;
            int a = acts[c];
            if (const kickapi::Live *l = kickEntry(a)) { std::string sl = l->slug; kickWatch(sl); }
            else if (a == KA_LAST) kickWatch(kickLast);
            else if (a == KA_LIVES) kickOpenView(1);
            else if (a == KA_FAVS) kickOpenView(2);
            else if (a == KA_HIST) kickOpenView(3);
            else { textKind = 1; app.pf.requestText("@ do streamer"); }
            return;
        }
        if (searching()) {
            if (c < 0 || c >= (int)searchHits.size()) return;
            uint32_t hi = searchHits[c];
            if (tab == Tab::Channels && hi < p.channels.size()) {
                playChannelFrom(searchHits, c);
            } else if (tab == Tab::Movies && hi < p.movies.size()) {
                openMovieDetail(p.movies[hi], movieCategoryOf(hi));
            } else if (tab == Tab::Series) {
                curSeries = seriesNameAt(hi);
                if (!curSeries.empty()) { std::string nm = curSeries; if (!app.ensureSeries(nm)) return; openSeriesDetail(nm, seriesCategoryOf(nm)); }      // a busca continua: O volta para os resultados
            }
            return;
        }
        const Category *cat = curCat();
        if (!cat || c >= n) return;
        if (cat->recent) { playRecent(c); return; }          // "Assistido recentemente": toca direto, no minuto em que parou
        if (tab == Tab::Channels) {
            playChannelFrom(cat->items, c);
        } else if (tab == Tab::Movies) {
            openMovieDetail(p.movies[cat->items[c]], cat->name);
        } else if (level == 0) {
            std::string nm = cat->series[c];
            if (!app.ensureSeries(nm)) return;                 // painel: baixa os episodios agora (sem episodios: fica na lista e avisa)
            openSeriesDetail(nm, cat->name);
        } else if (level == 1) {
            auto &m = p.seriesTree.at(curSeries);
            auto it = m.begin(); std::advance(it, c);
            curSeason = it->first; level = 2; cursor[t] = scroll[t] = 0;
        } else {
            playSeriesEpisode(c);
        }
    }
};

#include "detailpage.hpp"
#include "homeview.hpp"
