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
    u.push_back("http://newfalcon3.online/get.php?username=4589627553&password=8739466112&type=m3u_plus&output=mpegts");   // lista padrao do app (vem inclusa)
    // Ordem: MainBR costuma responder melhor; XPlus (porta 2095) por ultimo
    u.push_back("http://c.mainbr.xyz/get.php?username=196495&password=513428&type=m3u_plus&output=ts");
    u.push_back("http://180381.sbs/get.php?username=Dirce0273&password=Sar5438&type=m3u_plus&output=ts");
    u.push_back("http://main.xplus2-main.xyz:2095/get.php?username=xgwnU4CtjyV&password=RR0d6byooY&type=m3u_plus");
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
