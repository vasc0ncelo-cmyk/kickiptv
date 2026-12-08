#include "../src/urlutil.hpp"
#include <cassert>
#include <iostream>
int main() {
    assert(urlExtension("http://180381.sbs/series/Dirce0273/Sar5438/585332.mp4") == "mp4");
    assert(urlExtension("http://h/a/b.MKV?x=1.ts") == "mkv");
    assert(urlExtension("http://h:80/user/pass/123") == "");
    assert(urlExtension("http://host.com") == "" && urlExtension("http://h/a.b/c") == "");
    assert(urlIsVideoFile("http://h/movie/u/p/1.mkv") && !urlIsVideoFile("http://h/live/u/p/1.ts") && !urlIsVideoFile("http://h/x.m3u8"));
    assert(xtreamHlsUrl("http://h:8080/live/u/p/123.ts") == "http://h:8080/live/u/p/123.m3u8");
    assert(xtreamHlsUrl("http://h/u/p/123") == "http://h/u/p/123.m3u8");
    assert(xtreamHlsUrl("http://h/u/p/123.ts?x=1") == "http://h/u/p/123.m3u8");
    assert(xtreamHlsUrl("http://h/u/p/123.m3u8").empty() && xtreamHlsUrl("http://h/movie/u/p/1.mp4").empty());
    assert(xtreamHlsUrl("http://h/canal/abc.ts").empty() && xtreamHlsUrl("http://h/u/p/abc").empty() && xtreamHlsUrl("http://h").empty());
    assert(vodContainerExt(std::string("\0\0\0\x20" "ftypisom", 12), "http://h/movie/u/p/1.mkv") == "mp4");   // o conteudo manda, nao o nome
    assert(vodContainerExt(std::string("\x1A\x45\xDF\xA3\x01", 5), "http://h/movie/u/p/1") == "mkv");
    assert(vodContainerExt(std::string("RIFF\0\0\0\0AVI LIST", 16), "http://h/x") == "avi");
    assert(vodContainerExt(std::string("\x47\x40\x00\x10", 4), "http://h/x") == "ts");
    assert(vodContainerExt("", "http://h/movie/u/p/1.mkv") == "mkv" && vodContainerExt("", "http://h/movie/u/p/1") == "mp4");
    assert(!urlIsVodMedia("http://h/live/u/p/12.ts") && !urlIsVodMedia("http://h/u/p/12") && !urlIsVodMedia("http://h/x.m3u8"));      // canal: sem pausa/seek
    assert(urlIsVodMedia("http://h/movie/u/p/1.mkv") && urlIsVodMedia("http://h/series/u/p/5") && urlIsVodMedia("http://h/get.mp4"));
    assert(urlIsStremioRef("stremio:movie/tt1") && !urlIsStremioRef("https://h/stremio:x") && urlIsVodMedia("stremio:series/tt1:1:2"));
    {   // link direto de addon (sem extensao): so vale como filme/serie depois de registrado
        const std::string u = "https://cdn.exemplo/download/abc123";
        assert(!urlIsVodMedia(u));
        urlMarkVod(u); urlMarkVod(u);
        assert(urlIsVodMedia(u) && urlIsMarkedVod(u) && !urlIsMarkedVod("https://cdn.exemplo/download/outro"));
        for (int i = 0; i < 40; i++) urlMarkVod("https://x/" + std::to_string(i));       // o registro nao cresce sem limite
        assert(urlVodRegistry().size() <= 16 && urlIsMarkedVod("https://x/39") && !urlIsMarkedVod(u));
    }
    std::cout << "OK\n";
}
