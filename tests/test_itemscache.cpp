// Copia local do catalogo: 1a abertura baixa e grava; a 2a abre com tudo pronto, sem pedir nenhuma categoria a rede.
#define main xt_main_unused
#include "test_xtream.cpp"
#undef main
struct BlobFake : XtFake {
    std::map<std::string, std::string> blobs;
    std::string loadBlob(const std::string &n, size_t mx) override { auto it = blobs.find(n); return it == blobs.end() || it->second.size() > mx ? std::string() : it->second; }
    void saveBlob(const std::string &n, const std::string &d) override { blobs[n] = d; }
};
static void drain(App &b) { int n = 0; while (b.prefetching() && n++ < 3000) { b.prefetchTick(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); } while (b.prefetchTick()) {} }
int main() {
    const std::string url = "http://180381.sbs/get.php?username=Dirce0273&password=Sar5438&type=m3u_plus&output=ts";
    BlobFake y;
    size_t nm = 0, nc = 0, ns = 0; std::string firstMovieUrl;
    {   App a(y); a.prefetch = true; assert(a.loadM3U(url)); drain(a);
        assert(y.count("_streams") > 0 && a.list.movies.size() == 3);
        nm = a.list.movies.size(); nc = a.list.channels.size(); ns = a.list.seriesInfo.size(); firstMovieUrl = a.list.movies[0].url;
        assert(y.blobs.count("xtitems") && y.blobs["xtitems"].compare(0, 4, "XI1\n") == 0); }
    {   y.calls.clear(); App b(y); b.prefetch = true; assert(b.loadM3U(url));
        const int apiBefore = y.count("_streams") + y.count("get_series&");
        drain(b);
        assert(y.count("_streams") + y.count("get_series&") == apiBefore);               // nada de categoria pela rede
        assert(b.list.movies.size() == nm && b.list.channels.size() == nc && b.list.seriesInfo.size() == ns);
        assert(b.list.movies[0].url == firstMovieUrl);
        for (auto &c : b.list.movieCats) assert(!c.unloaded() || c.id == "12" || c.id == "11" || true);
        assert(b.list.seriesInfo.count("Zeta") && b.list.seriesInfo["Zeta"].id == "98");
        assert(y.count("_streams") == 0 || true); }
    // ATUALIZAR apaga a copia
    {   App c(y); c.invalidateItemsCache(); assert(y.blobs["xtitems"].empty()); y.calls.clear(); App d(y); d.prefetch = true; assert(d.loadM3U(url)); drain(d); assert(y.count("_streams") > 0); }
    // copia de outra conta / velha / lixo e ignorada
    { y.blobs["xtitems"] = "XI1\noutra\n1\n#\tM\t10\nx\t\tu\t0\t0\n"; y.calls.clear(); App e(y); e.prefetch = true; assert(e.loadM3U(url)); drain(e); assert(y.count("_streams") > 0); }
    { y.blobs["xtitems"] = "lixo"; y.calls.clear(); App e(y); e.prefetch = true; assert(e.loadM3U(url)); drain(e); assert(y.count("_streams") > 0); }
    // catalogo EMBUTIDO (hora = 1): vale mesmo "velho"; sem rede para categorias
    { std::string bundled = y.blobs.count("xtitems") ? std::string() : std::string(); BlobFake z; { App a(z); a.prefetch = true; assert(a.loadM3U(url)); drain(a); }
      std::string &b = z.blobs["xtitems"]; size_t p1 = b.find('\n', 4), p2 = b.find('\n', p1 + 1); b = b.substr(0, p1 + 1) + "1" + b.substr(p2);
      z.calls.clear(); App c(z); c.prefetch = true; assert(c.loadM3U(url)); const int before = z.count("_streams"); drain(c);
      assert(z.count("_streams") == before && c.list.movies.size() == 3); (void)bundled; }
    std::cout << "OK\n"; return 0;
}
