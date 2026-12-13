#pragma once
#include <string>
#include <vector>

#if defined(__has_include)
#if __has_include("defaultlist_secret.hpp")
#include "defaultlist_secret.hpp"
#define KICKIPTV_HAS_SECRET_LIST 1
#endif
#endif

inline std::vector<std::string> defaultListUrls() {
    std::vector<std::string> u;
#ifdef KICKIPTV_HAS_SECRET_LIST
    if (kSecretListUrl && kSecretListUrl[0]) u.push_back(kSecretListUrl);
#endif
    u.push_back("http://claxys.info/get.php?username=marceloxt1&password=Fakk08932mg&type=m3u_plus&output=ts");   // lista padrao do app (vem inclusa)
    std::vector<std::string> out;
    for (auto &s : u) {
        bool seen = false;
        for (auto &o : out) if (o == s) { seen = true; break; }
        if (!seen && !s.empty()) out.push_back(std::move(s));
    }
    return out;
}

inline const char *defaultListUrl() {
    static std::string primary;
    if (primary.empty()) {
        auto all = defaultListUrls();
        primary = all.empty() ? std::string() : all.front();
    }
    return primary.c_str();
}
