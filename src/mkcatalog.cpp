// Gera, NO BUILD, o catalogo do painel padrao (categorias + itens) que vai dentro do PKG: o app abre com tudo pronto ja na 1a vez.
//   g++ -std=c++17 -O2 -pthread -o mkcat tools/mkcatalog.cpp src/m3u.cpp && ./mkcat assets
// Usa o proprio codigo do app (App/prefetch), so troca a rede por "curl". Saida: assets/kickiptv_xtcats.dat e assets/kickiptv_xtitems.dat.
#include "../src/app.hpp"
#include "../src/defaultlist.hpp"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sys/stat.h>

static int g_fails = 0;
struct CurlPlatform : Platform {
    std::string dir; std::map<std::string, std::string> settings;
    int lastSt = 0;
    bool httpGet(const std::string &url, std::string &body) override {
        body.clear(); lastSt = 0;
        for (char c : url) if (c == '\'' || c == '\n' || c == '\r') return false;
        const char *ua = getenv("MKCAT_UA"); std::string uas = ua && *ua ? ua : "VLC/3.0.20 LibVLC/3.0.20";
        for (char &c : uas) if (c == '\'') c = ' ';
        const char *ex = getenv("MKCAT_CURL_EXTRA"); const std::string extra = ex && *ex ? std::string(" ") + ex + " " : " ";   // ex.: --resolve host:80:IP | -x proxy
        const std::string cmd = "curl" + extra + "-sS -f -L --max-time 180 --retry 4 --retry-delay 3 --retry-all-errors -A '" + uas + "' '" + url + "' 2>/dev/null";
        FILE *f = popen(cmd.c_str(), "r"); if (!f) return false;
        char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof buf, f)) > 0) body.append(buf, n);
        const int rc = pclose(f);
        if (rc != 0) { lastSt = 500; if (++g_fails <= 5) std::cerr << "curl falhou rc=" << rc << " em " << url.substr(0, url.find('?')) << "\n"; return false; }
        lastSt = 200; return true;
    }
    int lastHttpStatus() override { return lastSt; }
    void play(const std::string &, const std::string &) override {}
    void requestText(const std::string &) override {}
    std::string loadSetting(const std::string &k) override { return settings[k]; }
    void saveSetting(const std::string &k, const std::string &v) override { settings[k] = v; }
    std::string loadBlob(const std::string &, size_t) override { return ""; }          // sempre baixa do zero
    void saveBlob(const std::string &n, const std::string &d) override {
        std::ofstream o(dir + "/kickiptv_" + n + ".dat", std::ios::binary | std::ios::trunc); o.write(d.data(), (std::streamsize)d.size());
    }
};

int main(int argc, char **argv) {
    const std::string dir = argc > 1 ? argv[1] : "assets";
    mkdir(dir.c_str(), 0755);
    std::vector<std::string> urls = defaultListUrls();
    if (const char *e = getenv("MKCAT_URL")) urls = {e};                 // (teste) painel especifico
    if (urls.empty()) { std::cerr << "sem lista padrao\n"; return 1; }
    CurlPlatform pf; pf.dir = dir;
    App app(pf); app.prefetch = true;
    app.xtLog = [](const std::string &m) { std::cerr << m << "\n"; };
    bool ok = false;
    for (const auto &u : urls) { if (app.loadM3U(u) && app.xt.active) { ok = true; break; } std::cerr << "painel nao respondeu, tentando a proxima lista\n"; }
    if (!ok) { std::cerr << "nenhum painel Xtream respondeu: sem catalogo embutido\n"; return 2; }
    std::cerr << "categorias: " << app.list.channelCats.size() << " canais | " << app.list.movieCats.size() << " filmes | " << app.list.seriesCats.size() << " series\n";
    int n = 0;
    while (app.prefetching() && n++ < 600000) { app.prefetchTick(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); if (n % 5000 == 0) std::cerr << app.lastStatus << "\n"; }
    while (app.prefetchTick()) {}
    std::cerr << "itens: " << app.summaryXt() << "\n";
    // marca como "embutido" (hora = 1): vale sempre no app
    const std::string path = dir + "/kickiptv_xtitems.dat";
    std::ifstream in(path, std::ios::binary); std::string blob((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()); in.close();
    if (blob.compare(0, 4, "XI1\n") != 0) { std::cerr << "copia dos itens nao foi gravada\n"; return 3; }
    size_t p1 = blob.find('\n', 4), p2 = blob.find('\n', p1 + 1);
    blob = blob.substr(0, p1 + 1) + "1" + blob.substr(p2);
    std::ofstream out(path, std::ios::binary | std::ios::trunc); out.write(blob.data(), (std::streamsize)blob.size());
    std::cerr << "ok: " << blob.size() << " bytes\n";
    return 0;
}
