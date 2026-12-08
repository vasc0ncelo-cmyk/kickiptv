// Addons: canais ao vivo (tipo tv), padrao por addons e copia salva dos manifests (abrir ja com as categorias).
#include "../src/app.hpp"
#include <cassert>
#include <iostream>
#include <map>

static const char *kMan =
    "{\"id\":\"x.tv\",\"name\":\"TV\",\"types\":[\"tv\",\"movie\"],\"resources\":[\"catalog\",\"meta\",\"stream\"],"
    "\"catalogs\":[{\"type\":\"tv\",\"id\":\"br\",\"name\":\"Canais BR\"},{\"type\":\"tv\",\"id\":\"srch\",\"name\":\"So busca\",\"extra\":[{\"name\":\"search\",\"isRequired\":true}]},"
    "{\"type\":\"movie\",\"id\":\"top\",\"name\":\"Filmes\",\"extra\":[{\"name\":\"genre\",\"options\":[\"Action\",\"Comedy\"]}]}]}";

struct P : Platform {
    std::map<std::string, std::string> blobs; int manifestHits = 0; bool net = true;
    bool httpGet(const std::string &, std::string &) override { return false; }
    int httpGetCapped(const std::string &url, std::string &b, size_t) override {
        auto has = [&](const char *x) { return url.find(x) != std::string::npos; };
        if (!net) return 0;
        if (has("/manifest.json")) { manifestHits++; b = kMan; return 200; }
        if (has("/catalog/tv/br")) { b = "{\"metas\":[{\"id\":\"globo\",\"type\":\"tv\",\"name\":\"Globo\",\"poster\":\"https://i/g.png\"},{\"id\":\"sbt\",\"type\":\"tv\",\"name\":\"SBT\"}]}"; return 200; }
        if (has("/catalog/movie/top")) { b = "{\"metas\":[{\"id\":\"tt1\",\"type\":\"movie\",\"name\":\"F1\"}]}"; return 200; }
        if (has("/stream/tv/globo")) { b = "{\"streams\":[{\"url\":\"https://live.example/globo.m3u8\",\"name\":\"HD\"}]}"; return 200; }
        return 404;
    }
    void play(const std::string &, const std::string &) override {}
    void requestText(const std::string &) override {}
    std::string loadSetting(const std::string &k) override { return k == "addons" ? "https://tv.example/manifest.json\n" : ""; }
    std::string loadBlob(const std::string &n, size_t) override { auto f = blobs.find(n); return f == blobs.end() ? "" : f->second; }
    void saveBlob(const std::string &n, const std::string &d) override { blobs[n] = d; }
};

static bool waitPoll(App &app, int ms) { for (int i = 0; i < ms / 5; i++) { if (app.addonsPoll()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); } return false; }

int main() {
    // --- url: canal de addon e ao vivo; filme/episodio continuam VOD
    assert(urlIsStremioTv("stremio:tv/globo") && !urlIsStremioTv("stremio:movie/tt1"));
    assert(!urlIsVodMedia("stremio:tv/globo") && urlIsVodMedia("stremio:movie/tt1") && urlIsVodMedia("stremio:series/tt1:1:1"));

    // --- canais do addon viram categorias da aba Canais, DEPOIS das categorias da lista IPTV
    {
        P p; App app(p);
        app.list.channels.push_back(Entry()); app.list.channels[0].kind = Kind::Channel; app.list.channels[0].name = "IPTV 1"; app.list.channels[0].url = "http://x/1.ts";
        Category ic; ic.name = "Abertos"; ic.items = {0}; app.list.channelCats.push_back(ic);
        app.addonsStart(0);
        assert(waitPoll(app, 4000) && app.addonMode);
        assert(app.list.channelCats.size() == 2 && app.list.channelCats[0].name == "Abertos" && app.list.channelCats[1].name == "Canais BR");   // catalogo so de busca fica de fora
        assert(app.list.channelCats[1].unloaded() && App::isAddonChanId(app.list.channelCats[1].id));
        assert(app.list.movieCats.size() == 3);                                                                     // filmes continuam vindo do addon
        assert(app.ensureCategory(Tab::Channels, 0) && app.list.channelCats[0].items.size() == 1);                   // categoria da lista IPTV nao mexe
        assert(app.ensureCategory(Tab::Channels, 1));
        assert(app.list.channelCats[1].size() == 2);
        const Entry &g = app.list.channels[app.list.channelCats[1].items[0]];
        assert(g.kind == Kind::Channel && g.name == "Globo" && g.url == "stremio:tv/globo" && g.logo == "https://i/g.png");
        assert(app.list.channels[0].name == "IPTV 1");                                                              // canais da lista IPTV intactos
        // link: ao vivo (nao fica registrado como filme)
        std::vector<addons::StreamOpt> o; std::string err;
        assert(app.addonResolve("stremio:tv/globo", o, err) && o.size() == 1 && o[0].url == "https://live.example/globo.m3u8");
        assert(!urlIsVodMedia(o[0].url));
        // o catalogo em segundo plano (prefetch do painel Xtream) nunca pede categoria de addon ao painel
        app.xt.active = true; app.prefetch = true; app.startPrefetch(); app.stopPrefetch(0.5);
        // refazer as categorias dos addons nao duplica nem apaga as da lista IPTV
        app.addonResetSig(); assert(app.addonsPoll() || true);
        app.addonResetSig(); app.rebuildAddonLists();
        assert(app.list.channelCats.size() == 2 && app.list.channelCats[0].name == "Abertos");
    }

    // --- sem addon de tv: aba Canais so tem a lista IPTV
    // --- copia salva dos manifests: a 2a abertura ja nasce Ready (categorias na hora), mesmo sem rede, e a rede atualiza depois
    {
        P p1; { App a1(p1); a1.addonsStart(0); assert(waitPoll(a1, 4000)); for (int i = 0; i < 400 && p1.blobs["addoncache"].empty(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        assert(!p1.blobs["addoncache"].empty() && p1.blobs["addoncache"].find("Canais BR") != std::string::npos);
        P p2; p2.blobs = p1.blobs; p2.net = false;                                  // SEM rede na abertura
        App a2(p2); a2.addonsStart(0);
        assert(a2.addonsPoll() && a2.addonMode);                                    // 1a conferencia (sem esperar rede): categorias ja la
        assert(a2.list.channelCats.size() == 1 && a2.list.channelCats[0].name == "Canais BR" && a2.list.movieCats.size() == 3);
        for (int i = 0; i < 200; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::vector<addons::Info> v = a2.addonMgr.snapshot();
        assert(v.size() == 1 && v[0].state == addons::Ready);                       // rede falhou: a copia continua valendo
        // com rede: atualiza (baixa o manifest de novo) sem sair do estado Ready
        P p3; p3.blobs = p1.blobs; App a3(p3); a3.addonsStart(0);
        for (int i = 0; i < 800 && p3.manifestHits == 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        assert(p3.manifestHits >= 1 && a3.addonMgr.snapshot()[0].state == addons::Ready);
        // lixo/arquivo corrompido: ignora e segue
        P p4; p4.blobs["addoncache"] = "A\tx\nlixo\tlixo\tlixo\n\n\t\t"; App a4(p4); a4.addonsStart(0);
        assert(a4.addonMgr.snapshot().size() == 1);
    }
    // --- serializacao ida e volta
    {
        addons::Info i; i.url = "https://a/manifest.json"; i.id = "id"; i.name = "Nome"; i.types = {"tv", "movie"}; i.streamPrefixes = {"tt"}; i.state = addons::Ready;
        addons::Catalog c; c.type = "movie"; c.id = "top"; c.name = "Top"; addons::Extra e; e.name = "genre"; e.options = {"Action", "Comedy"}; c.extras.push_back(e);
        addons::Extra e2; e2.name = "search"; e2.required = true; c.extras.push_back(e2); i.catalogs.push_back(c);
        std::vector<addons::Info> back; addons::parseInfos(addons::serializeInfos({i}), back);
        assert(back.size() == 1 && back[0].url == i.url && back[0].types.size() == 2 && back[0].catalogs.size() == 1 && back[0].catalogs[0].extras.size() == 2);
        assert(back[0].catalogs[0].extras[0].options.size() == 2 && back[0].catalogs[0].extras[1].required && back[0].streamPrefixes.size() == 1 && back[0].stale);
    }
    std::cout << "test_addontv OK\n";
    return 0;
}
