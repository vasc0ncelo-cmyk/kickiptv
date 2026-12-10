#pragma once
// Torrent -> HTTP. O PS4 nao baixa torrent: o link vira HTTP por um destes caminhos
//   1) Real-Debrid (conta do usuario, token da API): so funciona para torrents que ja estao em cache no servico (resposta quase imediata);
//   2) servidor de torrent na rede local (ex.: Stremio Server): http://IP:11470/<infoHash>/<arquivo>
// Independente de plataforma: a chamada HTTP entra por callback (testavel no PC).
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <functional>
#include <string>
#include <thread>
#include <chrono>
#include "json.hpp"
#include "addoncat.hpp"

namespace t2h {

inline std::string pct(const std::string &s) {
    static const char *hx = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else { o += '%'; o += hx[c >> 4]; o += hx[c & 15]; }
    }
    return o;
}
// "192.168.0.10", "http://192.168.0.10:11470/" -> "http://192.168.0.10:11470" ("" se invalido)
inline std::string normServer(std::string t) {
    size_t a = t.find_first_not_of(" \t\r\n"), b = t.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    t = t.substr(a, b - a + 1);
    if (t.compare(0, 7, "http://") != 0 && t.compare(0, 8, "https://") != 0) t = "http://" + t;
    while (!t.empty() && t.back() == '/') t.pop_back();
    const size_t hs = t.find("://") + 3;
    if (t.find('/', hs) != std::string::npos) t = t.substr(0, t.find('/', hs));        // so host:porta
    if (t.size() <= hs) return "";
    for (unsigned char c : t) if (c <= 32 || c == 127) return "";
    if (t.find(':', hs) == std::string::npos) t += ":11470";                          // porta padrao do Stremio Server
    return t;
}
inline std::vector<std::string> trackerList(const addons::StreamOpt &so) {
    std::vector<std::string> v; size_t st = 0;
    while (st < so.trackers.size()) { size_t e = so.trackers.find('\n', st); if (e == std::string::npos) e = so.trackers.size(); if (e > st) v.push_back(so.trackers.substr(st, e - st)); st = e + 1; }
    return v;
}
inline std::string magnetOf(const addons::StreamOpt &so) {
    std::string m = "magnet:?xt=urn:btih:" + so.infoHash;
    for (auto &t : trackerList(so)) m += "&tr=" + pct(t);
    return m;
}
// Servidor local (Stremio Server): GET <base>/<infoHash>/<indice do arquivo>?tr=...  (-1 = o servidor escolhe o maior arquivo)
inline std::string serverUrl(const std::string &base, const addons::StreamOpt &so) {
    std::string u = base + "/" + so.infoHash + "/" + std::to_string(so.fileIdx >= 0 ? so.fileIdx : -1);
    bool first = true;
    for (auto &t : trackerList(so)) { u += first ? "?tr=" : "&tr="; u += pct(t); first = false; }
    return u;
}

// Chamada HTTP: post=true -> POST com corpo form-urlencoded; devolve true se houve resposta (status em st).
using Api = std::function<bool(bool post, const std::string &url, const std::string &body, std::string &out, int &st)>;

inline bool isVideoName(std::string p) {
    for (auto &c : p) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    static const char *ext[] = {".mkv", ".mp4", ".avi", ".m4v", ".mov", ".ts", ".webm", ".wmv", ".mpg", ".mpeg"};
    for (auto e : ext) { size_t l = strlen(e); if (p.size() > l && p.compare(p.size() - l, l, e) == 0) return true; }
    return false;
}

// Real-Debrid. tick() true = cancelar. Devolve o link HTTP direto (ja "unrestricted").
inline bool rdResolve(const Api &api, const addons::StreamOpt &so, const std::function<bool()> &tick, std::string &url, std::string &err) {
    const std::string base = "https://api.real-debrid.com/rest/1.0";
    std::string out; int st = 0;
    if (!api(true, base + "/torrents/addMagnet", "magnet=" + pct(magnetOf(so)), out, st)) { err = "Real-Debrid sem resposta"; return false; }
    if (st == 401 || st == 403) { err = "Token do Real-Debrid invalido ou conta sem premium"; return false; }
    if (st != 200 && st != 201) { err = "Real-Debrid recusou o torrent (HTTP " + std::to_string(st) + ")"; return false; }
    Json j; std::string id;
    if (jsonParse(out, j) && j.isObj()) id = j.str("id");
    if (id.empty() || id.size() > 64) { err = "Real-Debrid: resposta inesperada"; return false; }
    for (char c : id) if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) { err = "Real-Debrid: id invalido"; return false; }
    bool selected = false;
    Json info;
    for (int i = 0; i < 24; i++) {
        if (tick && tick()) { err = "Cancelado"; return false; }
        if (!api(false, base + "/torrents/info/" + id, "", out, st) || st != 200 || !jsonParse(out, info) || !info.isObj()) { err = "Real-Debrid: nao consegui ler o torrent"; return false; }
        const std::string state = info.str("status");
        if (state == "waiting_files_selection" && !selected) {
            api(true, base + "/torrents/selectFiles/" + id, "files=all", out, st); selected = true;
        } else if (state == "downloaded") break;
        else if (state == "magnet_error" || state == "error" || state == "virus" || state == "dead") { err = "Real-Debrid: torrent com erro (" + state + ")"; return false; }
        else if (state == "downloading" || state == "queued" || state == "compressing" || state == "uploading") {
            err = "Esse torrent nao esta em cache no Real-Debrid (demoraria para baixar)"; return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        if (i == 23) { err = "Real-Debrid demorou demais"; return false; }
    }
    // escolhe o arquivo: o indicado pelo addon, senao o maior video; os links vem na ordem dos arquivos selecionados
    const Json *files = info.get("files"), *links = info.get("links");
    if (!links || !links->isArr() || links->arr.empty()) { err = "Real-Debrid: torrent sem links"; return false; }
    size_t pick = 0;
    if (files && files->isArr()) {
        std::vector<size_t> selIdx; double best = -1; size_t bestRank = 0;
        for (size_t k = 0; k < files->arr.size(); k++) {
            const Json &f = files->arr[k];
            if (!f.isObj() || f.num("selected", 0) < 0.5) continue;
            const size_t rank = selIdx.size(); selIdx.push_back(k);
            const bool wanted = so.fileIdx >= 0 && (int)k == so.fileIdx;
            const double sz = f.num("bytes", 0) + (wanted ? 1e15 : 0) + (isVideoName(f.str("path")) ? 1e12 : 0);
            if (sz > best) { best = sz; bestRank = rank; }
        }
        pick = bestRank;
    }
    if (pick >= links->arr.size()) pick = 0;
    const std::string link = links->arr[pick].type == Json::Str ? links->arr[pick].s : "";
    if (link.empty()) { err = "Real-Debrid: link vazio"; return false; }
    if (!api(true, base + "/unrestrict/link", "link=" + pct(link), out, st) || st != 200) { err = "Real-Debrid nao liberou o link (HTTP " + std::to_string(st) + ")"; return false; }
    Json u;
    if (!jsonParse(out, u) || !u.isObj()) { err = "Real-Debrid: resposta inesperada"; return false; }
    url = u.str("download");
    if (url.compare(0, 8, "https://") != 0 && url.compare(0, 7, "http://") != 0) { err = "Real-Debrid: sem link de download"; return false; }
    return true;
}

// AllDebrid (API v4). Mesma ideia do Real-Debrid: so aceita torrent que ja esta em cache (statusCode 4 = pronto). Chave no cabecalho Bearer.
inline std::string adError(const Json &j, const char *def) {
    const Json *e = j.get("error");
    std::string code = e && e->isObj() ? e->str("code") : std::string();
    if (code.compare(0, 4, "AUTH") == 0) return "Chave do AllDebrid invalida ou bloqueada";
    if (code.find("PREMIUM") != std::string::npos) return "AllDebrid: a conta precisa estar premium (invalida)";
    if (code.empty()) return def;
    return "AllDebrid recusou: " + code;
}
inline bool adResolve(const Api &api, const addons::StreamOpt &so, const std::function<bool()> &tick, std::string &url, std::string &err) {
    const std::string base = "https://api.alldebrid.com/v4", ag = "agent=KickIPTV";
    std::string out; int st = 0; Json j;
    if (!api(true, base + "/magnet/upload?" + ag, "magnets[]=" + pct(magnetOf(so)), out, st)) { err = "AllDebrid sem resposta"; return false; }
    if (!jsonParse(out, j) || !j.isObj()) { err = "AllDebrid: resposta inesperada (HTTP " + std::to_string(st) + ")"; return false; }
    if (j.str("status") != "success") { err = adError(j, "AllDebrid recusou o torrent"); return false; }
    const Json *d = j.get("data"), *ms = d ? d->get("magnets") : nullptr;
    const Json *m0 = ms && ms->isArr() && !ms->arr.empty() ? &ms->arr[0] : nullptr;
    if (!m0 || !m0->isObj()) { err = "AllDebrid: resposta inesperada"; return false; }
    if (m0->get("error")) { const Json *e = m0->get("error"); err = "AllDebrid: " + (e && e->isObj() ? e->str("message") : std::string("torrent recusado")); return false; }
    long long id = (long long)m0->num("id", 0);
    if (id <= 0) { err = "AllDebrid: id invalido"; return false; }
    const std::string ids = std::to_string(id);
    auto drop = [&]() { std::string o2; int s2 = 0; api(false, base + "/magnet/delete?" + ag + "&id=" + ids, "", o2, s2); };   // nao deixa torrent parado na conta
    Json info; bool ready = false;
    for (int i = 0; i < 6; i++) {
        if (tick && tick()) { err = "Cancelado"; drop(); return false; }
        Json r;
        if (!api(false, base + "/magnet/status?" + ag + "&id=" + ids, "", out, st) || !jsonParse(out, r) || !r.isObj() || r.str("status") != "success") { err = "AllDebrid: nao consegui ler o torrent"; return false; }
        const Json *dd = r.get("data"), *mm = dd ? dd->get("magnets") : nullptr;
        const Json *m = mm && mm->isArr() ? (mm->arr.empty() ? nullptr : &mm->arr[0]) : mm;      // objeto (id pedido) ou lista
        if (!m || !m->isObj()) { err = "AllDebrid: resposta inesperada"; return false; }
        const int code = (int)m->num("statusCode", -1);
        if (code == 4) { info = *m; ready = true; break; }
        if (code >= 5) { err = "AllDebrid: torrent com erro (codigo " + std::to_string(code) + ")"; drop(); return false; }
        if (i >= 1 || code == 0 || code == 1 || code == 2 || code == 3) { err = "Esse torrent nao esta em cache no AllDebrid (demoraria para baixar)"; drop(); return false; }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    if (!ready) { err = "Esse torrent nao esta em cache no AllDebrid (demoraria para baixar)"; drop(); return false; }
    const Json *links = info.get("links");
    if (!links || !links->isArr() || links->arr.empty()) { err = "AllDebrid: torrent sem links"; return false; }
    size_t pick = 0; double best = -1;
    for (size_t k = 0; k < links->arr.size(); k++) {
        const Json &l = links->arr[k];
        if (!l.isObj()) continue;
        const double sz = l.num("size", 0) + (isVideoName(l.str("filename")) ? 1e12 : 0) + (so.fileIdx >= 0 && (int)k == so.fileIdx ? 1e15 : 0);
        if (sz > best) { best = sz; pick = k; }
    }
    const std::string link = links->arr[pick].str("link");
    if (link.empty()) { err = "AllDebrid: link vazio"; return false; }
    if (!api(false, base + "/link/unlock?" + ag + "&link=" + pct(link), "", out, st)) { err = "AllDebrid nao liberou o link"; return false; }
    Json u;
    if (!jsonParse(out, u) || !u.isObj() || u.str("status") != "success") { err = u.isObj() ? adError(u, "AllDebrid nao liberou o link") : "AllDebrid: resposta inesperada"; return false; }
    const Json *ud = u.get("data");
    url = ud && ud->isObj() ? ud->str("link") : std::string();
    if (url.compare(0, 8, "https://") != 0 && url.compare(0, 7, "http://") != 0) { err = "AllDebrid: sem link de download"; return false; }
    return true;
}

}  // namespace t2h
