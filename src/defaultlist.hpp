#pragma once
// Lista padrao do app: e a UNICA lista (o menu nao tem mais "adicionar lista"; so "atualizar").
//
// Onde fica o endereco:
//  1) Se o build gerar src/defaultlist_secret.hpp (o workflow faz isso a partir do segredo LIST_URL do GitHub), vale esse arquivo.
//     Assim o usuario/senha NAO ficam no codigo publico do repositorio.
//  2) Senao vale o endereco abaixo (troque aqui se nao usar o segredo).
#if defined(__has_include)
#if __has_include("defaultlist_secret.hpp")
#include "defaultlist_secret.hpp"      // define: static const char *kSecretListUrl = "...";
#define KICKIPTV_HAS_SECRET_LIST 1
#endif
#endif

inline const char *defaultListUrl() {
#ifdef KICKIPTV_HAS_SECRET_LIST
    return kSecretListUrl;
#else
    return "http://main.xplus2-main.xyz:2095/get.php?username=xgwnU4CtjyV&password=RR0d6byooY&type=m3u_plus";
#endif
}
