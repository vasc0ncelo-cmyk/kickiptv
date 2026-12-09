// Addons estilo Stremio, parte 2: enderecos de /catalog e /meta, leitura das respostas e servico em segundo plano.
#include "../src/app.hpp"
#include <cassert>
#include <iostream>
#include <map>

using namespace addons;

static const char *kManifest =
    "{\"id\":\"com.linvo.cinemeta\",\"name\":\"Cinemeta\",\"types\":[\"movie\",\"series\"],"
    "\"resources\":[\"catalog\",{\"name\":\"meta\",\"types\":[\"series\",\"movie\"],\"idPrefixes\":[\"tt\"]},\"stream\"],"
    "\"catalogs\":[{\"type\":\"movie\",\"id\":\"top\",\"name\":\"Popular\",\"extra\":[{\"name\":\"genre\",\"isRequired\":false},{\"name\":\"search\"},{\"name\":\"skip\"}]},"
    "{\"type\":\"series\",\"id\":\"genres\",\"name\":\"Generos\",\"extra\":[{\"name\":\"genre\",\"isRequired\":true}]},"
    "{\"type\":\"movie\",\"id\":\"old\",\"name\":\"Antigo\",\"extraSupported\":[\"search\",\"skip\"],\"extraRequired\":[]},"
    "{\"type\":\"movie\",\"id\":\"plain\",\"name\":\"Simples\"}]}";

static Info addonFrom(const char *manifest, const std::string &url) {
    Info a; std::string err;
    bool ok = parseManifest(manifest, a, err); assert(ok);
    a.url = url; a.state = Ready;
    return a;
}

static std::string catalogJson(int n, int from = 0) {
    std::string s = "{\"metas\":[";
    for (int i = 0; i < n; i++)
        s += std::string(i ? "," : "") + "{\"id\":\"tt" + std::to_string(from + i) + "\",\"type\":\"movie\",\"name\":\"Filme " + std::to_string(from + i) +
             "\",\"poster\":\"https://img/p" + std::to_string(from + i) + ".jpg\",\"releaseInfo\":\"2020\",\"imdbRating\":8.5,\"description\":\"d\"}";
    return s + "]}";
}

template <class F> static bool waitFor(F f, int ms = 4000) {
    for (int i = 0; i < ms / 5; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    return f();
}
static bool done(Service &s, const std::string &k) { int st = s.state(k); return st == Ready || st == Failed; }

int main() {
    const std::string url = "https://v3-cinemeta.strem.io/manifest.json";
    Info a = addonFrom(kManifest, url);

    // ---- manifest: extras e recursos (parte 1 estendida)
    assert(a.hasCatalog && a.hasMeta && a.metaPrefixes.size() == 1 && a.metaPrefixes[0] == "tt");
    assert(a.catalogs.size() == 4);
    assert(a.catalogs[0].supports("search") && a.catalogs[0].supports("skip") && a.catalogs[0].supports("genre") && !a.catalogs[0].extra("genre")->required);
    assert(a.catalogs[1].extra("genre")->required && !a.catalogs[1].supports("search"));
    assert(a.catalogs[2].supports("search") && a.catalogs[2].supports("skip"));        // formato antigo
    assert(a.catalogs[3].extras.empty());
    { Info b = addonFrom("{\"id\":\"x\",\"resources\":[\"stream\"],\"catalogs\":[]}", url); assert(!b.hasCatalog && !b.hasMeta); }
    { Info b = addonFrom("{\"id\":\"x\",\"catalogs\":[]}", url); assert(b.hasCatalog && b.hasMeta); }   // sem lista de recursos: assume que sim
    { Info b = addonFrom("{\"id\":\"x\",\"idPrefixes\":[\"kitsu\"],\"resources\":[\"meta\"]}", url); assert(b.hasMeta && b.metaPrefixes.size() == 1 && b.metaPrefixes[0] == "kitsu"); }

    // ---- enderecos
    std::string base, q;
    assert(splitManifestUrl("https://h/cfg/manifest.json?x=1", base, q) && base == "https://h/cfg" && q == "?x=1");
    assert(!splitManifestUrl("https://h/outro.json", base, q));
    assert(pctEncode("a b/c:d&e=é") == "a%20b%2Fc%3Ad%26e%3D%C3%A9" && pctEncode("tt0111161") == "tt0111161");
    std::string u, err;
    assert(buildCatalogUrl(a, a.catalogs[0], {}, u, err) && u == "https://v3-cinemeta.strem.io/catalog/movie/top.json");
    assert(buildCatalogUrl(a, a.catalogs[0], {{"search", "matrix reloaded"}}, u, err) && u == "https://v3-cinemeta.strem.io/catalog/movie/top/search=matrix%20reloaded.json");
    assert(buildCatalogUrl(a, a.catalogs[0], {{"genre", "Action"}, {"skip", "100"}}, u, err) && u == "https://v3-cinemeta.strem.io/catalog/movie/top/genre=Action&skip=100.json");
    assert(!buildCatalogUrl(a, a.catalogs[3], {{"search", "x"}}, u, err) && err.find("search") != std::string::npos);       // nao declarou busca
    assert(!buildCatalogUrl(a, a.catalogs[1], {}, u, err) && err.find("genre") != std::string::npos);                      // obrigatorio faltando
    assert(buildCatalogUrl(a, a.catalogs[1], {{"genre", "Drama"}}, u, err));
    assert(!buildCatalogUrl(a, a.catalogs[0], {{"sea&rch", "x"}}, u, err));
    assert(!buildCatalogUrl(a, a.catalogs[0], {{"search", ""}}, u, err));
    { Info c = addonFrom(kManifest, "https://h/CONFIG/manifest.json?k=1"); assert(buildCatalogUrl(c, c.catalogs[0], {{"skip", "20"}}, u, err) && u == "https://h/CONFIG/catalog/movie/top/skip=20.json?k=1"); }
    assert(buildMetaUrl(a, "movie", "tt0111161", u, err) && u == "https://v3-cinemeta.strem.io/meta/movie/tt0111161.json");
    assert(buildMetaUrl(a, "series", "kitsu:1/2", u, err) == false && err.find("id") != std::string::npos);      // fora do idPrefixes
    { Info c = addonFrom("{\"id\":\"x\"}", url); assert(buildMetaUrl(c, "series", "kitsu:1/2", u, err) && u == "https://v3-cinemeta.strem.io/meta/series/kitsu%3A1%2F2.json"); }
    { Info c = addonFrom("{\"id\":\"x\",\"resources\":[\"catalog\"]}", url); assert(!buildMetaUrl(c, "movie", "tt1", u, err) && !c.hasMeta); }
    assert(!buildMetaUrl(a, "movie", "", u, err) && !buildMetaUrl(a, "movie", std::string(300, 't'), u, err));

    // ---- catalogo: leitura
    {
        CatalogPage p;
        assert(parseCatalog(catalogJson(3), false, "movie", p, err) && p.items.size() == 3 && p.items[1].name == "Filme 1" && p.items[1].poster == "https://img/p1.jpg" && p.items[2].imdbRating == "8.5");
        assert(!parseCatalog("<html>", false, "movie", p, err) && !err.empty());
        assert(!parseCatalog("{\"x\":1}", false, "movie", p, err));
        std::string cut = catalogJson(50); cut.resize(cut.size() / 2);
        assert(!parseCatalog(cut, false, "movie", p, err) && err.find("incompleta") != std::string::npos);      // conexao caiu: erro
        assert(parseCatalog(cut, true, "movie", p, err) && p.truncated && p.items.size() > 10 && p.items.size() < 50);   // passou do limite: o que veio inteiro
        for (auto &it : p.items) assert(it.name.rfind("Filme ", 0) == 0 && !it.name.empty());
        assert(parseCatalog(catalogJson(300), false, "movie", p, err) && p.items.size() == kMaxItems);          // limite de itens
        assert(parseCatalog("{\"metas\":[{\"id\":\"a\",\"poster\":\"javascript:x\"},{\"name\":\"sem id\"},7,{\"id\":\"b\",\"name\":\"B\",\"type\":\"series\"}]}", false, "movie", p, err)
               && p.items.size() == 2 && p.items[0].poster.empty() && p.items[0].type == "movie" && p.items[0].name == "a" && p.items[1].type == "series");
        assert(parseCatalog("{\"metas\":[]}", false, "movie", p, err) && p.items.empty());
    }
    // ---- meta: leitura
    {
        Meta m;
        std::string j = "{\"meta\":{\"id\":\"tt1\",\"type\":\"series\",\"name\":\"Dark\",\"poster\":\"https://p\",\"background\":\"https://b\",\"logo\":\"ftp://x\","
                        "\"description\":\"desc\",\"releaseInfo\":\"2017-2020\",\"runtime\":\"60 min\",\"imdbRating\":\"8.7\",\"genres\":[\"Drama\",\"Sci-Fi\"],"
                        "\"cast\":[\"A\",\"B\"],\"director\":\"C\",\"videos\":[{\"id\":\"tt1:1:1\",\"title\":\"Segredos\",\"season\":1,\"episode\":1,\"released\":\"2017-12-01T00:00:00.000Z\"},"
                        "{\"id\":\"tt1:1:2\",\"name\":\"Mentiras\",\"season\":\"1\",\"number\":2},{\"title\":\"sem id\"}]}}";
        assert(parseMeta(j, false, "series", "tt1", m, err));
        assert(m.name == "Dark" && m.poster == "https://p" && m.logo.empty() && m.genres.size() == 2 && m.director.size() == 1 && m.cast.size() == 2);
        assert(m.videos.size() == 2 && m.videos[0].season == 1 && m.videos[0].episode == 1 && m.videos[1].title == "Mentiras" && m.videos[1].season == 1 && m.videos[1].episode == 2);
        assert(!parseMeta("{\"meta\":null}", false, "movie", "tt9", m, err) && err.find("nao tem") != std::string::npos);
        assert(!parseMeta("{}", false, "movie", "tt9", m, err) && !parseMeta("nao e json", false, "movie", "tt9", m, err));
        assert(parseMeta("{\"meta\":{\"name\":\"X\"}}", false, "movie", "tt9", m, err) && m.id == "tt9" && m.type == "movie" && m.videos.empty());
        // serie enorme: so os primeiros 2000 episodios ficam; cortado no meio entra o que veio inteiro
        std::string big = "{\"meta\":{\"id\":\"s\",\"name\":\"Longa\",\"videos\":[";
        for (int i = 0; i < 3000; i++) big += std::string(i ? "," : "") + "{\"id\":\"s:1:" + std::to_string(i) + "\",\"title\":\"Ep " + std::to_string(i) + "\",\"season\":1,\"episode\":" + std::to_string(i) + "}";
        big += "]}}";
        assert(parseMeta(big, false, "series", "s", m, err) && m.videos.size() == kMaxVideos && !m.truncated);
        std::string cut = big.substr(0, big.size() / 3);
        assert(!parseMeta(cut, false, "series", "s", m, err));
        assert(parseMeta(cut, true, "series", "s", m, err) && m.truncated && m.name == "Longa" && m.videos.size() > 100 && m.videos.back().title.rfind("Ep ", 0) == 0);
    }

    // ---- servico (rede falsa)
    struct Net {
        std::mutex m; std::vector<std::string> urls; std::atomic<int> cur{0}, maxCur{0}, delayMs{0}; size_t lastCap = 0;
        std::map<std::string, std::pair<int, std::string>> srv;
        Fetch fn() {
            return [this](const std::string &url, std::string &body, size_t cap) {
                int c = ++cur; int o = maxCur.load(); while (c > o && !maxCur.compare_exchange_weak(o, c)) {}
                { std::lock_guard<std::mutex> l(m); urls.push_back(url); lastCap = cap; }
                for (int i = 0; i < delayMs.load() / 5; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
                int st = 0;
                { std::lock_guard<std::mutex> l(m); auto it = srv.find(url); if (it != srv.end()) { st = it->second.first; body = it->second.second; } }
                cur--; return st;
            };
        }
        size_t calls() { std::lock_guard<std::mutex> l(m); return urls.size(); }
    };
    const std::string B = "https://v3-cinemeta.strem.io";
    {
        Net net; net.delayMs = 120;
        net.srv[B + "/catalog/movie/top.json"] = {200, catalogJson(5)};
        net.srv[B + "/catalog/movie/top/skip=5.json"] = {200, catalogJson(5, 5)};
        net.srv[B + "/catalog/movie/top/search=matrix.json"] = {200, catalogJson(2, 900)};
        net.srv[B + "/meta/movie/tt1.json"] = {200, "{\"meta\":{\"id\":\"tt1\",\"name\":\"Um\"}}"};
        net.srv[B + "/meta/movie/tt404.json"] = {404, ""};
        net.srv[B + "/meta/movie/tt2.json"] = {200, "{\"meta\":null}"};
        std::vector<std::string> logs; std::mutex lm;
        Service sv; sv.setFetch(net.fn());
        sv.log = [&](const std::string &s) { std::lock_guard<std::mutex> l(lm); logs.push_back(s); };
        std::string k1, k2, k3, km;
        auto t0 = std::chrono::steady_clock::now();
        assert(sv.requestCatalog(a, a.catalogs[0], "", 0, k1, err));
        assert(sv.requestCatalog(a, a.catalogs[0], "", 5, k2, err));
        assert(sv.requestCatalog(a, a.catalogs[0], "matrix", 0, k3, err));
        assert(sv.requestMeta(a, "movie", "tt1", km, err));
        assert(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(100));      // pedir nao espera a rede
        assert(sv.state(k1) >= Pending && sv.state("nao existe") == -1);
        assert(waitFor([&] { return done(sv, k1) && done(sv, k2) && done(sv, k3) && done(sv, km); }));
        CatalogPage p; Meta m;
        assert(sv.catalogGet(k1, p, err) == Ready && p.items.size() == 5 && p.skip == 0 && p.nextSkip == 5 && p.more);
        assert(sv.catalogGet(k2, p, err) == Ready && p.items[0].id == "tt5" && p.skip == 5 && p.nextSkip == 10);
        assert(sv.catalogGet(k3, p, err) == Ready && p.items.size() == 2 && p.items[0].id == "tt900");
        assert(sv.metaGet(km, m, err) == Ready && m.name == "Um");
        assert(sv.metaGet(k1, m, err) == -1 && sv.catalogGet(km, p, err) == -1);              // chave de outra especie
        assert(net.maxCur >= 1 && net.maxCur <= kWorkers);                                      // no maximo kWorkers consultas ao mesmo tempo
        assert(net.lastCap == kMaxCatalogBody || net.lastCap == kMaxMetaBody);
        // guardado: pedir de novo nao baixa de novo
        size_t before = net.calls(); std::string again;
        assert(sv.requestCatalog(a, a.catalogs[0], "", 0, again, err) && again == k1);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        assert(net.calls() == before);
        // erros: 404 e "meta": null
        std::string ke, kn;
        assert(sv.requestMeta(a, "movie", "tt404", ke, err) && sv.requestMeta(a, "movie", "tt2", kn, err));
        assert(waitFor([&] { return done(sv, ke) && done(sv, kn); }));
        std::string e1, e2;
        assert(sv.metaGet(ke, m, e1) == Failed && e1.find("404") != std::string::npos);
        assert(sv.metaGet(kn, m, e2) == Failed && e2.find("nao tem") != std::string::npos);
        // falhou: so tenta de novo depois do intervalo
        before = net.calls();
        assert(sv.requestMeta(a, "movie", "tt404", ke, err));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        assert(net.calls() == before && sv.state(ke) == Failed);
        std::this_thread::sleep_for(std::chrono::milliseconds(kRetryAfterMs));
        assert(sv.requestMeta(a, "movie", "tt404", ke, err));
        assert(waitFor([&] { return net.calls() > before; }));
        // validacao no pedido (sem rede)
        before = net.calls();
        std::string kx;
        assert(!sv.requestCatalog(a, a.catalogs[3], "x", 0, kx, err) && err.find("search") != std::string::npos);
        assert(!sv.requestCatalog(a, a.catalogs[0], "   ", 0, kx, err) && err.find("vazia") != std::string::npos);
        assert(!sv.requestCatalog(a, a.catalogs[3], "", 5, kx, err));                          // sem skip declarado
        assert(!sv.requestCatalog(a, a.catalogs[1], "", 0, kx, err));                          // genre obrigatorio
        assert(!sv.requestMeta(a, "movie", "xx9", kx, err));                                   // fora do idPrefixes
        assert(net.calls() == before);
        { std::lock_guard<std::mutex> l(lm); bool ok1 = false, ok2 = false; for (auto &x : logs) { assert(x.find("/catalog/") == std::string::npos && x.find("/meta/") == std::string::npos); if (x.rfind("addon-catalogo-ok v3-cinemeta.strem.io itens=5", 0) == 0) ok1 = true; if (x.rfind("addon-meta-falhou", 0) == 0) ok2 = true; } assert(ok1 && ok2); }
        sv.stop(2);
    }
    {   // limites de memoria: poucas respostas guardadas e fila curta
        Net net; net.delayMs = 40;
        Service sv; sv.setFetch(net.fn());
        std::string k, err2;
        for (int i = 0; i < 20; i++) {
            std::string id = "tt" + std::to_string(i);
            net.srv[B + "/meta/movie/" + id + ".json"] = {200, "{\"meta\":{\"id\":\"" + id + "\"}}"};
        }
        std::vector<std::string> keys;
        for (int i = 0; i < 20; i++) { assert(sv.requestMeta(a, "movie", "tt" + std::to_string(i), k, err2)); keys.push_back(k); std::this_thread::sleep_for(std::chrono::milliseconds(60)); }
        assert(waitFor([&] { return !sv.busy(); }));
        assert(sv.cached() <= kMaxCachedMetas);
        Meta m; assert(sv.metaGet(keys.back(), m, err2) == Ready && m.id == "tt19");         // o mais novo continua; os antigos sairam
        assert(sv.state(keys.front()) == -1);
        // rajada: so cabe uma fila curta; o pedido mais novo e o que importa
        Net net2; net2.delayMs = 300; Service s2; s2.setFetch(net2.fn());
        std::vector<std::string> ks;
        for (int i = 0; i < 20; i++) { net2.srv[B + "/meta/movie/tt" + std::to_string(i) + ".json"] = {200, "{\"meta\":{\"id\":\"x\"}}"}; s2.requestMeta(a, "movie", "tt" + std::to_string(i), k, err2); ks.push_back(k); }
        assert(waitFor([&] { return done(s2, ks.back()); }, 3000));
        assert(s2.cached() <= kMaxQueue + kWorkers + 1);
        s2.stop(3); sv.stop(1);
    }
    {   // resposta acima do limite: corpo cortado entra so com o que veio inteiro
        Net net; Service sv; sv.setFetch(net.fn());
        std::string cut = catalogJson(300); cut.resize(cut.size() * 2 / 3);
        net.srv[B + "/catalog/movie/top.json"] = {200, cut};
        std::string k, err2; assert(sv.requestCatalog(a, a.catalogs[0], "", 0, k, err2));
        assert(waitFor([&] { return done(sv, k); }));
        CatalogPage p;
        // abaixo do limite de corpo: resposta cortada pela rede = erro (nunca meia lista como se fosse inteira)
        assert(sv.catalogGet(k, p, err2) == Failed && err2.find("incompleta") != std::string::npos);
        sv.stop(2);
    }
    {   // fechar o app com consulta em andamento nao trava
        Net net; net.delayMs = 700; Service *sv = new Service; sv->setFetch(net.fn());
        std::string k, err2; sv->requestMeta(a, "movie", "tt1", k, err2);
        assert(waitFor([&] { return sv->busy(); }, 500));
        auto t0 = std::chrono::steady_clock::now(); delete sv;
        assert(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(600));
        std::this_thread::sleep_for(std::chrono::milliseconds(2500));
    }

    // ---- integracao no App
    {
        struct P : Platform {
            bool httpGet(const std::string &, std::string &) override { return false; }
            int httpGetCapped(const std::string &url, std::string &b, size_t) override {
                if (url.find("/manifest.json") != std::string::npos) { b = kManifest; return 200; }
                if (url.find("/catalog/movie/top") != std::string::npos) { b = catalogJson(3); return 200; }
                if (url.find("/meta/") != std::string::npos) { b = "{\"meta\":{\"id\":\"tt7\",\"name\":\"Sete\"}}"; return 200; }
                return 404;
            }
            void play(const std::string &, const std::string &) override {}
            void requestText(const std::string &) override {}
            std::string loadSetting(const std::string &k) override { return k == "addons" ? "https://v3-cinemeta.strem.io/manifest.json\n" : ""; }
        } p;
        App app(p);
        std::string key;
        assert(!app.addonCatalog(0, 0, "", 0, key));                    // antes de carregar o manifest
        app.addonsStart(0);
        assert(waitFor([&] { addons::Info i; return app.addonMgr.get(0, i) && i.state == addons::Ready; }));
        assert(app.addonCatalog(0, 0, "", 0, key));
        assert(waitFor([&] { return done(app.addonSvc, key); }));
        CatalogPage pg; std::string err2;
        assert(app.addonSvc.catalogGet(key, pg, err2) == Ready && pg.items.size() == 3);
        assert(!app.addonCatalog(0, 9, "", 0, key) && app.lastStatus.find("Addon") != std::string::npos);
        assert(!app.addonCatalog(0, 3, "oi", 0, key));                  // catalogo sem busca
        std::string km; assert(app.addonMeta(0, "movie", "tt7", km));
        assert(waitFor([&] { return done(app.addonSvc, km); }));
        Meta mt; assert(app.addonSvc.metaGet(km, mt, err2) == Ready && mt.name == "Sete");
        assert(!app.addonMeta(5, "movie", "tt7", km));
    }
    std::cout << "test_addoncat OK\n";
    return 0;
}
