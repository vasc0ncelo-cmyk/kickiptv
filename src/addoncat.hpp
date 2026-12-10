#pragma once
// Addons estilo Stremio - PARTES 2 e 3: consumir /catalog/... (com busca e paginacao), /meta/... e /stream/... em SEGUNDO PLANO.
//  - Montagem do endereco do protocolo Stremio: {base}/catalog/{tipo}/{id}[/{extra}].json e {base}/meta/{tipo}/{id}.json.
//  - Uma thread so (prioridade baixa), uma consulta por vez; a tela pede e depois pergunta "ja chegou?" (nunca espera a rede).
//  - Memoria: corpo da resposta com limite, no maximo 100 itens por pagina, 2000 episodios por meta e poucas respostas guardadas
//    (as mais antigas saem). Resposta maior que o limite entra cortada (so o que veio inteiro), nunca estoura a RAM.
//  - Stream (parte 3): so entram links http/https DIRETOS (campo "url"); torrent (infoHash), YouTube e links que exigem cabecalhos especiais ficam de fora.
//  - NAO toca nada: so entrega a lista de links, ja em ordem de qualidade. Usa o manifest lido na Parte 1 (addons.hpp).
// Independente de plataforma: a rede entra como funcao (testavel no PC).
#include "addons.hpp"
#include <deque>
#include <map>
#include <utility>

namespace addons {

static const size_t kMaxCatalogBody = 384 * 1024;      // pagina de catalogo: 100 itens ocupam ~60 KB
static const size_t kMaxMetaBody = 768 * 1024;         // meta com episodios (series longas passam de 300 KB)
static const size_t kMaxItems = 100;                   // itens guardados por pagina
static const size_t kMaxVideos = 2000;                 // episodios guardados por meta
static const size_t kMaxCachedCatalogs = 16;           // paginas de catalogo na memoria
static const size_t kMaxCachedMetas = 6;
static const size_t kMaxStreamBody = 256 * 1024;       // resposta de /stream
static const size_t kMaxStreams = 40;
static const size_t kMaxTorrents = 24;                // torrents guardados por addon (Torrentio manda ~500)                  // links guardados por addon
static const size_t kMaxStreamUrl = 2000;              // links de debrid com token passam de 500 caracteres
static const size_t kMaxCachedStreams = 16;
static const size_t kMaxQueue = 12;                    // pedidos esperando (o mais antigo sai quando chega um novo: vale o que a tela quer agora)
static const int kRetryAfterMs = 3000;                 // pedir de novo algo que falhou: so depois disso
static const int kWorkers = 4;                         // consultas de rede ao mesmo tempo

// Item de um catalogo (lista de filmes/series)
struct Item {
    std::string id, type, name, poster, releaseInfo, imdbRating, description;
};
struct CatalogPage {
    std::vector<Item> items;
    int skip = 0;            // de onde esta pagina comecou
    int nextSkip = 0;        // skip da proxima pagina (skip + itens guardados)
    bool more = false;       // o catalogo aceita skip e esta pagina trouxe itens: vale pedir a proxima
    bool truncated = false;  // a resposta passou do limite de memoria e veio cortada
};

struct StreamOpt {           // um link de video entregue por um addon
    std::string url, name, title, addon;
    bool torrent = false;    // link de TORRENT (sem url): so toca depois de convertido em HTTP (Real-Debrid ou servidor de torrent)
    std::string infoHash;    // 40 hex (minusculo)
    std::string trackers;    // trackers do torrent, um por linha
    int fileIdx = -1;        // arquivo dentro do torrent (-1 = nao informado)
    int seeders = 0;
    std::string hdrs;        // cabecalhos exigidos pelo link (behaviorHints.proxyHeaders.request): "Nome: valor\n..." (vazio = nenhum)
    int score = 0;           // maior = melhor (resolucao; versao de cinema/camera perde pontos)
};
struct Video {               // episodio (series)
    std::string id, title, released;
    int season = 0, episode = 0;
};
struct Meta {
    std::string id, type, name, poster, background, logo, description, releaseInfo, runtime, imdbRating;
    std::vector<std::string> genres, cast, director;
    std::vector<Video> videos;
    bool truncated = false;
};

// ---------------------------------------------------------------------------------------------------------------------
// Enderecos

// Codifica para uso num caminho/parametro (tudo menos letras, numeros e - _ . ~ vira %XX).
inline std::string pctEncode(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

// "https://host/cfg/manifest.json?x=1" -> base "https://host/cfg", query "?x=1"
inline bool splitManifestUrl(const std::string &manifestUrl, std::string &base, std::string &query) {
    std::string u = manifestUrl;
    query.clear();
    size_t q = u.find('?');
    if (q != std::string::npos) { query = u.substr(q); u.resize(q); }
    if (!endsWithNoCase(u, "/manifest.json")) return false;
    u.resize(u.size() - strlen("/manifest.json"));
    if (u.find("://") == std::string::npos) return false;
    base = u;
    return true;
}

inline bool badToken(const std::string &s, size_t maxLen) {
    if (s.empty() || s.size() > maxLen) return true;
    for (unsigned char c : s) if (c < 32 || c == 127) return true;
    return false;
}

// Endereco de uma pagina do catalogo. 'extra' = pares nome/valor (search, skip, genre...) na ordem em que vao no endereco.
// Confere o que o catalogo declarou: parametro desconhecido e parametro obrigatorio faltando viram erro (em vez de uma consulta que o addon recusaria).
inline bool buildCatalogUrl(const Info &a, const Catalog &c, const std::vector<std::pair<std::string, std::string>> &extra, std::string &url, std::string &err) {
    if (!a.hasCatalog) { err = "este addon nao tem catalogos"; return false; }
    std::string base, query;
    if (!splitManifestUrl(a.url, base, query)) { err = "link do addon invalido"; return false; }
    if (badToken(c.type, 32) || badToken(c.id, 64)) { err = "catalogo invalido"; return false; }
    std::string ex;
    for (auto &kv : extra) {
        if (badToken(kv.first, 32) || kv.first.find_first_of("=&/?#") != std::string::npos) { err = "parametro invalido"; return false; }
        if (!c.supports(kv.first)) { err = "este catalogo nao aceita '" + kv.first + "'"; return false; }
        if (kv.second.empty()) { err = "'" + kv.first + "' vazio"; return false; }
        if (!ex.empty()) ex += '&';
        ex += kv.first + "=" + pctEncode(kv.second);
    }
    for (auto &e : c.extras) {
        if (!e.required) continue;
        bool given = false;
        for (auto &kv : extra) if (kv.first == e.name) { given = true; break; }
        if (!given) { err = "este catalogo exige '" + e.name + "'"; return false; }
    }
    url = base + "/catalog/" + pctEncode(c.type) + "/" + pctEncode(c.id) + (ex.empty() ? "" : "/" + ex) + ".json" + query;
    return true;
}

inline bool buildMetaUrl(const Info &a, const std::string &type, const std::string &id, std::string &url, std::string &err) {
    if (!a.hasMeta) { err = "este addon nao tem meta"; return false; }
    std::string base, query;
    if (!splitManifestUrl(a.url, base, query)) { err = "link do addon invalido"; return false; }
    if (badToken(type, 32) || badToken(id, 200)) { err = "titulo invalido"; return false; }
    if (!a.metaPrefixes.empty()) {
        bool ok = false;
        for (auto &p : a.metaPrefixes) if (id.compare(0, p.size(), p) == 0) { ok = true; break; }
        if (!ok) { err = "este addon nao fornece meta para este id"; return false; }
    }
    url = base + "/meta/" + pctEncode(type) + "/" + pctEncode(id) + ".json" + query;
    return true;
}

inline bool idHasPrefix(const std::vector<std::string> &prefixes, const std::string &id) {
    if (prefixes.empty()) return true;
    for (auto &p : prefixes) if (id.compare(0, p.size(), p) == 0) return true;
    return false;
}

// Este addon atende stream deste tipo/id? (tipo: o do recurso stream, ou os tipos do addon; id: idPrefixes)
inline bool streamServes(const Info &a, const std::string &type, const std::string &id) {
    if (!a.hasStream) return false;
    const std::vector<std::string> &ts = a.streamTypes.empty() ? a.types : a.streamTypes;
    if (!ts.empty()) { bool ok = false; for (auto &t : ts) if (t == type) { ok = true; break; } if (!ok) return false; }
    return idHasPrefix(a.streamPrefixes, id);
}

inline bool buildStreamUrl(const Info &a, const std::string &type, const std::string &id, std::string &url, std::string &err) {
    if (!streamServes(a, type, id)) { err = "este addon nao fornece links para este titulo"; return false; }
    std::string base, query;
    if (!splitManifestUrl(a.url, base, query)) { err = "link do addon invalido"; return false; }
    if (badToken(type, 32) || badToken(id, 200)) { err = "titulo invalido"; return false; }
    url = base + "/stream/" + pctEncode(type) + "/" + pctEncode(id) + ".json" + query;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Leitura das respostas

inline std::string cleanUrl(const std::string &s) {
    std::string u = clean(s, 401);
    if (u.size() > 400) return "";
    if (u.compare(0, 7, "http://") != 0 && u.compare(0, 8, "https://") != 0) return "";
    return u;
}
inline std::vector<std::string> strList(const Json *j, size_t maxN, size_t maxLen) {
    std::vector<std::string> v;
    if (!j) return v;
    if (j->type == Json::Str) { std::string s = clean(j->s, maxLen); if (!s.empty()) v.push_back(s); return v; }
    if (!j->isArr()) return v;
    for (const Json &e : j->arr) {
        if (v.size() >= maxN) break;
        if (e.type != Json::Str) continue;
        std::string s = clean(e.s, maxLen);
        if (!s.empty()) v.push_back(s);
    }
    return v;
}

// {"metas":[...]}. 'truncated' = o corpo passou do limite e foi cortado: entram so os itens que vieram inteiros.
inline bool parseCatalog(const std::string &body, bool truncated, const std::string &defType, CatalogPage &out, std::string &err) {
    jsonp::Reader r{body.data(), body.data() + body.size()};
    Json j;
    bool ok = jsonp::parseValue(r, j);
    const Json *ms = j.isObj() ? j.get("metas") : nullptr;
    if (!ms || !ms->isArr()) { err = j.isObj() ? "a resposta nao tem a lista 'metas'" : "a resposta nao e um catalogo"; return false; }
    if (!ok && !truncated) { err = "resposta incompleta (a conexao caiu)"; return false; }
    size_t n = ms->arr.size();
    if (!ok && n > 0) n--;                                    // cortado: o ultimo item pode estar pela metade
    out.items.clear();
    for (size_t i = 0; i < n && out.items.size() < kMaxItems; i++) {
        const Json &e = ms->arr[i];
        if (!e.isObj()) continue;
        Item it;
        it.id = clean(e.str("id"), 200);
        if (it.id.empty()) continue;
        it.type = clean(e.str("type"), 32); if (it.type.empty()) it.type = defType;
        it.name = clean(e.str("name"), 120); if (it.name.empty()) it.name = it.id;
        it.poster = cleanUrl(e.str("poster"));
        it.releaseInfo = clean(e.str("releaseInfo"), 24); if (it.releaseInfo.empty()) it.releaseInfo = clean(e.str("year"), 24);
        it.imdbRating = clean(e.str("imdbRating"), 8);
        it.description = clean(e.str("description"), 240);
        out.items.push_back(std::move(it));
    }
    out.truncated = !ok;
    return true;
}

// {"meta":{...}}. Resposta {"meta":null} = o addon nao conhece o titulo.
inline bool parseMeta(const std::string &body, bool truncated, const std::string &reqType, const std::string &reqId, Meta &out, std::string &err) {
    jsonp::Reader r{body.data(), body.data() + body.size()};
    Json j;
    bool ok = jsonp::parseValue(r, j);
    const Json *m = j.isObj() ? j.get("meta") : nullptr;
    if (!m) { err = j.isObj() ? "a resposta nao tem 'meta'" : "a resposta nao e um meta"; return false; }
    if (!m->isObj()) { err = m->type == Json::Null ? "o addon nao tem este titulo" : "meta invalido"; return false; }
    if (!ok && !truncated) { err = "resposta incompleta (a conexao caiu)"; return false; }
    out = Meta();
    out.id = clean(m->str("id"), 200); if (out.id.empty()) out.id = reqId;
    out.type = clean(m->str("type"), 32); if (out.type.empty()) out.type = reqType;
    out.name = clean(m->str("name"), 160); if (out.name.empty()) out.name = out.id;
    out.poster = cleanUrl(m->str("poster"));
    out.background = cleanUrl(m->str("background"));
    out.logo = cleanUrl(m->str("logo"));
    out.description = clean(m->str("description"), 2000);
    out.releaseInfo = clean(m->str("releaseInfo"), 24); if (out.releaseInfo.empty()) out.releaseInfo = clean(m->str("year"), 24);
    out.runtime = clean(m->str("runtime"), 24);
    out.imdbRating = clean(m->str("imdbRating"), 8);
    out.genres = strList(m->get("genres") ? m->get("genres") : m->get("genre"), 8, 32);
    out.cast = strList(m->get("cast"), 8, 40);
    out.director = strList(m->get("director"), 4, 40);
    if (const Json *vs = m->get("videos"); vs && vs->isArr()) {
        size_t n = vs->arr.size();
        if (!ok && n > 0) n--;                                // cortado: o ultimo episodio pode estar pela metade
        for (size_t i = 0; i < n && out.videos.size() < kMaxVideos; i++) {
            const Json &e = vs->arr[i];
            if (!e.isObj()) continue;
            Video v;
            v.id = clean(e.str("id"), 200);
            if (v.id.empty()) continue;
            v.title = clean(e.str("title"), 120); if (v.title.empty()) v.title = clean(e.str("name"), 120);
            v.season = (int)e.num("season", 0);
            v.episode = (int)e.num("episode", e.num("number", 0));
            v.released = clean(e.str("released"), 24);
            out.videos.push_back(std::move(v));
        }
    }
    out.truncated = !ok;
    return true;
}

// Nota de um link pelo texto (nome, titulo e endereco). O PS4 decodifica em software: 1080p e o melhor equilibrio, 720p vem logo
// atras, e 4K/2160p, HEVC/x265, remux e HDR ficam por ultimo (estouram a memoria e travam). Camera/telesync perdem sempre.
inline int scoreStream(const std::string &text) {
    std::string t = lower(text);
    auto has = [&](const char *w) { return t.find(w) != std::string::npos; };
    int sc = 25;                                          // resolucao desconhecida: entre 720p e 480p
    if (has("2160") || has("4k") || has("uhd")) sc = -30;
    else if (has("1080")) sc = 40;
    else if (has("720")) sc = 35;
    else if (has("480")) sc = 20;
    if (has("remux") || has("hevc") || has("x265") || has("h265") || has("hdr") || has("dolby vision") || has(".dv.")) sc -= 20;
    if (has("hdcam") || has("camrip") || has("telesync") || has("hdts") || has(" cam ") || has(".cam.") || has("[cam]")) sc -= 90;
    return sc;
}

// {"streams":[...]}: so links diretos http/https. 'skipped' (opcional) conta os que ficaram de fora por exigirem cabecalhos que o player nao envia.
inline bool parseStreams(const std::string &body, bool truncated, const std::string &addonName, std::vector<StreamOpt> &out, std::string &err, int *skipped = nullptr) {
    jsonp::Reader r{body.data(), body.data() + body.size()};
    Json j;
    bool ok = jsonp::parseValue(r, j);
    const Json *ss = j.isObj() ? j.get("streams") : nullptr;
    if (!ss || !ss->isArr()) { err = j.isObj() ? "a resposta nao tem 'streams'" : "a resposta nao e uma lista de links"; return false; }
    if (!ok && !truncated) { err = "resposta incompleta (a conexao caiu)"; return false; }
    size_t n = ss->arr.size();
    if (!ok && n > 0) n--;
    out.clear();
    size_t nDirect = 0, nTor = 0;
    for (size_t i = 0; i < n && (nDirect < kMaxStreams || nTor < kMaxTorrents); i++) {
        const Json &e = ss->arr[i];
        if (!e.isObj()) continue;
        const std::string url = e.str("url");
        if (url.empty()) {                                                             // torrent: so tem infoHash (+ sources/fileIdx)
            if (nTor >= kMaxTorrents) continue;
            std::string ih = lower(e.str("infoHash"));
            bool hex = ih.size() == 40;
            for (char c : ih) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) hex = false;
            if (!hex) continue;
            StreamOpt so;
            so.torrent = true; so.infoHash = ih; so.addon = addonName;
            so.fileIdx = (int)e.num("fileIdx", -1);
            so.name = clean(e.str("name"), 80);
            so.title = clean(e.str("title"), 240); if (so.title.empty()) so.title = clean(e.str("description"), 240);
            if (const Json *src = e.get("sources"); src && src->isArr()) {
                int nt = 0;
                for (const auto &t : src->arr) {
                    if (nt >= 8 || t.type != Json::Str) continue;
                    if (t.s.compare(0, 8, "tracker:") != 0) continue;
                    const std::string tu = t.s.substr(8);
                    bool bad = tu.empty() || tu.size() > 200;
                    for (unsigned char c : tu) if (c <= 32 || c == 127) bad = true;
                    if (!bad) { so.trackers += tu + "\n"; nt++; }
                }
            }
            const size_t pp = so.title.find("\xF0\x9F\x91\xA4");                       // "👤 123" = quantos compartilham
            if (pp != std::string::npos) { size_t q = pp + 4; while (q < so.title.size() && so.title[q] == ' ') q++; int sd = 0; while (q < so.title.size() && so.title[q] >= '0' && so.title[q] <= '9' && sd < 100000) sd = sd * 10 + (so.title[q++] - '0'); so.seeders = sd; }
            so.score = scoreStream(so.name + " " + so.title) + (so.seeders > 50 ? 10 : so.seeders / 5);
            if (so.seeders == 0 && pp != std::string::npos) so.score -= 15;            // sem ninguem compartilhando: so por ultimo
            out.push_back(std::move(so)); nTor++;
            continue;
        }
        if (nDirect >= kMaxStreams) continue;
        if (url.size() > kMaxStreamUrl) continue;
        if (url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) continue;
        bool bad = false;
        for (unsigned char c : url) if (c <= 32 || c == 127) { bad = true; break; }
        if (bad) continue;
        std::string hdrs;
        if (const Json *bh = e.get("behaviorHints"); bh && bh->isObj())
            if (const Json *ph = bh->get("proxyHeaders"); ph && ph->isObj())
                if (const Json *rq = ph->get("request"); rq && rq->isObj() && !rq->obj.empty()) {
                    // Canais/filmes de varios addons so tocam com Referer/User-Agent/Origin proprios: o app agora envia esses cabecalhos.
                    int nh = 0;
                    for (const auto &kv : rq->obj) {
                        if (nh >= 8 || kv.second.type != Json::Str) continue;
                        const std::string hn = kv.first, hv = kv.second.s;
                        if (hn.empty() || hn.size() > 40 || hv.size() > 600) continue;
                        bool badh = false;
                        for (unsigned char c : hn) if (c <= 32 || c == 127 || c == ':') { badh = true; break; }
                        for (unsigned char c : hv) if (c < 32 || c == 127) { badh = true; break; }
                        if (badh) continue;
                        hdrs += hn + ": " + hv + "\n"; nh++;
                    }
                    if (hdrs.empty() && skipped) (*skipped)++;
                }
        StreamOpt so;
        so.url = url; so.addon = addonName; so.hdrs = hdrs;
        so.name = clean(e.str("name"), 80);
        so.title = clean(e.str("title"), 240); if (so.title.empty()) so.title = clean(e.str("description"), 240);
        so.score = scoreStream(so.name + " " + so.title + " " + url);
        out.push_back(std::move(so)); nDirect++;
    }
    if (out.empty() && n > 0) { err = std::to_string(n) + " link(s), mas nenhum direto (so torrent/YouTube/externo)"; return false; }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Servico: fila + respostas guardadas. Chame request*/stop so da thread principal; *Get/state/version de qualquer uma.

class Service {
public:
    std::function<void(const std::string &)> log;        // diagnostico (so o endereco do servidor, nunca o link inteiro)

    Service() : sh_(std::make_shared<Shared>()) {}
    ~Service() { stop(0.3); }
    Service(const Service &) = delete;
    Service &operator=(const Service &) = delete;

    void setFetch(Fetch f) { fetch_ = std::move(f); }

    // Pede uma pagina de catalogo (search vazio = sem busca; skip 0 = primeira pagina). Nao bloqueia.
    // key: identifica o pedido para catalogGet/state. Pedir de novo o que ja esta guardado ou a caminho nao baixa de novo.
    bool requestCatalog(const Info &a, const Catalog &c, const std::string &search, int skip, std::string &key, std::string &err, const std::string &genre = std::string()) {
        std::vector<std::pair<std::string, std::string>> extra;
        if (!genre.empty()) extra.push_back({"genre", clean(genre, 40)});
        std::string q = clean(search, 100);
        if (!q.empty()) extra.push_back({"search", q});
        else if (!search.empty()) { err = "busca vazia"; return false; }
        if (skip < 0) skip = 0;
        if (skip > 0) extra.push_back({"skip", std::to_string(skip)});
        std::string url;
        if (!buildCatalogUrl(a, c, extra, url, err)) return false;
        Entry e; e.kind = 0; e.url = url; e.defType = c.type; e.skip = skip; e.skipOk = c.supports("skip");
        key = "c|" + url;
        enqueue(key, std::move(e));
        return true;
    }

    bool requestMeta(const Info &a, const std::string &type, const std::string &id, std::string &key, std::string &err) {
        std::string url;
        if (!buildMetaUrl(a, type, id, url, err)) return false;
        Entry e; e.kind = 1; e.url = url; e.defType = type; e.metaId = id;
        key = "m|" + url;
        enqueue(key, std::move(e));
        return true;
    }

    // Pede os links de video de um titulo a UM addon (type "movie"/"series"; id "tt123" ou, para episodio, "tt123:1:2").
    bool requestStream(const Info &a, const std::string &type, const std::string &id, std::string &key, std::string &err) {
        std::string url;
        if (!buildStreamUrl(a, type, id, url, err)) return false;
        Entry e; e.kind = 2; e.url = url; e.defType = type; e.addonName = a.name.empty() ? hostOf(a.url) : a.name;
        key = "s|" + url;
        enqueue(key, std::move(e));
        return true;
    }

    // Estado do pedido: Pending (na fila) | Loading | Ready | Failed; -1 = desconhecido (nunca pedido ou ja saiu da memoria). Barato: nao copia dados.
    int state(const std::string &key) {
        std::lock_guard<std::mutex> l(sh_->m);
        auto it = sh_->cache.find(key);
        return it == sh_->cache.end() ? -1 : it->second.state;
    }
    // Copia o resultado (so quando Ready) ou o motivo (Failed). Chame quando version() mudar, nao a cada quadro.
    int catalogGet(const std::string &key, CatalogPage &out, std::string &err) {
        std::lock_guard<std::mutex> l(sh_->m);
        auto it = sh_->cache.find(key);
        if (it == sh_->cache.end() || it->second.kind != 0) return -1;
        it->second.used = ++sh_->tick;
        if (it->second.state == Ready) out = it->second.page;
        else if (it->second.state == Failed) err = it->second.err;
        return it->second.state;
    }
    int metaGet(const std::string &key, Meta &out, std::string &err) {
        std::lock_guard<std::mutex> l(sh_->m);
        auto it = sh_->cache.find(key);
        if (it == sh_->cache.end() || it->second.kind != 1) return -1;
        it->second.used = ++sh_->tick;
        if (it->second.state == Ready) out = it->second.meta;
        else if (it->second.state == Failed) err = it->second.err;
        return it->second.state;
    }
    int streamGet(const std::string &key, std::vector<StreamOpt> &out, std::string &err) {
        std::lock_guard<std::mutex> l(sh_->m);
        auto it = sh_->cache.find(key);
        if (it == sh_->cache.end() || it->second.kind != 2) return -1;
        it->second.used = ++sh_->tick;
        if (it->second.state == Ready) out = it->second.streams;
        else if (it->second.state == Failed) err = it->second.err;
        return it->second.state;
    }
    unsigned version() const { return sh_->ver.load(); }
    bool busy() { std::lock_guard<std::mutex> l(sh_->m); return sh_->running; }
    size_t cached() { std::lock_guard<std::mutex> l(sh_->m); return sh_->cache.size(); }
    // Solta os pedidos que ainda nao comecaram (ex.: o usuario saiu da tela).
    void cancelQueued() {
        std::lock_guard<std::mutex> l(sh_->m);
        for (auto &k : sh_->q) sh_->cache.erase(k);
        sh_->q.clear();
        sh_->ver++;
    }

    void stop(double waitSec = 0.3) {
        auto sh = sh_;
        sh->stop = true;
        auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(waitSec);
        for (;;) {
            { std::lock_guard<std::mutex> l(sh->m); if (sh->nrun == 0) break; }
            if (std::chrono::steady_clock::now() >= until) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        for (auto &w : ths_) if (w.first.joinable()) { if (w.second->load()) w.first.join(); else w.first.detach(); }
        ths_.clear();
    }

private:
    struct Entry {
        int kind = 0;                                       // 0 catalogo | 1 meta
        int state = Pending;
        std::string url, defType, metaId, err, addonName;
        int skip = 0; bool skipOk = false;
        CatalogPage page; Meta meta; std::vector<StreamOpt> streams;
        uint64_t used = 0;
        std::chrono::steady_clock::time_point failedAt;
    };
    struct Shared {
        std::mutex m;
        std::map<std::string, Entry> cache;
        std::deque<std::string> q;
        uint64_t tick = 0;
        std::atomic<bool> stop{false};
        std::atomic<unsigned> ver{0};
        int nrun = 0;                                       // threads de rede vivas
        bool running = false;                               // nrun > 0
    };
    std::shared_ptr<Shared> sh_;
    std::vector<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> ths_;   // thread + "terminou"
    Fetch fetch_;

    static void pause(const std::shared_ptr<Shared> &sh, int ms) {
        for (int t = 0; t < ms && !sh->stop.load(); t += 10) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Tira as respostas mais antigas (so as ja terminadas) quando passa do limite da sua especie.
    static void evictLocked(Shared &sh, int kind) {
        const size_t cap = kind == 0 ? kMaxCachedCatalogs : kind == 1 ? kMaxCachedMetas : kMaxCachedStreams;
        for (;;) {
            size_t n = 0; auto oldest = sh.cache.end();
            for (auto it = sh.cache.begin(); it != sh.cache.end(); ++it) {
                if (it->second.kind != kind) continue;
                n++;
                if (it->second.state != Ready && it->second.state != Failed) continue;
                if (oldest == sh.cache.end() || it->second.used < oldest->second.used) oldest = it;
            }
            if (n <= cap || oldest == sh.cache.end()) return;
            sh.cache.erase(oldest);
        }
    }

    void enqueue(const std::string &key, Entry &&fresh) {
        auto sh = sh_;
        bool start = false;
        {
            std::lock_guard<std::mutex> l(sh->m);
            if (sh->stop.load()) return;
            auto it = sh->cache.find(key);
            if (it != sh->cache.end()) {
                Entry &e = it->second;
                e.used = ++sh->tick;
                bool retry = e.state == Failed && std::chrono::steady_clock::now() - e.failedAt >= std::chrono::milliseconds(kRetryAfterMs);
                if (!retry) return;                         // ja guardado / a caminho / falhou ha pouco: a tela ve o estado
                e.state = Pending; e.err.clear();
            } else {
                fresh.used = ++sh->tick;
                int kind = fresh.kind;
                sh->cache[key] = std::move(fresh);
                evictLocked(*sh, kind);
            }
            sh->q.push_back(key);
            while (sh->q.size() > kMaxQueue) { sh->cache.erase(sh->q.front()); sh->q.pop_front(); }   // o mais antigo da fila sai: vale o pedido novo
            sh->ver++;
            if (sh->nrun < kWorkers && !sh->q.empty()) { sh->nrun++; sh->running = true; start = true; }
        }
        if (!start) return;                                // a thread que ja roda pega este pedido
        for (size_t i = 0; i < ths_.size();) {              // recolhe as threads que ja terminaram
            if (ths_[i].second->load()) { if (ths_[i].first.joinable()) ths_[i].first.join(); ths_.erase(ths_.begin() + i); } else i++;
        }
        Fetch fetch = fetch_;
        auto logf = log;
        auto done = std::make_shared<std::atomic<bool>>(false);
        std::thread nt([sh, fetch, logf, done] {
            struct Fin { std::shared_ptr<std::atomic<bool>> d; ~Fin() { d->store(true); } } fin{done};
            bgPrio();
            try {
                for (;;) {
                    std::string key, url, defType, metaId, addonName; int kind = 0, skip = 0; bool skipOk = false;
                    {
                        std::lock_guard<std::mutex> l(sh->m);
                        if (sh->stop.load() || sh->q.empty()) { if (--sh->nrun <= 0) { sh->nrun = 0; sh->running = false; } return; }
                        key = sh->q.back(); sh->q.pop_back();               // o pedido mais novo primeiro: e o que a tela esta esperando
                        auto it = sh->cache.find(key);
                        if (it == sh->cache.end()) continue;
                        Entry &e = it->second;
                        e.state = Loading; sh->ver++;
                        url = e.url; defType = e.defType; metaId = e.metaId; addonName = e.addonName; kind = e.kind; skip = e.skip; skipOk = e.skipOk;
                    }
                    CatalogPage page; Meta meta; std::vector<StreamOpt> streams; std::string err; bool ok = false; size_t nItems = 0;
                    try { ok = run(fetch, sh, kind, url, defType, metaId, addonName, skip, skipOk, page, meta, streams, err); } catch (...) { ok = false; err = "erro interno ao ler a resposta"; }
                    nItems = kind == 0 ? page.items.size() : streams.size();   // antes de entregar o resultado (o log vem depois)
                    {
                        std::lock_guard<std::mutex> l(sh->m);
                        auto it = sh->cache.find(key);
                        if (it != sh->cache.end() && it->second.state == Loading) {
                            Entry &e = it->second;
                            if (ok) { e.state = Ready; if (kind == 0) e.page = std::move(page); else if (kind == 1) e.meta = std::move(meta); else e.streams = std::move(streams); e.err.clear(); }
                            else { e.state = Failed; e.err = err; e.failedAt = std::chrono::steady_clock::now(); }
                            sh->ver++;
                        }
                    }
                    if (logf) {
                        try {
                            std::string h = hostOf(url);
                            const char *tag = kind == 0 ? "catalogo" : kind == 1 ? "meta" : "stream";
                            if (ok) logf(std::string("addon-") + tag + "-ok " + h + (kind == 1 ? std::string() : " itens=" + std::to_string(nItems)) + (kind == 0 ? " skip=" + std::to_string(skip) : std::string()));
                            else logf(std::string("addon-") + tag + "-falhou " + h + " " + err);
                        } catch (...) {}
                    }
                    pause(sh, 30);                                          // respiro curto: a rede continua livre para capas e video
                }
            } catch (...) {
                std::lock_guard<std::mutex> l(sh->m);
                if (--sh->nrun <= 0) { sh->nrun = 0; sh->running = false; }   // excecao solta numa thread fecharia o app inteiro
            }
        });
        ths_.emplace_back(std::move(nt), done);
    }

    // Baixa (ate 2 tentativas se o servidor nao respondeu ou esta com problema) e le. Corpo acima do limite entra cortado.
    static bool run(const Fetch &fetch, const std::shared_ptr<Shared> &sh, int kind, const std::string &url, const std::string &defType,
                    const std::string &metaId, const std::string &addonName, int skip, bool skipOk, CatalogPage &page, Meta &meta, std::vector<StreamOpt> &streams, std::string &err) {
        const size_t cap = kind == 0 ? kMaxCatalogBody : kind == 1 ? kMaxMetaBody : kMaxStreamBody;
        std::string body;
        int st = 0;
        for (int a = 0; a < 2; a++) {
            body.clear();
            try { st = fetch ? fetch(url, body, cap) : 0; } catch (...) { st = 0; body.clear(); }
            if (st >= 200 && st < 300) break;
            if (st >= 400 && st < 500 && st != 408 && st != 429) break;
            if (a == 0) pause(sh, 600);
            if (sh->stop.load()) { err = "cancelado"; return false; }
        }
        if (!(st >= 200 && st < 300)) { err = st == 404 ? std::string(kind == 0 ? "catalogo" : kind == 1 ? "titulo" : "link") + " nao encontrado (HTTP 404)" : httpWhy(st); return false; }
        if (body.empty()) { err = "resposta vazia"; return false; }
        const bool truncated = body.size() > cap;
        if (kind == 0) {
            if (!parseCatalog(body, truncated, defType, page, err)) return false;
            page.skip = skip;
            page.nextSkip = skip + (int)page.items.size();
            page.more = skipOk && !page.items.empty();
            return true;
        }
        if (kind == 2) return parseStreams(body, truncated, addonName, streams, err);
        return parseMeta(body, truncated, defType, metaId, meta, err);
    }
};

}  // namespace addons
