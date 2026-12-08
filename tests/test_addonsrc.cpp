// Addons Stremio como fonte de Filmes e Series: categorias, paginas, episodios, detalhes e links de video.
#include "../src/app.hpp"
#include <cassert>
#include <iostream>

static const char *kMan =
    "{\"id\":\"x.cine\",\"name\":\"Cine\",\"types\":[\"movie\",\"series\"],\"resources\":[\"catalog\",\"meta\",\"stream\"],"
    "\"catalogs\":[{\"type\":\"movie\",\"id\":\"top\",\"name\":\"Popular\",\"extra\":[{\"name\":\"genre\",\"options\":[\"Action\",\"Comedy\"]},{\"name\":\"search\"},{\"name\":\"skip\"}]},"
    "{\"type\":\"series\",\"id\":\"top\",\"name\":\"Series Top\",\"extra\":[{\"name\":\"skip\"}]},"
    "{\"type\":\"movie\",\"id\":\"gen\",\"name\":\"Genero\",\"extra\":[{\"name\":\"genre\",\"isRequired\":true}]}]}";

static std::string cat(int n, int from, const char *type) {
    std::string s = "{\"metas\":[";
    for (int i = 0; i < n; i++)
        s += std::string(i ? "," : "") + "{\"id\":\"tt" + std::to_string(from + i) + "\",\"type\":\"" + type + "\",\"name\":\"T" + std::to_string(from + i) +
             "\",\"poster\":\"https://i/p.jpg\",\"releaseInfo\":\"2019\",\"imdbRating\":\"7.5\"}";
    return s + "]}";
}

int main() {
    struct P : Platform {
        bool httpGet(const std::string &, std::string &) override { return false; }
        int httpGetCapped(const std::string &url, std::string &b, size_t) override {
            auto has = [&](const char *x) { return url.find(x) != std::string::npos; };
            if (has("/manifest.json")) { b = kMan; return 200; }
            if (has("/catalog/movie/top/genre=Action")) { b = cat(1, 50, "movie"); return 200; }
            if (has("/catalog/movie/top/skip=2")) { b = cat(2, 2, "movie"); return 200; }
            if (has("/catalog/movie/top")) { b = cat(2, 0, "movie"); return 200; }
            if (has("/catalog/series/top")) { b = cat(2, 10, "series"); return 200; }
            if (has("/meta/series/tt10")) { b = "{\"meta\":{\"id\":\"tt10\",\"type\":\"series\",\"name\":\"T10\",\"videos\":[{\"id\":\"tt10:1:1\",\"title\":\"Piloto\",\"season\":1,\"episode\":1},{\"id\":\"tt10:1:2\",\"season\":1,\"episode\":2},{\"id\":\"tt10:0:1\",\"season\":0,\"episode\":1}]}}"; return 200; }
            if (has("/meta/movie/tt0")) { b = "{\"meta\":{\"id\":\"tt0\",\"type\":\"movie\",\"name\":\"T0\",\"description\":\"Sinopse\",\"runtime\":\"2h 28min\",\"genres\":[\"Acao\"]}}"; return 200; }
            if (has("/stream/movie/tt0")) { b = "{\"streams\":[{\"url\":\"https://cdn/a.mp4\",\"name\":\"A\"},{\"infoHash\":\"abc\"}]}"; return 200; }
            if (has("/stream/series/tt10:1:2")) return 500;
            return 404;
        }
        void play(const std::string &, const std::string &) override {}
        void requestText(const std::string &) override {}
        std::string loadSetting(const std::string &k) override { return k == "addons" ? "https://cine.example/manifest.json\n" : ""; }
    } p;
    App app(p);
    assert(!app.addonsPoll() && !app.addonMode && !app.lazyBrowse());
    app.addonsStart(0);
    for (int i = 0; i < 800 && !app.addonsPoll(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    assert(app.addonMode && app.lazyBrowse());
    assert(app.list.movieCats.size() == 3 && app.list.seriesCats.size() == 1);      // o catalogo com genero obrigatorio fica de fora
    assert(app.list.movieCats[0].unloaded());

    // categorias por genero (nome em portugues; o genero vai no endereco em ingles)
    assert(app.list.movieCats[1].name == "Ação" && app.list.movieCats[2].name == "Comédia");
    // filmes + paginacao
    assert(app.ensureCategory(Tab::Movies, 0));
    assert(app.list.movieCats[0].size() == 2 && app.list.movies.size() == 2);
    assert(app.list.movies[0].url == "stremio:movie/tt0" && app.list.movies[0].name == "T0 (2019)" && app.list.movies[0].rate10 == 75);
    assert(app.addonMore(Tab::Movies, app.list.movieCats[0].id));
    assert(app.list.movieCats[0].size() == 4);
    assert(!app.addonMore(Tab::Movies, app.list.movieCats[0].id));                  // 2a pagina nao tem mais (/skip=4 -> 404)

    assert(app.ensureCategory(Tab::Movies, 1) && app.list.movieCats[1].size() == 1 && app.list.movies.back().url == "stremio:movie/tt50");
    // detalhes do filme
    DetailMeta dm; assert(app.movieMeta(app.list.movies[0], dm));
    assert(dm.plot == "Sinopse" && dm.runtimeMin == 148);

    // series e episodios
    assert(app.ensureCategory(Tab::Series, 0));
    assert(app.list.seriesCats[0].series.size() == 2);
    const std::string sn = app.list.seriesCats[0].series[0];
    assert(app.ensureSeries(sn));
    auto &seasons = app.list.seriesTree[sn];
    assert(seasons.size() == 1 && seasons[1].size() == 2 && seasons[1][0].name == "Piloto" && seasons[1][1].url == "stremio:series/tt10:1:2");

    // links de video
    std::vector<addons::StreamOpt> o; std::string err;
    assert(app.addonResolve("stremio:movie/tt0", o, err) && o.size() == 1 && o[0].url == "https://cdn/a.mp4");
    assert(urlIsVodMedia(o[0].url));
    assert(!app.addonResolve("stremio:series/tt10:1:2", o, err) && !err.empty());   // addon falhou
    assert(!app.addonResolve("http://x/y.mp4", o, err));
    using addons::scoreStream;                                                       // PS4: 1080p/720p na frente, 4K e HEVC por ultimo
    assert(scoreStream("Filme 1080p") > scoreStream("Filme 720p") && scoreStream("Filme 720p") > scoreStream("Filme 480p"));
    assert(scoreStream("Filme 480p") > scoreStream("Filme 2160p 4K") && scoreStream("Filme 1080p") > scoreStream("Filme 1080p HEVC x265"));
    assert(scoreStream("Filme 1080p cam rip") < scoreStream("Filme 2160p"));
    // escolha da fonte: IPTV desliga os addons; Addons refaz as categorias; sem addon, volta ao normal
    app.srcMode = "iptv"; assert(!app.addonsPoll() && !app.addonMode);
    app.srcMode = "addons"; app.addonResetSig(); assert(app.addonsPoll() && app.addonMode && app.list.movieCats.size() == 3);
    app.addonMgr.remove(0); app.addonResetSig();
    assert(app.addonsPoll() && !app.addonMode && app.list.movieCats.empty() && !app.lazyBrowse());
    std::cout << "test_addonsrc OK\n";
    return 0;
}
