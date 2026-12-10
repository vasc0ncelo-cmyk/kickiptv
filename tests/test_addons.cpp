// Addons estilo Stremio, parte 1: link do manifest, arquivo salvo, leitura do manifest e download em segundo plano.
#include "../src/app.hpp"
#include <cassert>
#include <iostream>
#include <map>

using namespace addons;

static const char *kCinemeta =
    "{\"id\":\"com.linvo.cinemeta\",\"version\":\"3.0.0\",\"name\":\"Cinemeta\",\"description\":\"The official addon\","
    "\"resources\":[\"catalog\",{\"name\":\"meta\",\"types\":[\"series\",\"movie\"]}],\"types\":[\"movie\",\"series\",\"movie\"],"
    "\"catalogs\":[{\"type\":\"movie\",\"id\":\"top\",\"name\":\"Popular\",\"extra\":[{\"name\":\"genre\"}]},"
    "{\"type\":\"series\",\"id\":\"top\"},{\"type\":\"movie\"},{\"id\":\"x\"}],\"behaviorHints\":{\"configurable\":false}}";

template <class F> static bool waitFor(F f, int ms = 4000) {
    for (int i = 0; i < ms / 5; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    return f();
}
static bool allDone(Manager &m) { for (auto &i : m.snapshot()) if (i.state == Pending || i.state == Loading) return false; return true; }

int main() {
    // ---- link
    std::string u, e;
    assert(normalizeUrl("  stremio://V3-Cinemeta.Strem.io/manifest.json\n", u) && u == "https://v3-cinemeta.strem.io/manifest.json");
    assert(normalizeUrl("https://a.b/c/", u) && u == "https://a.b/c/manifest.json");
    assert(normalizeUrl("http://a.b", u) && u == "http://a.b/manifest.json");
    assert(normalizeUrl("https://a.b/cfg/MANIFEST.JSON?x=1#frag", u) && u == "https://a.b/cfg/MANIFEST.JSON?x=1");
    assert(normalizeUrl("https://a.b/cfg/?t=9", u) && u == "https://a.b/cfg/manifest.json?t=9");
    assert(!normalizeUrl("", u, &e) && !e.empty());
    assert(!normalizeUrl("ftp://a.b/manifest.json", u));
    assert(!normalizeUrl("a.b/manifest.json", u));
    assert(!normalizeUrl("https://", u) && !normalizeUrl("https:///manifest.json", u));
    assert(!normalizeUrl("https://user@a.b/manifest.json", u));
    assert(!normalizeUrl("https://a.b/a b/manifest.json", u));
    assert(!normalizeUrl("https://a.b/" + std::string(500, 'x'), u, &e) && e.find("longo") != std::string::npos);

    // ---- arquivo salvo
    {
        auto v = parseStored("# c\nhttps://a.b/manifest.json\r\n\nlixo\nstremio://c.d/x\nhttps://A.B/manifest.json\nftp://z\n");
        assert(v.size() == 2 && v[0] == "https://a.b/manifest.json" && v[1] == "https://c.d/x/manifest.json");
        assert(parseStored(serialize(v)) == v);
        assert(parseStored("").empty());
        std::string big; for (int i = 0; i < 40; i++) big += "https://h" + std::to_string(i) + ".x/manifest.json\n";
        assert(parseStored(big).size() == kMaxAddons);
    }

    // ---- manifest
    {
        Info i; std::string err;
        assert(parseManifest(kCinemeta, i, err));
        assert(i.id == "com.linvo.cinemeta" && i.name == "Cinemeta");
        assert(i.types.size() == 2 && i.types[0] == "movie" && i.types[1] == "series");
        assert(i.catalogs.size() == 2 && i.catalogs[0].name == "Popular" && i.catalogs[1].name == "top" && i.catalogs[1].type == "series");
        assert(!parseManifest("<html>erro</html>", i, err) && !err.empty());
        assert(!parseManifest("[1,2]", i, err));
        assert(!parseManifest("{\"name\":\"x\"}", i, err) && err.find("id") != std::string::npos);
        std::string cut(kCinemeta); cut.resize(cut.size() / 2);
        assert(!parseManifest(cut, i, err) && err.find("incompleto") != std::string::npos);   // cortado: nunca "meio addon"
        assert(parseManifest("{\"id\":12,\"types\":\"movie\"}", i, err) && i.id == "12" && i.name == "12" && i.types.empty());
        // campos enormes/controle sao limpos e limitados
        std::string m = "{\"id\":\"a\",\"name\":\"" + std::string(500, 'n') + "\\u0001x\",\"catalogs\":[";
        for (int k = 0; k < 200; k++) m += std::string(k ? "," : "") + "{\"type\":\"movie\",\"id\":\"c" + std::to_string(k) + "\"}";
        m += "]}";
        assert(parseManifest(m, i, err) && i.name.size() <= 80 && i.catalogs.size() == kMaxCatalogs);
        std::string acc = "{\"id\":\"a\",\"name\":\"" + std::string(79, 'a') + "\xC3\xA9\"}";     // 'é' cruza o limite de 80 bytes
        assert(parseManifest(acc, i, err) && i.name == std::string(79, 'a'));
    }

    // ---- gerenciador (rede e disco falsos)
    struct Io {
        std::mutex m; std::string store; int saves = 0;
        std::atomic<int> calls{0}, cur{0}, maxCur{0}; std::atomic<int> delayMs{0};
        std::map<std::string, std::pair<int, std::string>> srv;      // url -> status, corpo
        size_t lastCap = 0;
        void wire(Manager &mg) {
            mg.setIo([this] { std::lock_guard<std::mutex> l(m); return store; },
                     [this](const std::string &s) { std::lock_guard<std::mutex> l(m); store = s; saves++; },
                     [this](const std::string &url, std::string &body, size_t cap) {
                         int c = ++cur; int o = maxCur.load(); while (c > o && !maxCur.compare_exchange_weak(o, c)) {}
                         calls++; lastCap = cap;
                         for (int i = 0; i < delayMs.load() / 5; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
                         auto it = srv.find(url); int st = 0;
                         if (it != srv.end()) { st = it->second.first; body = it->second.second; }
                         cur--; return st;
                     });
        }
    };
    {
        Io io; io.srv["https://a.x/manifest.json"] = {200, kCinemeta};
        io.srv["https://b.x/manifest.json"] = {404, ""};
        io.srv["https://c.x/manifest.json"] = {200, "<html>login</html>"};
        io.srv["https://d.x/manifest.json"] = {200, std::string(kMaxManifest + 5000, ' ')};
        io.delayMs = 150;
        std::vector<std::string> logs; std::mutex lm;          // declarados ANTES do gerenciador: ele pode logar ate ser destruido
        Manager mg; io.wire(mg);
        mg.log = [&](const std::string &s) { std::lock_guard<std::mutex> l(lm); logs.push_back(s); };
        mg.start(0);
        std::string err;
        auto t0 = std::chrono::steady_clock::now();
        assert(mg.add("https://a.x/manifest.json", err));
        assert(mg.add("https://b.x", err));
        assert(mg.add("https://c.x", err));
        assert(mg.add("https://d.x", err));
        assert(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(100));        // adicionar nao espera a rede
        assert(!mg.add("stremio://a.x/manifest.json", err) && err.find("ja") != std::string::npos);   // repetido
        assert(!mg.add("ftp://x", err));
        assert(mg.count() == 4 && io.saves == 4);
        assert(waitFor([&] { return allDone(mg); }));
        auto s = mg.snapshot();
        assert(s[0].state == Ready && s[0].id == "com.linvo.cinemeta" && s[0].catalogs.size() == 2);
        assert(s[1].state == Failed && s[1].error.find("404") != std::string::npos);
        assert(s[2].state == Failed && s[2].error.find("manifest") != std::string::npos);
        assert(s[3].state == Failed && s[3].error.find("grande") != std::string::npos);
        assert(io.maxCur >= 1 && io.maxCur <= 3);                // no maximo 3 downloads ao mesmo tempo
        assert(io.lastCap == kMaxManifest);                      // a plataforma recebe o limite de memoria
        { std::lock_guard<std::mutex> l(lm); bool ok = false; for (auto &x : logs) { assert(x.find("/manifest.json") == std::string::npos); if (x.rfind("addon-ok a.x", 0) == 0) ok = true; } assert(ok); }
        // salvo: um novo gerenciador le o mesmo arquivo
        Manager m2; io.wire(m2); io.delayMs = 0; m2.start(0);
        assert(m2.count() == 4 && m2.snapshot()[1].url == "https://b.x/manifest.json");
        assert(waitFor([&] { return allDone(m2); }));
        // remover salva; nao mexe nos outros
        assert(mg.remove(1) && mg.count() == 3 && mg.snapshot()[1].url == "https://c.x/manifest.json" && !mg.remove(9));
        assert(parseStored(io.store).size() == 3);
        // baixar de novo
        int before = io.calls; mg.refreshAll();
        assert(waitFor([&] { return allDone(mg) && io.calls >= before + 3; }));
        assert(mg.snapshot()[0].state == Ready);
    }
    {   // sem resposta: tenta 2 vezes e mostra o motivo
        Io io; Manager mg; io.wire(mg); mg.start(0);
        std::string err; assert(mg.add("https://sem.x", err));
        assert(waitFor([&] { return allDone(mg); }));
        assert(mg.snapshot()[0].state == Failed && mg.snapshot()[0].error.find("sem resposta") != std::string::npos && io.calls == 2);
    }
    {   // limites: quantidade e tamanho do arquivo
        Io io; Manager mg; io.wire(mg); mg.start(0);
        std::string err; int ok = 0;
        for (int i = 0; i < 40; i++) if (mg.add("https://h" + std::to_string(i) + ".x/" + std::string(150, 'p'), err)) ok++;
        assert(ok >= 10 && ok <= (int)kMaxAddons && mg.count() == (size_t)ok && io.store.size() <= kMaxStore);
        assert(parseStored(io.store).size() == (size_t)ok);      // tudo que foi aceito volta inteiro ao reabrir
        mg.stop(5);   // espera terminar: o Io de teste some ao fim do bloco
    }
    {   // fechar o app com uma consulta de rede em andamento nao trava
        Io io; io.delayMs = 600; Manager *mg = new Manager; io.wire(*mg); mg->start(0);
        std::string err; mg->add("https://lento.x", err);
        assert(waitFor([&] { return mg->busy(); }, 500));
        auto t0 = std::chrono::steady_clock::now(); delete mg;
        assert(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(500));
        std::this_thread::sleep_for(std::chrono::milliseconds(2500));      // a thread solta termina sozinha sem cair (2 tentativas de 600 ms + pausa)
    }
    {   // remover enquanto baixa: o resultado e descartado
        Io io; io.delayMs = 200; io.srv["https://a.x/manifest.json"] = {200, kCinemeta};
        Manager mg; io.wire(mg); mg.start(0);
        std::string err; mg.add("https://a.x", err);
        assert(waitFor([&] { return mg.snapshot()[0].state == Loading; }, 1000));
        assert(mg.remove(0) && mg.count() == 0);
        assert(waitFor([&] { return !mg.busy(); }, 2000) && mg.count() == 0);
    }

    // ---- integracao no App (plataforma falsa)
    {
        struct P : Platform {
            std::string store = "https://a.x/manifest.json\n"; std::atomic<int> capped{0};
            bool httpGet(const std::string &, std::string &) override { return false; }
            int httpGetCapped(const std::string &url, std::string &b, size_t) override { capped++; if (url.find("a.x") != std::string::npos) { b = kCinemeta; return 200; } return 404; }
            void play(const std::string &, const std::string &) override {}
            void requestText(const std::string &) override {}
            std::string loadSetting(const std::string &k) override { return k == "addons" ? store : ""; }
            void saveSetting(const std::string &k, const std::string &v) override { if (k == "addons") store = v; }
        } p;
        App app(p);
        assert(app.addonMgr.count() == 0);
        app.addonsStart(0);
        assert(app.addonMgr.count() == 1);
        assert(app.addonAdd("https://b.x") && !app.addonAdd("nada") && app.lastStatus.find("Addon") != std::string::npos);
        assert(waitFor([&] { return allDone(app.addonMgr); }));
        auto s = app.addonMgr.snapshot();
        assert(s[0].state == Ready && s[0].name == "Cinemeta" && s[1].state == Failed);
        assert(p.store.find("https://b.x/manifest.json") != std::string::npos);
        // plataforma padrao (sem httpGetCapped proprio) usa httpGet
        struct Q : Platform { bool httpGet(const std::string &, std::string &b) override { b = "x"; return true; } void play(const std::string &, const std::string &) override {} void requestText(const std::string &) override {} } q;
        std::string b; assert(q.httpGetCapped("u", b, 10) == 200 && b == "x");
    }
    std::cout << "test_addons OK\n";
    return 0;
}
