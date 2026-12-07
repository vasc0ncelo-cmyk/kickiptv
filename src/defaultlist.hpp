#pragma once
// Lista padrao do app: varias URLs em ordem. Se uma falhar, o app tenta a proxima.
//
// Onde fica o endereco:
//  1) Se o build gerar src/defaultlist_secret.hpp (segredo LIST_URL do GitHub), vale esse arquivo
//     como primeira URL (as demais continuam como fallback).
//  2) Senao usam-se as URLs abaixo.
#include <string>
#include <vector>

#if defined(__has_include)
#if __has_include("defaultlist_secret.hpp")
#include "defaultlist_secret.hpp"      // define: static const char *kSecretListUrl = "...";
#define KICKIPTV_HAS_SECRET_LIST 1
#endif
#endif

inline std::vector<std::string> defaultListUrls() {
    std::vector<std::string> u;
#ifdef KICKIPTV_HAS_SECRET_LIST
    if (kSecretListUrl && kSecretListUrl[0]) u.push_back(kSecretListUrl);
#endif
    // 1) painel XPlus
    u.push_back("http://main.xplus2-main.xyz:2095/get.php?username=xgwnU4CtjyV&password=RR0d6byooY&type=m3u_plus");
    // 2) painel Dirce (fallback)
    u.push_back("http://180381.sbs/get.php?username=Dirce0273&password=Sar5438&type=m3u_plus&output=ts");
    // remove duplicatas mantendo a ordem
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
