// Copia local do catalogo (xtitems) DESLIGADA no app — teste valida so o caminho de rede.
#define main xt_main_unused
#include "test_xtream.cpp"
#undef main
#include <cassert>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

struct BlobFake : XtFake {
    std::map<std::string, std::string> blobs;
    std::string loadBlob(const std::string &n, size_t mx) override {
        auto it = blobs.find(n);
        return it == blobs.end() || it->second.size() > mx ? std::string() : it->second;
    }
    void saveBlob(const std::string &n, const std::string &d) override { blobs[n] = d; }
    std::vector<std::string> busyMsgs;
    void busy(const std::string &m) override { busyMsgs.push_back(m); }
};
static void drain(App &b) {
    int n = 0;
    while (b.prefetching() && n++ < 3000) {
        b.prefetchTick();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    while (b.prefetchTick()) {}
}
int main() {
    const std::string url =
        "http://180381.sbs/get.php?username=Dirce0273&password=Sar5438&type=m3u_plus&output=ts";
    BlobFake y;
    {
        App a(y);
        a.prefetch = true;
        assert(a.loadM3U(url));
        drain(a);
        assert(y.count("_streams") > 0 && a.list.movies.size() == 3);
        assert(a.list.channels.size() == 2);
        assert(a.list.seriesInfo.size() == 3);
    }
    {
        y.calls.clear();
        App b(y);
        b.prefetch = true;
        assert(b.loadM3U(url));
        drain(b);
        assert(b.list.movies.size() == 3);
    }
    {   // cópia local velha de categorias/itens NAO pode ser usada: tudo vem do painel (player_api.php)
        BlobFake z;
        z.blobs["xtcats"] = "XT1\nhttp://180381.sbs\tDirce0273\tSar5438\nM\t999\tCategoria Velha\n";
        z.blobs["xtitems"] = "XI1\nhttp://180381.sbs\tDirce0273\tSar5438\n1\n#\tM\t999\nFilme Velho\t\thttp://x/1.mp4\t0\t0\n";
        App c(z);
        assert(c.loadM3U(url));
        assert(z.count("get_live_categories") == 1 && z.count("get_vod_categories") == 1 && z.count("get_series_categories") == 1);
        assert(c.list.movieCats.size() == 3 && c.list.movieCats[0].name != "Categoria Velha");
        assert(c.fillAllCategoriesProgress());
        assert(z.count("_streams") > 0 && c.list.movies.size() == 3 && c.list.channels.size() == 2 && c.list.seriesInfo.size() == 3);
        for (auto &m : c.list.movies) assert(m.name != "Filme Velho");
        // a tela mostra "Carregando categorias 0/6" e sobe ate "6/6" (sem cache, as 3 abas baixam juntas)
        assert(!z.busyMsgs.empty()); { bool z0 = false; for (auto &m : z.busyMsgs) if (m.find("Carregando categorias 0/6") == 0) { z0 = true; break; } assert(z0); }
        int last = -1; bool mono = true;
        for (auto &m : z.busyMsgs) { if (m.find("Carregando categorias ") != 0) continue; int v = atoi(m.c_str() + 22); if (v < last) mono = false; last = v; }
        assert(mono && last == 6 && z.busyMsgs.back().find("prontas: 6/6") != std::string::npos);
    }
    {   // abrir so UMA categoria: pede category_id=, nunca o catalogo todo, e a UI so redesenha (thread de rede)
        BlobFake z;
        App c(z);
        assert(c.loadM3U(url));
        assert(z.count("_streams") == 0);                  // abrir a lista nao baixa catalogo nenhum
        assert(c.ensureCategory(Tab::Movies, 0));
        assert(z.count("get_vod_streams") == 1 && z.count("category_id=") >= 1);
        assert(c.list.movieCats[0].loaded && !c.list.movieCats[0].items.empty());
        assert(c.list.movieCats[1].unloaded());
    }
    std::cout << "OK\n";
    return 0;
}
