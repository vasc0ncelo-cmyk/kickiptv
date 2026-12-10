// Torrent -> HTTP: leitura dos links de torrent dos addons, servidor local e fluxo do Real-Debrid (API simulada)
#include <assert.h>
#include <stdio.h>
#include "../src/torrent2http.hpp"

int main() {
    // --- parse: torrent entra como opcao "torrent", link direto continua normal
    const char *body = R"({"streams":[
      {"name":"Torrentio\n1080p","title":"Filme.2024.1080p\n👤 120 💾 2.1 GB","infoHash":"0123456789abcdef0123456789abcdef01234567","fileIdx":2,
       "sources":["tracker:udp://tracker.example:80/announce","dht:0123456789abcdef0123456789abcdef01234567"]},
      {"name":"Sem seeds","title":"Filme.720p\n👤 0","infoHash":"ffffffffffffffffffffffffffffffffffffffff"},
      {"name":"Hash ruim","infoHash":"xyz"},
      {"name":"Direto","title":"Filme 1080p","url":"https://cdn.example/filme.mp4"}]})";
    std::vector<addons::StreamOpt> v; std::string err;
    assert(addons::parseStreams(body, false, "t", v, err));
    int nd = 0, nt = 0; const addons::StreamOpt *tor = nullptr;
    for (auto &s : v) { if (s.torrent) { nt++; if (s.infoHash[0] == '0') tor = &s; } else nd++; }
    assert(nd == 1 && nt == 2 && tor);
    assert(tor->fileIdx == 2 && tor->seeders == 120);
    assert(tor->trackers == "udp://tracker.example:80/announce\n");
    // --- servidor local
    assert(t2h::normServer("192.168.0.10") == "http://192.168.0.10:11470");
    assert(t2h::normServer(" http://pc:8080/ ") == "http://pc:8080");
    assert(t2h::normServer("   ").empty());
    const std::string su = t2h::serverUrl("http://pc:11470", *tor);
    assert(su == "http://pc:11470/0123456789abcdef0123456789abcdef01234567/2?tr=udp%3A%2F%2Ftracker.example%3A80%2Fannounce");
    assert(t2h::magnetOf(*tor).find("magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567&tr=") == 0);
    // --- Real-Debrid (em cache): addMagnet -> info(waiting) -> selectFiles -> info(downloaded) -> unrestrict
    int calls = 0; bool selected = false;
    t2h::Api rd = [&](bool post, const std::string &u, const std::string &b, std::string &o, int &st) {
        calls++; st = 200;
        if (u.find("/torrents/addMagnet") != std::string::npos) { assert(post && b.find("magnet=magnet%3A%3Fxt") == 0); o = R"({"id":"ABC123","uri":"x"})"; st = 201; }
        else if (u.find("/torrents/selectFiles/ABC123") != std::string::npos) { assert(post && b == "files=all"); selected = true; o = ""; st = 204; }
        else if (u.find("/torrents/info/ABC123") != std::string::npos)
            o = selected ? R"({"status":"downloaded","files":[{"id":1,"path":"/leia.txt","bytes":10,"selected":1},{"id":2,"path":"/a.mkv","bytes":500,"selected":1},{"id":3,"path":"/b.mkv","bytes":9000,"selected":1}],"links":["https://rd/l1","https://rd/l2","https://rd/l3"]})"
                         : R"({"status":"waiting_files_selection"})";
        else if (u.find("/unrestrict/link") != std::string::npos) { assert(post && b == "link=https%3A%2F%2Frd%2Fl3"); o = R"({"download":"https://dl.rd/x/b.mkv"})"; }
        else assert(!"url inesperada");
        return true;
    };
    std::string url, e;
    addons::StreamOpt noIdx = *tor; noIdx.fileIdx = -1;
    assert(t2h::rdResolve(rd, noIdx, nullptr, url, e) && url == "https://dl.rd/x/b.mkv");   // sem indice: maior video
    // --- Real-Debrid: fora do cache -> erro claro, token invalido -> erro
    t2h::Api nocache = [&](bool post, const std::string &u, const std::string &, std::string &o, int &st) {
        st = 200;
        if (u.find("addMagnet") != std::string::npos) { o = R"({"id":"Z9"})"; st = 201; }
        else if (u.find("selectFiles") != std::string::npos) st = 204;
        else o = R"({"status":"downloading"})";
        (void)post; return true;
    };
    assert(!t2h::rdResolve(nocache, noIdx, nullptr, url, e) && e.find("cache") != std::string::npos);
    t2h::Api bad = [&](bool, const std::string &, const std::string &, std::string &o, int &st) { st = 401; o = "{}"; return true; };
    assert(!t2h::rdResolve(bad, noIdx, nullptr, url, e) && e.find("invalido") != std::string::npos);
    // --- AllDebrid: upload -> status (pronto) -> unlock do maior video
    {
        bool deleted = false;
        t2h::Api ad = [&](bool post, const std::string &u, const std::string &b, std::string &o, int &st) {
            st = 200;
            if (u.find("/magnet/upload") != std::string::npos) { assert(post && b.find("magnets[]=magnet%3A%3Fxt") == 0); o = R"({"status":"success","data":{"magnets":[{"hash":"x","id":77,"ready":true}]}})"; }
            else if (u.find("/magnet/status") != std::string::npos && u.find("id=77") != std::string::npos)
                o = R"({"status":"success","data":{"magnets":{"id":77,"statusCode":4,"links":[{"link":"https://ad/l1","filename":"leia.txt","size":10},{"link":"https://ad/l2","filename":"b.mkv","size":9000}]}}})";
            else if (u.find("/link/unlock") != std::string::npos) { assert(!post && u.find("link=https%3A%2F%2Fad%2Fl2") != std::string::npos); o = R"({"status":"success","data":{"link":"https://dl.ad/b.mkv"}})"; }
            else if (u.find("/magnet/delete") != std::string::npos) deleted = true;
            else assert(!"url inesperada");
            return true;
        };
        assert(t2h::adResolve(ad, noIdx, nullptr, url, e) && url == "https://dl.ad/b.mkv" && !deleted);
        t2h::Api adNo = [&](bool, const std::string &u, const std::string &, std::string &o, int &st) {
            st = 200;
            if (u.find("/magnet/upload") != std::string::npos) o = R"({"status":"success","data":{"magnets":[{"id":5,"ready":false}]}})";
            else if (u.find("/magnet/status") != std::string::npos) o = R"({"status":"success","data":{"magnets":[{"id":5,"statusCode":1}]}})";
            else if (u.find("/magnet/delete") != std::string::npos) deleted = true;
            return true;
        };
        assert(!t2h::adResolve(adNo, noIdx, nullptr, url, e) && e.find("cache") != std::string::npos && deleted);
        t2h::Api adBad = [&](bool, const std::string &, const std::string &, std::string &o, int &st) { st = 401; o = R"({"status":"error","error":{"code":"AUTH_BAD_APIKEY","message":"x"}})"; return true; };
        assert(!t2h::adResolve(adBad, noIdx, nullptr, url, e) && e.find("invalida") != std::string::npos);
    }
    puts("OK");
    return 0;
}
