#pragma once
// Stub minimo dos addons estilo Stremio. O codigo de app.hpp ja desabilita o uso real
// (addonsStart retorna cedo). Este header so existe para o build e os testes de PC compilarem.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace addons {

enum { Pending = 0, Loading = 1, Ready = 2, Failed = 3 };

constexpr size_t kMaxCache = 2 * 1024 * 1024;

using Fetch = std::function<bool(const std::string &url, std::string &body, size_t cap)>;

struct Extra {
    std::string name;
    std::vector<std::string> options;
    bool required = false;
};

struct Catalog {
    std::string type;   // "movie" | "series" | "tv"
    std::string id;
    std::string name;
    std::vector<Extra> extras;

    bool supports(const std::string &feat) const {
        for (const auto &e : extras) if (e.name == feat) return true;
        return false;
    }
    const Extra *extra(const std::string &feat) const {
        for (const auto &e : extras) if (e.name == feat) return &e;
        return nullptr;
    }
};

struct Item {
    std::string id;
    std::string name;
    std::string poster;
    std::string description;
    std::string imdbRating;
    std::string releaseInfo;
};

struct CatalogPage {
    std::vector<Item> items;
    int nextSkip = 0;
    bool more = false;
};

struct Video {
    std::string id;
    std::string title;
    int season = 0;
    int episode = 0;
};

struct Meta {
    std::string description;
    std::string background;
    std::string poster;
    std::string imdbRating;
    std::string runtime;
    std::string releaseInfo;
    std::vector<std::string> genres;
    std::vector<Video> videos;
};

struct StreamOpt {
    std::string url;
    std::string name;
    std::string title;
    std::string infoHash;   // hex 40 chars quando for magnet/torrent
    std::string trackers;   // um tracker por linha
    int fileIdx = 0;
    int score = 0;
    bool torrent = false;
    std::string hdrs;       // cabecalhos HTTP que o link exige (vazio = nenhum)
};

struct Info {
    std::string url;
    std::string name;
    int state = Pending;
    bool hasCatalog = false;
    bool hasMeta = false;
    bool hasStream = false;
    std::vector<Catalog> catalogs;
    std::vector<std::string> metaPrefixes;
    std::vector<std::string> types;
    std::vector<std::string> streamTypes;
};

inline std::string hostOf(const std::string &url) {
    size_t a = url.find("://");
    if (a == std::string::npos) a = 0; else a += 3;
    size_t b = url.find_first_of("/?:#", a);
    return b == std::string::npos ? url.substr(a) : url.substr(a, b - a);
}

inline std::string pctEncode(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

inline bool idHasPrefix(const std::vector<std::string> &prefixes, const std::string &id) {
    if (prefixes.empty()) return true;
    for (const auto &p : prefixes) if (id.compare(0, p.size(), p) == 0) return true;
    return false;
}

inline bool streamServes(const Info &a, const std::string & /*type*/, const std::string &id) {
    return a.state == Ready && a.hasStream && idHasPrefix(a.metaPrefixes, id);
}

struct Manager {
    std::function<void(const std::string &)> log;

    void setIo(std::function<std::string()> /*load*/,
               std::function<void(const std::string &)> /*save*/,
               Fetch /*fetch*/) {}
    void setCacheIo(std::function<std::string()> /*load*/,
                    std::function<void(const std::string &)> /*save*/) {}
    void start(int /*delayMs*/ = 0) {}
    unsigned version() const { return 0; }
    bool get(size_t /*idx*/, Info &out) const { out = Info{}; return false; }
    bool find(const std::string & /*url*/, Info &out) const { out = Info{}; return false; }
    std::vector<Info> snapshot() const { return {}; }
    bool add(const std::string & /*link*/, std::string &err) {
        err = "Addons desabilitados";
        return false;
    }
};

struct Service {
    std::function<void(const std::string &)> log;

    void setFetch(Fetch /*f*/) {}
    unsigned version() const { return 0; }
    int state(const std::string & /*key*/) const { return Failed; }

    // genre e o 7o argumento opcional usado em app.hpp
    bool requestCatalog(const Info & /*a*/, const Catalog & /*c*/,
                        const std::string & /*search*/, int /*skip*/,
                        std::string & /*key*/, std::string &err,
                        const std::string & /*genre*/ = std::string()) {
        err = "Addons desabilitados";
        return false;
    }
    bool requestMeta(const Info & /*a*/, const std::string & /*type*/,
                     const std::string & /*id*/, std::string & /*key*/,
                     std::string &err) {
        err = "Addons desabilitados";
        return false;
    }
    bool requestStream(const Info & /*a*/, const std::string & /*type*/,
                       const std::string & /*id*/, std::string & /*key*/,
                       std::string &err) {
        err = "Addons desabilitados";
        return false;
    }
    int catalogGet(const std::string & /*key*/, CatalogPage &out, std::string &err) {
        out = CatalogPage{};
        err = "Addons desabilitados";
        return Failed;
    }
    int metaGet(const std::string & /*key*/, Meta &out, std::string &err) {
        out = Meta{};
        err = "Addons desabilitados";
        return Failed;
    }
    int streamGet(const std::string & /*key*/, std::vector<StreamOpt> &out, std::string &err) {
        out.clear();
        err = "Addons desabilitados";
        return Failed;
    }
};

}  // namespace addons
