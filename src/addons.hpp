#pragma once
// Addons estilo Stremio - PARTE 1 (a PARTE 2, catalogo e meta, esta em addoncat.hpp): guardar a lista de links "manifest.json" e ler o que cada addon diz ser (id, nome, tipos, catalogos).
//  - A lista de links fica em /data/kickiptv_addons.txt (um link por linha), pela configuracao "addons" da plataforma.
//  - O manifest de cada addon e baixado em SEGUNDO PLANO, por UMA thread so (um de cada vez, prioridade baixa): a tela nunca espera.
//  - Memoria: o corpo do manifest tem limite (kMaxManifest) e cada campo lido tambem; so o que importa fica guardado.
//  - NAO faz catalogo, meta, stream, player nem progresso (partes seguintes).
// Independente de plataforma: a rede e o disco entram por funcoes (testavel no PC).
#include "thrprio.hpp"
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <algorithm>
#include <string>
#include <thread>
#include <vector>

#include "json.hpp"

namespace addons {

static const size_t kMaxAddons = 16;                   // quantos links cabem
static const size_t kMaxUrl = 400;                     // tamanho de um link
static const size_t kMaxStore = 4000;                  // arquivo salvo: a plataforma le no maximo ~4 KB das configuracoes
static const size_t kMaxManifest = 128 * 1024;         // corpo do manifest: manifests reais tem 2-30 KB
static const size_t kMaxTypes = 16;
static const size_t kMaxCatalogs = 64;
static const size_t kMaxExtras = 8;                    // parametros extras por catalogo (search, skip, genre...)
static const size_t kMaxPrefixes = 8;

enum State { Pending = 0, Loading = 1, Ready = 2, Failed = 3 };

static const size_t kMaxOptions = 40;                  // valores sugeridos por parametro (generos)
struct Extra { std::string name; bool required = false; std::vector<std::string> options; };   // options: valores que o catalogo lista (ex.: generos)       // parametro aceito pelo catalogo: "search", "skip", "genre"...

struct Catalog {
    std::string type, id, name;
    std::vector<Extra> extras;
    const Extra *extra(const std::string &n) const { for (auto &e : extras) if (e.name == n) return &e; return nullptr; }
    bool supports(const std::string &n) const { return extra(n) != nullptr; }
};

struct Info {
    std::string url;                     // link do manifest.json (normalizado)
    std::string id, name;                // do manifest
    std::vector<std::string> types;      // "movie", "series", "tv", ...
    std::vector<Catalog> catalogs;
    bool hasCatalog = true, hasMeta = true, hasStream = true;   // o manifest oferece esses recursos (sem lista de recursos: assume que sim)
    std::vector<std::string> metaPrefixes;    // meta so vale para ids que comecam assim (vazio = qualquer id)
    std::vector<std::string> streamPrefixes;  // idem para stream (ex.: "tt" = so filmes/series do IMDb)
    std::vector<std::string> streamTypes;     // tipos que o recurso stream atende (vazio = os tipos do addon)
    int state = Pending;
    std::string error;                   // motivo, quando state == Failed
    bool stale = false;                  // veio da copia salva: ja esta Ready (as categorias aparecem na hora), mas vale atualizar em segundo plano
};

// ---------------------------------------------------------------------------------------------------------------------
// Texto

inline std::string lower(std::string s) { for (auto &c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); return s; }

inline bool endsWithNoCase(const std::string &s, const char *suffix) {
    size_t n = strlen(suffix);
    return s.size() >= n && lower(s.substr(s.size() - n)) == suffix;
}

// Texto de um campo do manifest: sem caracteres de controle, sem espacos nas pontas e no maximo 'maxLen' bytes (sem cortar um caractere UTF-8 ao meio).
inline std::string clean(const std::string &s, size_t maxLen) {
    std::string o;
    for (unsigned char c : s) {
        if (o.size() >= maxLen) break;
        o += (c < 32 || c == 127) ? ' ' : (char)c;
    }
    if (o.size() < s.size()) {                               // cortou: se parou no meio de um caractere, tira o pedaco
        while (!o.empty() && ((unsigned char)o.back() & 0xC0) == 0x80) o.pop_back();
        if (!o.empty() && (unsigned char)o.back() >= 0xC0) o.pop_back();
    }
    size_t a = 0, b = o.size();
    while (a < b && o[a] == ' ') a++;
    while (b > a && o[b - 1] == ' ') b--;
    return o.substr(a, b - a);
}

// lista de textos curtos de um campo JSON (array de strings)
inline std::vector<std::string> strListClean(const Json *j, size_t maxN, size_t maxLen) {
    std::vector<std::string> v;
    if (!j || !j->isArr()) return v;
    for (const Json &e : j->arr) {
        if (e.type != Json::Str || v.size() >= maxN) continue;
        std::string s = clean(e.s, maxLen);
        if (!s.empty()) v.push_back(s);
    }
    return v;
}

// "https://host/..." -> "host" (para o log: o link inteiro pode ter chave/token do usuario)
inline std::string hostOf(const std::string &url) {
    size_t p = url.find("://");
    if (p == std::string::npos) return "";
    size_t a = p + 3, b = url.find_first_of("/?", a);
    return url.substr(a, b == std::string::npos ? std::string::npos : b - a);
}

// ---------------------------------------------------------------------------------------------------------------------
// Link do manifest

// Aceita http://, https:// e stremio:// (vira https://). Se o link nao termina em manifest.json, acrescenta (o endereco do addon sem o arquivo tambem vale).
// Tira espacos nas pontas e o #fragmento; mantem o ?query (alguns addons guardam a configuracao nele).
inline bool normalizeUrl(const std::string &in, std::string &out, std::string *err = nullptr) {
    auto fail = [&](const char *m) { if (err) *err = m; return false; };
    size_t a = 0, b = in.size();
    while (a < b && (unsigned char)in[a] <= ' ') a++;
    while (b > a && (unsigned char)in[b - 1] <= ' ') b--;
    std::string s = in.substr(a, b - a);
    if (s.empty()) return fail("link vazio");
    if (s.size() > kMaxUrl) return fail("link muito longo");
    for (unsigned char c : s) if (c <= ' ' || c == 127) return fail("link com espaco ou caractere invalido");
    size_t p = s.find("://");
    if (p == std::string::npos || p == 0) return fail("use um link http://, https:// ou stremio://");
    std::string scheme = lower(s.substr(0, p));
    if (scheme == "stremio") scheme = "https";
    else if (scheme != "http" && scheme != "https") return fail("use um link http://, https:// ou stremio://");
    std::string rest = s.substr(p + 3);
    size_t h = rest.find('#');
    if (h != std::string::npos) rest.resize(h);
    std::string query;
    size_t q = rest.find('?');
    if (q != std::string::npos) { query = rest.substr(q); rest.resize(q); }
    size_t sl = rest.find('/');
    std::string host = sl == std::string::npos ? rest : rest.substr(0, sl);
    std::string path = sl == std::string::npos ? "" : rest.substr(sl);
    if (host.empty() || host.find('@') != std::string::npos) return fail("link sem o endereco do servidor");
    host = lower(host);
    while (!path.empty() && path.back() == '/') path.pop_back();
    if (!endsWithNoCase(path, "/manifest.json")) path += "/manifest.json";
    out = scheme + "://" + host + path + query;
    if (out.size() > kMaxUrl) return fail("link muito longo");
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Arquivo salvo (um link por linha; linhas com # sao comentario)

inline std::string serialize(const std::vector<std::string> &urls) {
    std::string o = "# Kick IPTV - addons (um link manifest.json por linha)\n";
    for (auto &u : urls) { o += u; o += '\n'; }
    return o;
}

inline std::vector<std::string> parseStored(const std::string &text) {
    std::vector<std::string> v;
    size_t i = 0;
    while (i <= text.size() && v.size() < kMaxAddons) {
        size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(i, e - i);
        i = e + 1;
        size_t a = 0;
        while (a < line.size() && (unsigned char)line[a] <= ' ') a++;
        if (a >= line.size() || line[a] == '#') continue;
        std::string u;
        if (!normalizeUrl(line, u)) continue;                 // linha estragada: ignora so ela
        bool dup = false;
        for (auto &x : v) if (x == u) { dup = true; break; }
        if (!dup) v.push_back(u);
    }
    return v;
}

// ---------------------------------------------------------------------------------------------------------------------
// Manifest

// Le id, name, types e catalogs. false = 'err' explica. Resposta cortada no meio (conexao caiu) ou que nao e JSON e erro, nunca "meio addon".
inline bool parseManifest(const std::string &body, Info &out, std::string &err) {
    jsonp::Reader r{body.data(), body.data() + body.size()};
    Json j;
    bool ok = jsonp::parseValue(r, j);
    if (!ok) { err = j.isObj() ? "manifest.json incompleto (a conexao caiu)" : "a resposta nao e um manifest.json"; return false; }
    if (!j.isObj()) { err = "a resposta nao e um manifest.json"; return false; }
    std::string id = clean(j.str("id"), 128);
    if (id.empty()) { err = "manifest.json sem \"id\""; return false; }
    std::string name = clean(j.str("name"), 80);
    out.id = id;
    out.name = name.empty() ? id : name;
    out.types.clear(); out.catalogs.clear();
    out.hasCatalog = out.hasMeta = out.hasStream = true; out.metaPrefixes.clear(); out.streamPrefixes.clear(); out.streamTypes.clear();
    if (const Json *t = j.get("types"); t && t->isArr())
        for (const Json &e : t->arr) {
            if (e.type != Json::Str || out.types.size() >= kMaxTypes) continue;
            std::string s = clean(e.s, 32);
            if (s.empty()) continue;
            bool dup = false;
            for (auto &x : out.types) if (x == s) { dup = true; break; }
            if (!dup) out.types.push_back(s);
        }
    if (const Json *c = j.get("catalogs"); c && c->isArr())
        for (const Json &e : c->arr) {
            if (!e.isObj() || out.catalogs.size() >= kMaxCatalogs) continue;
            Catalog k; k.type = clean(e.str("type"), 32); k.id = clean(e.str("id"), 64); k.name = clean(e.str("name"), 80);
            if (k.type.empty() || k.id.empty()) continue;
            if (k.name.empty()) k.name = k.id;
            auto addExtra = [&](const std::string &n, bool req) {
                std::string nm = clean(n, 32);
                if (nm.empty()) return;
                for (auto &x : k.extras) if (x.name == nm) { x.required = x.required || req; return; }
                if (k.extras.size() < kMaxExtras) { Extra x; x.name = nm; x.required = req; k.extras.push_back(std::move(x)); }
            };
            if (const Json *ex = e.get("extra"); ex && ex->isArr())                // formato atual: [{"name":"search","isRequired":false}]
                for (const Json &x : ex->arr) if (x.isObj()) {
                    const Json *rq = x.get("isRequired"); addExtra(x.str("name"), rq && (rq->type == Json::Bool ? rq->b : rq->n != 0));
                    const Json *op = x.get("options"); std::string nm = clean(x.str("name"), 32);
                    if (op && op->isArr() && !nm.empty())
                        for (auto &ke : k.extras) if (ke.name == nm)
                            for (const Json &o : op->arr) {
                                if (o.type != Json::Str || ke.options.size() >= kMaxOptions) continue;
                                std::string v = clean(o.s, 40);
                                if (!v.empty() && std::find(ke.options.begin(), ke.options.end(), v) == ke.options.end()) ke.options.push_back(v);
                            }
                }
            if (const Json *ex = e.get("extraSupported"); ex && ex->isArr())       // formato antigo
                for (const Json &x : ex->arr) if (x.type == Json::Str) addExtra(x.s, false);
            if (const Json *ex = e.get("extraRequired"); ex && ex->isArr())
                for (const Json &x : ex->arr) if (x.type == Json::Str) addExtra(x.s, true);
            out.catalogs.push_back(std::move(k));
        }
    // recursos: "catalog" e "meta" (texto ou objeto {name, types, idPrefixes}); o idPrefixes do manifest vale para os que nao tem o seu
    auto prefixes = [&](const Json &holder, std::vector<std::string> &dst) {
        if (const Json *p = holder.get("idPrefixes"); p && p->isArr())
            for (const Json &x : p->arr) {
                if (x.type != Json::Str || dst.size() >= kMaxPrefixes) continue;
                std::string v = clean(x.s, 32);
                if (!v.empty()) dst.push_back(v);
            }
    };
    if (const Json *rs = j.get("resources"); rs && rs->isArr()) {
        out.hasCatalog = out.hasMeta = out.hasStream = false;
        std::vector<std::string> top; prefixes(j, top);
        for (const Json &e : rs->arr) {
            std::string nm = e.type == Json::Str ? e.s : (e.isObj() ? e.str("name") : std::string());
            if (nm == "catalog") out.hasCatalog = true;
            else if (nm == "meta") {
                out.hasMeta = true;
                if (e.isObj()) prefixes(e, out.metaPrefixes);
                if (out.metaPrefixes.empty()) out.metaPrefixes = top;
            } else if (nm == "stream") {
                out.hasStream = true;
                if (e.isObj()) { prefixes(e, out.streamPrefixes); out.streamTypes = strListClean(e.get("types"), 8, 32); }
                if (out.streamPrefixes.empty()) out.streamPrefixes = top;
            }
        }
    }
    return true;
}

inline std::string httpWhy(int st) {
    if (st <= 0) return "sem resposta do servidor";
    if (st == 401 || st == 403) return "o servidor recusou o acesso (HTTP " + std::to_string(st) + ")";
    if (st == 404) return "manifest.json nao encontrado (HTTP 404)";
    if (st == 429) return "muitas consultas ao servidor (HTTP 429)";
    if (st >= 500) return "o servidor do addon esta com problema (HTTP " + std::to_string(st) + ")";
    return "HTTP " + std::to_string(st);
}

// ---------------------------------------------------------------------------------------------------------------------
// Gerenciador: lista salva + download em segundo plano. Chame start/add/remove/refresh SO da thread principal; snapshot/version de qualquer uma.

// ---------------------------------------------------------------------------------------------------------------------
// Copia salva dos manifests (abrir o app JA com as categorias dos addons, sem esperar a rede). Texto, uma linha por campo, separado por TAB
// (clean() ja tirou tabs e quebras dos campos). A thread de rede atualiza depois; se a rede falhar, a copia continua valendo.
static const size_t kMaxCache = 160 * 1024;

inline std::string serializeInfos(const std::vector<Info> &infos) {
    std::string o;
    auto list = [&](char tag, const std::vector<std::string> &v) { if (v.empty()) return; o += tag; for (auto &x : v) { o += '\t'; o += x; } o += '\n'; };
    for (auto &a : infos) {
        if (a.state != Ready) continue;
        std::string blk = "A\t" + a.url + "\t" + a.id + "\t" + a.name + "\t" + (a.hasCatalog ? "1" : "0") + (a.hasMeta ? "1" : "0") + (a.hasStream ? "1" : "0") + "\n";
        std::string keep; keep.swap(o);
        list('T', a.types); list('M', a.metaPrefixes); list('P', a.streamPrefixes); list('Y', a.streamTypes);
        for (auto &c : a.catalogs) {
            o += "C\t" + c.type + "\t" + c.id + "\t" + c.name + "\n";
            for (auto &e : c.extras) { o += "X\t" + e.name + "\t" + (e.required ? "1" : "0"); for (auto &op : e.options) { o += '\t'; o += op; } o += '\n'; }
        }
        std::string body; body.swap(o); o.swap(keep);
        if (o.size() + blk.size() + body.size() > kMaxCache) break;
        o += blk; o += body;
    }
    return o;
}

inline std::vector<std::string> splitTab(const std::string &line) {
    std::vector<std::string> v; size_t a = 0;
    for (;;) { size_t b = line.find('\t', a); v.push_back(line.substr(a, b == std::string::npos ? std::string::npos : b - a)); if (b == std::string::npos) break; a = b + 1; }
    return v;
}

inline void parseInfos(const std::string &text, std::vector<Info> &out) {
    out.clear();
    if (text.empty() || text.size() > kMaxCache + 1024) return;
    size_t pos = 0;
    auto listInto = [](const std::vector<std::string> &f, std::vector<std::string> &dst, size_t maxN) {
        dst.clear(); for (size_t i = 1; i < f.size() && dst.size() < maxN; i++) { std::string x = clean(f[i], 200); if (!x.empty()) dst.push_back(x); }
    };
    while (pos < text.size()) {
        size_t e = text.find('\n', pos); if (e == std::string::npos) e = text.size();
        const std::vector<std::string> f = splitTab(text.substr(pos, e - pos)); pos = e + 1;
        if (f.empty() || f[0].size() != 1) continue;
        const char tag = f[0][0];
        if (tag == 'A') {
            if (f.size() < 5 || out.size() >= kMaxAddons) { if (out.size() >= kMaxAddons) break; continue; }
            Info i; i.url = f[1]; i.id = clean(f[2], 200); i.name = clean(f[3], 200);
            i.hasCatalog = f[4].size() > 0 && f[4][0] == '1'; i.hasMeta = f[4].size() > 1 && f[4][1] == '1'; i.hasStream = f[4].size() > 2 && f[4][2] == '1';
            i.state = Ready; i.stale = true;
            if (i.url.empty() || i.url.size() > kMaxUrl) continue;
            out.push_back(std::move(i));
            continue;
        }
        if (out.empty()) continue;
        Info &a = out.back();
        if (tag == 'T') listInto(f, a.types, kMaxTypes);
        else if (tag == 'M') listInto(f, a.metaPrefixes, kMaxPrefixes);
        else if (tag == 'P') listInto(f, a.streamPrefixes, kMaxPrefixes);
        else if (tag == 'Y') listInto(f, a.streamTypes, kMaxTypes);
        else if (tag == 'C' && f.size() >= 4 && a.catalogs.size() < kMaxCatalogs) { Catalog c; c.type = clean(f[1], 40); c.id = clean(f[2], 200); c.name = clean(f[3], 200); a.catalogs.push_back(std::move(c)); }
        else if (tag == 'X' && f.size() >= 3 && !a.catalogs.empty() && a.catalogs.back().extras.size() < kMaxExtras) {
            Extra x; x.name = clean(f[1], 60); x.required = f[2] == "1";
            for (size_t i = 3; i < f.size() && x.options.size() < kMaxOptions; i++) { std::string o = clean(f[i], 120); if (!o.empty()) x.options.push_back(o); }
            a.catalogs.back().extras.push_back(std::move(x));
        }
    }
}

using Fetch = std::function<int(const std::string &url, std::string &body, size_t maxBytes)>;   // retorna o status HTTP (0 = sem resposta); nao pode guardar mais que maxBytes
using LoadFn = std::function<std::string()>;
using SaveFn = std::function<void(const std::string &)>;

class Manager {
public:
    std::function<void(const std::string &)> log;        // diagnostico (so o endereco do servidor, nunca o link inteiro)

    Manager() : sh_(std::make_shared<Shared>()) {}
    ~Manager() { stop(0.3); }
    Manager(const Manager &) = delete;
    Manager &operator=(const Manager &) = delete;

    void setIo(LoadFn load, SaveFn save, Fetch fetch) { load_ = std::move(load); save_ = std::move(save); fetch_ = std::move(fetch); }
    // Copia salva dos manifests (opcional): na abertura os addons ja entram como Ready, e a rede so atualiza.
    void setCacheIo(LoadFn load, SaveFn save) { cacheLoad_ = std::move(load); cacheSave_ = std::move(save); }

    // Le a lista salva e comeca a baixar os manifests depois de 'delayMs' (nao disputa a rede com a abertura do app). Nao bloqueia.
    void start(int delayMs = 0) {
        if (!loaded_) {
            loaded_ = true;
            std::vector<std::string> urls = parseStored(load_ ? load_() : std::string());
            std::lock_guard<std::mutex> l(sh_->m);
            sh_->list.clear();
            for (auto &u : urls) { Info i; i.url = u; sh_->list.push_back(std::move(i)); }
            if (cacheLoad_) {                                       // copia salva: ja Ready (categorias na hora); a rede atualiza em segundo plano
                std::vector<Info> cached; std::string txt; try { txt = cacheLoad_(); } catch (...) {}
                parseInfos(txt, cached);
                for (auto &c : cached) for (auto &i : sh_->list) if (i.url == c.url) { i = c; break; }
            }
            sh_->ver++;
        }
        kick(delayMs);
    }

    // Adiciona e salva. false = 'err' explica (link invalido, repetido, limite). Nao bloqueia: o manifest vem em segundo plano.
    bool add(const std::string &text, std::string &err) {
        std::string u;
        if (!normalizeUrl(text, u, &err)) return false;
        std::string ser;
        {
            std::lock_guard<std::mutex> l(sh_->m);
            for (auto &i : sh_->list) if (i.url == u) { err = "este addon ja esta na lista"; return false; }
            if (sh_->list.size() >= kMaxAddons) { err = "limite de addons atingido"; return false; }
            std::vector<std::string> urls = urlsLocked();
            urls.push_back(u);
            ser = serialize(urls);
            if (ser.size() > kMaxStore) { err = "limite de addons atingido"; return false; }
            Info i; i.url = u; sh_->list.push_back(std::move(i));
            sh_->ver++;
        }
        if (save_) save_(ser);
        kick(0);
        return true;
    }

    bool remove(size_t index) {
        std::string ser;
        {
            std::lock_guard<std::mutex> l(sh_->m);
            if (index >= sh_->list.size()) return false;
            sh_->list.erase(sh_->list.begin() + (long)index);
            ser = serialize(urlsLocked());
            sh_->ver++;
        }
        if (save_) save_(ser);
        return true;
    }

    // Baixa de novo (um ou todos). Quem ja esta carregando nao e repetido.
    void refresh(size_t index) {
        { std::lock_guard<std::mutex> l(sh_->m); if (index >= sh_->list.size() || sh_->list[index].state == Loading) return; sh_->list[index].state = Pending; sh_->ver++; }
        kick(0);
    }
    void refreshAll() {
        { std::lock_guard<std::mutex> l(sh_->m); for (auto &i : sh_->list) if (i.state != Loading) i.state = Pending; sh_->ver++; }
        kick(0);
    }

    std::vector<Info> snapshot() { std::lock_guard<std::mutex> l(sh_->m); return sh_->list; }   // copia pequena (no maximo 16 addons)
    bool find(const std::string &url, Info &out) { std::lock_guard<std::mutex> l(sh_->m); for (auto &i : sh_->list) if (i.url == url) { out = i; return true; } return false; }   // um addon pelo link do manifest (copia)
    bool get(size_t index, Info &out) { std::lock_guard<std::mutex> l(sh_->m); if (index >= sh_->list.size()) return false; out = sh_->list[index]; return true; }   // um addon (copia)
    size_t count() { std::lock_guard<std::mutex> l(sh_->m); return sh_->list.size(); }
    unsigned version() const { return sh_->ver.load(); }                                          // muda a cada alteracao: a tela so relê quando mudou
    bool busy() { std::lock_guard<std::mutex> l(sh_->m); return sh_->running; }

    // Para a thread (espera ate 'waitSec'; se ela ainda estiver numa consulta de rede, solta e ela termina sozinha).
    void stop(double waitSec = 0.3) {
        auto sh = sh_;
        sh->stop = true;
        auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(waitSec);
        for (;;) {
            { std::lock_guard<std::mutex> l(sh->m); if (!sh->running) break; }
            if (std::chrono::steady_clock::now() >= until) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        for (auto &w : ths_) if (w.first.joinable()) { if (w.second->load()) w.first.join(); else w.first.detach(); }
        ths_.clear();
    }

private:
    struct Shared {
        std::mutex m;
        std::vector<Info> list;
        std::atomic<bool> stop{false};
        std::atomic<unsigned> ver{0};
        bool running = false;                               // ha alguma thread viva
        int nrun = 0;                                       // quantas
    };
    std::shared_ptr<Shared> sh_;
    std::vector<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> ths_;   // thread + "terminou"
    enum { kManifestWorkers = 3 };
    LoadFn load_;
    SaveFn save_;
    LoadFn cacheLoad_;
    SaveFn cacheSave_;
    Fetch fetch_;
    bool loaded_ = false;

    std::vector<std::string> urlsLocked() const { std::vector<std::string> v; for (auto &i : sh_->list) v.push_back(i.url); return v; }

    static void pause(const std::shared_ptr<Shared> &sh, int ms) {
        for (int t = 0; t < ms && !sh->stop.load(); t += 10) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Baixa e le um manifest (ate 2 tentativas se o servidor nao respondeu ou esta com problema).
    static bool fetchOne(const Fetch &fetch, const std::shared_ptr<Shared> &sh, const std::string &url, Info &out, std::string &err) {
        std::string body;
        int st = 0;
        for (int a = 0; a < 2; a++) {
            body.clear();
            try { st = fetch ? fetch(url, body, kMaxManifest) : 0; } catch (...) { st = 0; body.clear(); }
            if (st >= 200 && st < 300) break;
            if (st >= 400 && st < 500 && st != 408 && st != 429) break;     // recusado de vez: tentar de novo nao muda
            if (a == 0) pause(sh, 600);
            if (sh->stop.load()) { err = "cancelado"; return false; }
        }
        if (!(st >= 200 && st < 300)) { err = httpWhy(st); return false; }
        if (body.size() > kMaxManifest) { err = "manifest.json grande demais (acima de 128 KB)"; return false; }
        if (body.empty()) { err = "resposta vazia"; return false; }
        out.url = url;
        return parseManifest(body, out, err);
    }

    void kick(int delayMs) {
        auto sh = sh_;
        int spawn = 0;
        {
            std::lock_guard<std::mutex> l(sh->m);
            if (sh->stop.load()) return;
            int pend = 0;
            for (auto &i : sh->list) if (i.state == Pending || (i.stale && i.state == Ready)) pend++;
            if (pend == 0) return;
            spawn = std::min(pend, (int)kManifestWorkers) - sh->nrun;       // as que ja rodam pegam os pendentes sozinhas
            if (spawn <= 0) return;
            sh->nrun += spawn; sh->running = true;
        }
        for (size_t i = 0; i < ths_.size();) {                          // recolhe as que ja terminaram
            if (ths_[i].second->load()) { if (ths_[i].first.joinable()) ths_[i].first.join(); ths_.erase(ths_.begin() + (long)i); } else i++;
        }
        Fetch fetch = fetch_;
        auto logf = log;
        SaveFn csave = cacheSave_;
        for (int w = 0; w < spawn; w++) {
          auto done = std::make_shared<std::atomic<bool>>(false);
          std::thread nt([sh, fetch, logf, delayMs, csave, done] {
            struct Fin { std::shared_ptr<std::atomic<bool>> d; ~Fin() { d->store(true); } } fin{done};
            bgPrio();
            try {
                pause(sh, delayMs);
                for (;;) {
                    std::string url; bool fromCache = false;
                    {
                        std::lock_guard<std::mutex> l(sh->m);
                        if (sh->stop.load()) { if (--sh->nrun <= 0) { sh->nrun = 0; sh->running = false; } return; }
                        Info *next = nullptr;
                        for (auto &i : sh->list) if (i.state == Pending) { next = &i; break; }
                        if (!next) for (auto &i : sh->list) if (i.stale && i.state == Ready) { next = &i; fromCache = true; break; }
                        if (!next) { if (--sh->nrun <= 0) { sh->nrun = 0; sh->running = false; } return; }
                        url = next->url;
                        if (fromCache) next->stale = false;                 // a copia salva continua Ready enquanto atualiza
                        else { next->state = Loading; sh->ver++; }
                    }
                    Info got; std::string err;
                    bool ok = false;
                    try { ok = fetchOne(fetch, sh, url, got, err); } catch (...) { ok = false; err = "erro interno ao ler o manifest"; }
                    {
                        std::lock_guard<std::mutex> l(sh->m);
                        for (auto &i : sh->list) {
                            if (i.url != url || i.state != (fromCache ? Ready : Loading)) continue;     // foi removido (ou mandado baixar de novo) enquanto baixava
                            if (ok) { i.id = got.id; i.name = got.name; i.types = got.types; i.catalogs = got.catalogs; i.hasCatalog = got.hasCatalog; i.hasMeta = got.hasMeta; i.hasStream = got.hasStream; i.metaPrefixes = got.metaPrefixes; i.streamPrefixes = got.streamPrefixes; i.streamTypes = got.streamTypes; i.state = Ready; i.stale = false; i.error.clear(); }
                            else if (!fromCache) { i.state = Failed; i.error = err; }      // falhou com copia salva: a copia continua valendo
                            sh->ver++;
                            break;
                        }
                    }
                    if (ok && csave) {                                  // grava a copia para a proxima abertura
                        std::string txt; { std::lock_guard<std::mutex> l(sh->m); txt = serializeInfos(sh->list); }
                        try { csave(txt); } catch (...) {}
                    }
                    if (logf) {
                        try {
                            if (ok) logf("addon-ok " + hostOf(url) + " tipos=" + std::to_string(got.types.size()) + " catalogos=" + std::to_string(got.catalogs.size()));
                            else logf("addon-falhou " + hostOf(url) + " " + err);
                        } catch (...) {}
                    }
                    pause(sh, 60);                                  // respiro entre addons: a rede continua livre para capas e video
                }
            } catch (...) {
                std::lock_guard<std::mutex> l(sh->m);
                if (--sh->nrun <= 0) { sh->nrun = 0; sh->running = false; }   // excecao solta numa thread fecharia o app inteiro
            }
          });
          ths_.emplace_back(std::move(nt), done);
        }
    }
};

}  // namespace addons
