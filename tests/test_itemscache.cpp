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
    std::cout << "OK\n";
    return 0;
}
