#pragma once
#include "thrprio.hpp"
#include <ctime>
// Logica do app independente de plataforma (testavel no PC).
#include "addoncat.hpp"
#include "torrent2http.hpp"
#include "addons.hpp"
#include "kick.hpp"
#include "kickapi.hpp"
#include "kickkey.hpp"
#include "m3u.hpp"
#include "urlutil.hpp"
#include "xtload.hpp"
#include "xtmeta.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <functional>
#include <new>
#include <cstdio>
#include <string>
#include <vector>

enum class Tab { Kick = 0, Channels = 1, Movies = 2, Series = 3 };

// Motivo legivel para uma falha de rede (para a tela mostrar POR QUE a lista nao baixou, em vez de so "falhou").
// st = status HTTP da ultima consulta (0 = nem chegou a ter resposta).
inline std::string httpReason(int st) {
    if (st <= 0) return "sem resposta do servidor (internet/DNS do PS4 ou provedor fora do ar)";
    if (st == 401 || st == 403) return "o provedor recusou o acesso (HTTP " + std::to_string(st) + "): conta bloqueada/expirada ou este IP nao e aceito";
    if (st == 404) return "link nao encontrado no provedor (HTTP 404)";
    if (st == 429 || st == 458 || st == 884) return "limite de conexoes do provedor (HTTP " + std::to_string(st) + "): a conta ja esta em uso em outro lugar";
    if (st >= 500) return "o provedor esta com problema (HTTP " + std::to_string(st) + ")";
    return "HTTP " + std::to_string(st);
}
// Inicio da resposta, limpo para caber numa linha da tela (so ASCII imprimivel). Vazio se nao havia texto.
inline std::string bodyPreview(const std::string &b, size_t maxLen = 90) {
    std::string o;
    for (unsigned char c : b) {
        if (o.size() >= maxLen) break;
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        if (c < 32 || c > 126) continue;
        if (c == ' ' && (o.empty() || o.back() == ' ')) continue;
        o += (char)c;
    }
    return o;
}

// A camada PS4 (src/ps4_platform.cpp) implementa isto.
// Um item do historico ("Assistido recentemente"): filme ou episodio com o ponto onde parou.
struct WatchRec {
    std::string id;                 // URL do video (chave)
    std::string title;              // titulo que aparece no player / na lista
    std::string series, logo;       // serie (so episodio) e capa
    int season = 0, episode = 0;
    bool isEpisode = false;
    long long pos = 0, dur = 0;     // segundos
};

struct Platform {
    virtual ~Platform() {}
    virtual bool httpGet(const std::string &url, std::string &body) = 0;
    // Download grande (lista M3U): entrega em pedacos para 'sink' (false = cancelar) em vez de montar tudo na memoria.
    // true = baixou tudo. A versao padrao usa httpGet (testes / plataformas simples).
    virtual bool httpStream(const std::string &url, const std::function<bool(const char *, size_t)> &sink) {
        std::string body;
        if (!httpGet(url, body)) return false;
        return sink(body.data(), body.size());
    }
    virtual bool wasCancelled() { return false; }   // o ultimo httpStream foi cancelado pelo usuario?
    virtual void play(const std::string &url, const std::string &title) = 0;
    virtual void playAt(const std::string &url, const std::string &title, long long /*startSec*/) { play(url, title); }   // comeca no minuto indicado
    virtual void watchBegin(const WatchRec & /*meta*/) {}                    // avisa o que vai tocar (para gravar o historico); chamar ANTES de play/playAt
    virtual void watchList(std::vector<WatchRec> & /*out*/) {}               // historico, do mais recente para o mais antigo
    // Opcional: lista de episodios da temporada (para L1/R1 pular no player). Padrao: limpa.
    virtual void setEpisodeList(const std::vector<std::string> & /*urls*/,
                                const std::vector<std::string> & /*titles*/, int /*index*/) {}
    virtual void requestText(const std::string &prompt) = 0; // abre o teclado (IME); depois chame UI::onText
    // Consulta a API da Kick (o Cloudflare da Kick recusa clientes que "parecem robo": a plataforma pode tentar outros cabecalhos).
    virtual bool httpGetKick(const std::string &url, std::string &body) { return httpGet(url, body); }
    // API oficial da Kick (POST do token + GET com "Authorization: Bearer"). Padrao: sem suporte.
    virtual bool httpApi(const char * /*method*/, const std::string & /*url*/, const std::string & /*authHeader*/, const std::string & /*body*/,
                         std::string & /*out*/, int & /*status*/) { return false; }
    virtual std::string lastBodyHead() { return ""; }                                // primeiros bytes da ultima lista baixada (para mostrar o que o provedor respondeu)
    // Consulta PEQUENA com limite de tamanho (manifest de addon): nao pode guardar mais que ~maxBytes na memoria. Retorna o status HTTP (0 = sem resposta).
    // A versao padrao usa httpGet (testes / plataformas simples); o chamador descarta o que passar do limite.
    virtual int httpGetCapped(const std::string &url, std::string &body, size_t /*maxBytes*/) { return httpGet(url, body) ? 200 : lastHttpStatus(); }
    virtual int lastHttpStatus() { return 0; }                                       // status HTTP da ultima consulta (0 = sem resposta)
    virtual std::string loadSetting(const std::string &) { return ""; }              // dados guardados (ex.: "m3u", "kick")
    virtual void saveSetting(const std::string &, const std::string &) {}
    // Arquivo maior que uma configuracao (ex.: copia dos manifests dos addons): gravacao atomica (arquivo temporario + renomear).
    virtual std::string loadBlob(const std::string & /*name*/, size_t /*maxBytes*/) { return ""; }
    virtual void saveBlob(const std::string & /*name*/, const std::string & /*data*/) {}
    // Copia local da lista M3U (para nao baixar tudo a cada abertura do app).
    // cacheLoad: entrega em pedacos a copia salva DESTA url; false = nao existe / url diferente / cancelado / erro.
    virtual bool cacheLoad(const std::string & /*url*/, const std::function<bool(const char *, size_t)> & /*sink*/) { return false; }
    virtual void cacheBegin() {}                                   // vai comecar um download: comece a gravar
    virtual void cacheWrite(const char * /*d*/, size_t /*n*/) {}   // pedaco baixado, em ordem
    virtual void cacheEnd(const std::string & /*url*/, bool /*complete*/) {}   // complete=true: a copia vira a lista salva (senao descarta e mantem a antiga)
    virtual void cacheClear() {}                                   // apaga a copia salva
    virtual void busy(const std::string & /*msg*/) {}              // vai fazer uma consulta de rede que bloqueia: desenhe "carregando" agora
};

// Painel Xtream ativo: so as categorias estao na memoria; os itens vem da API quando a categoria abre.
struct XtState { bool active = false; XtreamAcct acct; };

struct App {
    Platform &pf;
    Playlist list;
    std::string lastStatus = "Pronto";
    XtState xt;
    XtreamAcct metaAcct;                                   // conta do painel para sinopse/nota (tambem com lista M3U comum)
    std::unordered_map<std::string, DetailMeta> metaCache; // "m:<id>" filmes, "s:<id>" series
    bool prefetch = false;                                 // painel Xtream: baixa as categorias todas em segundo plano ao conectar
    int prefetchDeferFrames = 0;                           // apos conectar, espera antes de saturar a rede
    kickapi::Client kickClient;                            // token da API oficial da Kick (em cache)
    addons::Manager addonMgr;                              // addons estilo Stremio (parte 1): links salvos + id/nome/tipos/catalogos em segundo plano
    struct AddonCatRef { std::string addonUrl, type, id, genre; bool skipOk = false, more = false; int nextSkip = 0; };
    struct AddonSrc { std::string addonUrl, type, id; };       // de que addon veio um filme/serie
    std::vector<AddonCatRef> addonCats_;                   // categorias dos addons (Category::id = posicao aqui)
    std::unordered_map<std::string, AddonSrc> addonSrc_;   // "stremio:movie/ID" ou nome da serie -> de que addon veio
    std::unordered_map<std::string, uint32_t> addonChanIdx_;      // "stremio:tv/ID" -> posicao em list.channels (canais vindos de addons)
    std::unordered_map<std::string, uint32_t> addonMovieIdx_;   // "stremio:movie/ID" -> posicao em list.movies (o mesmo filme em varios catalogos = 1 entrada)
    std::string addonSig_; unsigned addonSeenVer_ = ~0u;
    addons::Service addonSvc;                              // addons estilo Stremio (parte 2): paginas de catalogo (busca/skip) e meta em segundo plano
    explicit App(Platform &p) : pf(p) { kickClient.setCredentials(kickClientId(), kickClientSecret()); }
    ~App() { stopPrefetch(0.3); stopHeroInfo(0.3); }
    App(const App &) = delete;
    App &operator=(const App &) = delete;

    void say(const std::string &m) { lastStatus = m; }

    // ---- Addons (parte 1). Tudo roda fora da thread da tela; a lista fica em /data/kickiptv_addons.txt (configuracao "addons").
    // Chamar so da thread principal. delayMs: espera antes de consultar a rede (o app termina de abrir primeiro).
    // Lista IPTV e addons NAO se misturam: com a fonte "Lista IPTV" os addons nem sao iniciados (nenhuma consulta de rede). Eles so ligam quando
    // o usuario escolhe a fonte Addons ou abre as configuracoes de addons (addonsEnsure).
    bool addonsRunning_ = false;
    void addonsStart(int delayMs = 4000) {
        const std::string sm = pf.loadSetting("srcmode");
        if (sm == "iptv" || (sm != "addons" && !pf.loadSetting("m3u").empty())) return;
        addonsRunning_ = true; addonsStartReal(delayMs);
    }
    void addonsEnsure() { if (!addonsRunning_) { addonsRunning_ = true; addonsStartReal(0); } }
    void addonsStartReal(int delayMs) {
        Platform *plat = &pf;
        addons::Fetch fetch = [plat](const std::string &u, std::string &b, size_t cap) { return plat->httpGetCapped(u, b, cap); };
        addonMgr.setIo([plat] { return plat->loadSetting("addons"); },
                       [plat](const std::string &v) { plat->saveSetting("addons", v); },
                       fetch);
        addonSvc.setFetch(fetch);
        addonMgr.setCacheIo([plat] { return plat->loadBlob("addoncache", addons::kMaxCache + 1024); },     // abre JA com as categorias (copia dos manifests)
                            [plat](const std::string &v) { plat->saveBlob("addoncache", v); });
        addonMgr.start(delayMs);
    }
    // Parte 2: pede uma pagina do catalogo 'catIdx' do addon 'addonIdx' (search vazio = sem busca; skip 0 = primeira pagina) ou o meta de um titulo.
    // Nao bloqueia: guarde a 'key' e pergunte depois (addonSvc.state / catalogGet / metaGet, relendo so quando addonSvc.version() mudar).
    bool addonCatalog(size_t addonIdx, size_t catIdx, const std::string &search, int skip, std::string &key) {
        addons::Info a;
        if (!addonMgr.get(addonIdx, a) || a.state != addons::Ready) { say("Addon: o manifest ainda nao foi lido"); return false; }
        if (catIdx >= a.catalogs.size()) { say("Addon: catalogo inexistente"); return false; }
        std::string err;
        if (!addonSvc.requestCatalog(a, a.catalogs[catIdx], search, skip, key, err)) { say("Addon: " + err); return false; }
        return true;
    }

    // =====================================================================================================================
    // Addons Stremio como FONTE de Filmes e Series (sem lista M3U): cada catalogo do addon vira uma categoria, o meta traz sinopse e
    // episodios, e o video vem do /stream dos addons. Os pedidos de rede rodam na thread do addonSvc; aqui a thread principal so espera
    // (com limite de tempo, como no painel Xtream) e monta as listas. Filmes e episodios guardam um endereco interno "stremio:..." que o
    // app troca pelo link de video na hora de assistir (addonResolve).
    // =====================================================================================================================
    bool addonMode = false;                                    // ha catalogos de addon: Filmes e Series vem deles
    bool lazyBrowse() const { return xt.active || addonMode; }   // categorias que so abrem (baixam) quando escolhidas
    static constexpr int kAddonWaitMs = 12000;                 // espera maxima por uma consulta (catalogo / meta)
    static constexpr size_t kAddonMaxCatItems = 400;           // itens por categoria (paginas extras abrem ao chegar no fim da lista)

    // Chamar sempre (ex.: a cada 0,25 s): quando os manifests mudam, refaz as categorias. true = as listas mudaram.
    std::string srcMode;                                       // fonte de filmes/series escolhida: "iptv" | "addons" | "" (automatico: addons quando houver catalogo)
    void addonResetSig() { addonSig_.clear(); addonSeenVer_ = ~0u; }      // forca refazer as categorias dos addons na proxima conferencia
    bool addonsPoll() {
        if (srcMode == "iptv") { if (addonMode) { addonMode = false; addonSig_.clear(); } return false; }
        if (addonMode && !list.xtream) addonResetSig();                     // a lista M3U foi recarregada por cima: refaz
        const unsigned v = addonMgr.version();
        if (v == addonSeenVer_) return false;
        addonSeenVer_ = v;
        return rebuildAddonLists();
    }

    bool rebuildAddonLists() {
        std::vector<addons::Info> infos = addonMgr.snapshot();
        std::vector<AddonCatRef> refs; std::vector<std::string> names;
        size_t providers = 0;
        for (auto &a : infos) {
            if (a.state != addons::Ready || !a.hasCatalog) continue;
            bool any = false;
            for (auto &c : a.catalogs) if (addonCatalogUsable(c)) { any = true; break; }
            if (any) providers++;
        }
        std::string sig;
        auto push = [&](const addons::Info &a, const addons::Catalog &c, const std::string &genre, const std::string &label) {
            AddonCatRef r; r.addonUrl = a.url; r.type = c.type; r.id = c.id; r.genre = genre; r.skipOk = c.supports("skip");
            refs.push_back(r);
            names.push_back(label + (providers > 1 ? "  -  " + (a.name.empty() ? addons::hostOf(a.url) : a.name) : std::string()));
            sig += a.url + "|" + c.type + "|" + c.id + "|" + genre + "|" + names.back() + "\n";
        };
        for (auto &a : infos) {
            if (a.state != addons::Ready || !a.hasCatalog) continue;
            const addons::Catalog *genreCat[2] = {nullptr, nullptr};          // por tipo: o 1o catalogo que lista generos vira uma categoria por genero
            for (auto &c : a.catalogs) {
                if (c.type == "tv") continue;   // canais so pela lista IPTV (addons de TV quase nunca tem HTTP tocavel no PS4)
                if (c.type != "movie" && c.type != "series") continue;
                const addons::Extra *g = c.extra("genre");
                const int ti = c.type == "movie" ? 0 : 1;
                if (g && !g->options.empty() && !genreCat[ti]) genreCat[ti] = &c;
                if (addonCatalogUsable(c)) push(a, c, "", c.name);
            }
            for (int ti = 0; ti < 2; ti++) {
                if (!genreCat[ti]) continue;
                for (auto &opt : genreCat[ti]->extra("genre")->options) push(a, *genreCat[ti], opt, addonGenreName(opt));
            }
        }
        if (refs.empty()) {                                    // nenhum catalogo (addon removido/offline): sai do modo addons
            if (!addonMode) return false;
            purgeAddonChannels();
            addonMode = false; addonSig_.clear(); addonCats_.clear(); addonSrc_.clear(); addonMovieIdx_.clear();
            std::vector<Entry>().swap(list.movies); list.movieCats.clear(); list.seriesCats.clear(); list.seriesTree.clear(); list.seriesInfo.clear(); list.seriesEpisodes = 0;
            list.xtream = false;
            return true;
        }
        if (sig == addonSig_) return false;
        addonSig_ = sig; addonMode = true; addonCats_ = refs;
        std::vector<Entry>().swap(list.movies);                // canais (se houver lista M3U) ficam; filmes e series passam a vir dos addons
        list.movieCats.clear(); list.seriesCats.clear(); list.seriesTree.clear(); list.seriesInfo.clear(); list.seriesEpisodes = 0;
        addonSrc_.clear(); addonMovieIdx_.clear();
        purgeAddonChannels();                                  // canais da lista IPTV ficam; so saem as categorias de canais dos addons (refeitas abaixo)
        size_t nTv = 0;
        for (size_t i = 0; i < refs.size(); i++) {
            Category c; c.name = names[i]; c.id = std::to_string(i); c.lazy = true; c.loaded = false;
            if (refs[i].type == "tv") { c.id = "a:" + std::to_string(i); list.channelCats.push_back(std::move(c)); nTv++; }    // depois das categorias da lista IPTV
            else (refs[i].type == "movie" ? list.movieCats : list.seriesCats).push_back(std::move(c));
        }
        list.xtream = true;                                    // categorias sob demanda (mesmo caminho do painel Xtream)
        say("Addons: " + std::to_string(list.movieCats.size()) + " catalogos de filmes | " + std::to_string(list.seriesCats.size()) + " de series" +
            (nTv ? " | " + std::to_string(nTv) + " de canais" : std::string()));
        return true;
    }
    static bool isAddonChanId(const std::string &id) { return id.size() > 2 && id[0] == 'a' && id[1] == ':'; }     // categoria de canais que veio de um addon
    void purgeAddonChannels() {
        auto &cv = list.channelCats;
        cv.erase(std::remove_if(cv.begin(), cv.end(), [](const Category &c) { return isAddonChanId(c.id); }), cv.end());
        addonChanIdx_.clear();
    }
    static std::string addonGenreName(const std::string &g) {            // generos do Stremio (ingles) -> portugues; o que nao esta na tabela fica como veio
        static const char *tbl[][2] = {{"Action","Ação"},{"Adventure","Aventura"},{"Animation","Animação"},{"Biography","Biografia"},{"Comedy","Comédia"},{"Crime","Crime"},
            {"Documentary","Documentário"},{"Drama","Drama"},{"Family","Família"},{"Fantasy","Fantasia"},{"History","História"},{"Horror","Terror"},{"Music","Música"},
            {"Musical","Musical"},{"Mystery","Mistério"},{"Romance","Romance"},{"Sci-Fi","Ficção científica"},{"Science Fiction","Ficção científica"},{"Sport","Esporte"},
            {"Thriller","Suspense"},{"War","Guerra"},{"Western","Faroeste"},{"Film-Noir","Film noir"},{"Game-Show","Game show"},{"News","Notícias"},{"Reality-TV","Reality"},
            {"Talk-Show","Talk show"},{"Short","Curta-metragem"},{"Kids","Infantil"},{"Soap","Novela"},{"Action & Adventure","Ação e aventura"},{"Sci-Fi & Fantasy","Ficção e fantasia"}};
        for (auto &r : tbl) if (g == r[0]) return r[1];
        return g;
    }
    // catalogo que da para abrir sozinho: filme/serie, sem parametro obrigatorio alem de busca/paginacao... e que nao e so de busca
    static bool addonCatalogUsable(const addons::Catalog &c) {
        if (c.type != "movie" && c.type != "series" && c.type != "tv") return false;
        for (auto &e : c.extras) if (e.required) return false;
        return true;
    }

    // Espera (com limite) o pedido terminar. A thread principal fica aqui, como no painel Xtream; a rede roda no addonSvc.
    int addonWait(const std::string &key, const char *msg, int ms = kAddonWaitMs) {
        auto t0 = std::chrono::steady_clock::now(); int tick = 0;
        for (;;) {
            int st = addonSvc.state(key);
            if (st == addons::Ready || st == addons::Failed || st < 0) return st;
            if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(ms)) return addons::Failed;
            if (tick++ % 8 == 0) pf.busy(msg);
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        }
    }

    static std::string addonYear(const std::string &releaseInfo) {          // "2016" | "2016-2020" | "2016-" -> "2016"
        if (releaseInfo.size() >= 4 && std::isdigit((unsigned char)releaseInfo[0]) && std::isdigit((unsigned char)releaseInfo[1]) && std::isdigit((unsigned char)releaseInfo[2]) && std::isdigit((unsigned char)releaseInfo[3])) return releaseInfo.substr(0, 4);
        return "";
    }
    static std::string addonTitle(const addons::Item &it) {                  // o ano no nome vira o selo de ano da pagina de detalhes
        std::string y = addonYear(it.releaseInfo);
        if (y.empty() || it.name.find("(" + y + ")") != std::string::npos) return it.name;
        return it.name + " (" + y + ")";
    }
    static int addonRate10(const std::string &imdb) { double r = atof(imdb.c_str()); return (r > 0 && r <= 10) ? (int)(r * 10 + 0.5) : 0; }

    // Poe os itens de uma pagina nas listas. cat != nullptr: tambem entram na categoria (na ordem do addon). Retorna quantos itens novos entraram.
    size_t addonAddItems(Tab t, const addons::Info &a, const std::vector<addons::Item> &items, Category *cat) {
        size_t added = 0;
        std::unordered_set<uint32_t> haveIdx; std::unordered_set<std::string> haveName;
        if (cat) { for (uint32_t i : cat->items) haveIdx.insert(i); for (auto &n : cat->series) haveName.insert(n); }
        for (const auto &it : items) {
            if (it.id.empty()) continue;
            if (t == Tab::Channels) {                                           // canal ao vivo de addon (tipo tv)
                const std::string ref = "stremio:tv/" + it.id;
                uint32_t idx;
                auto f = addonChanIdx_.find(ref);
                if (f != addonChanIdx_.end() && f->second < list.channels.size()) idx = f->second;
                else {
                    Entry e; e.kind = Kind::Channel; e.name = it.name.empty() ? it.id : it.name; e.url = ref; e.logo = it.poster;
                    list.channels.push_back(std::move(e));
                    idx = (uint32_t)list.channels.size() - 1;
                    addonChanIdx_[ref] = idx;
                }
                if (cat && haveIdx.insert(idx).second) { cat->items.push_back(idx); added++; }
            } else if (t == Tab::Movies) {
                const std::string ref = "stremio:movie/" + it.id;
                uint32_t idx;
                auto f = addonMovieIdx_.find(ref);
                if (f != addonMovieIdx_.end()) idx = f->second;
                else {
                    Entry e; e.kind = Kind::Movie; e.name = addonTitle(it); e.url = ref; e.logo = it.poster; e.rate10 = addonRate10(it.imdbRating);
                    list.movies.push_back(std::move(e));
                    idx = (uint32_t)list.movies.size() - 1;
                    addonMovieIdx_[ref] = idx; addonSrc_[ref] = AddonSrc{a.url, "movie", it.id};
                }
                if (cat && haveIdx.insert(idx).second) { cat->items.push_back(idx); added++; }
            } else {
                std::string name = addonTitle(it);
                auto si = list.seriesInfo.find(name);
                if (si != list.seriesInfo.end() && si->second.id != it.id) name += " [" + it.id + "]";       // duas series com o mesmo nome
                if (list.seriesInfo.find(name) == list.seriesInfo.end()) {
                    list.seriesInfo[name] = SeriesRef{it.id, it.poster, "", dm::trimA(it.description)};
                    addonSrc_[name] = AddonSrc{a.url, "series", it.id};
                }
                if (cat && haveName.insert(name).second) { cat->series.push_back(name); added++; }
            }
        }
        return added;
    }

    bool addonLoadPage(Tab t, Category &c, AddonCatRef &ref, int skip) {
        addons::Info a;
        if (!addonMgr.find(ref.addonUrl, a)) { say("Falha ao carregar: o addon nao esta mais na lista"); return false; }
        const addons::Catalog *cat = nullptr;
        for (auto &k : a.catalogs) if (k.type == ref.type && k.id == ref.id) { cat = &k; break; }
        if (!cat) { say("Falha ao carregar: o catalogo nao existe mais no addon"); return false; }
        std::string key, err;
        if (!addonSvc.requestCatalog(a, *cat, "", skip, key, err, ref.genre)) { say("Falha ao carregar: " + err); return false; }
        const std::string msg = "Carregando \"" + c.name + "\"...";
        int st = addonWait(key, msg.c_str());
        addons::CatalogPage pg;
        if (st != addons::Ready || addonSvc.catalogGet(key, pg, err) != addons::Ready) {
            if (st == addons::Failed && err.empty()) addonSvc.catalogGet(key, pg, err);
            say("Falha ao carregar \"" + c.name + "\": " + (err.empty() ? std::string("o addon nao respondeu") : err));
            return false;
        }
        addonAddItems(t, a, pg.items, &c);
        ref.nextSkip = pg.nextSkip; ref.more = pg.more;
        return true;
    }

    bool ensureAddonCategory(Tab t, int idx) {
        std::vector<Category> &cv = t == Tab::Channels ? list.channelCats : t == Tab::Movies ? list.movieCats : list.seriesCats;
        if (idx < 0 || idx >= (int)cv.size()) return false;
        Category &c = cv[idx];
        if (!c.unloaded()) return true;
        const size_t ri = (size_t)atoi(c.id.c_str() + (isAddonChanId(c.id) ? 2 : 0));
        if (c.id.empty() || ri >= addonCats_.size()) return false;
        say("Carregando \"" + c.name + "\"...");
        pf.busy("Carregando \"" + c.name + "\"...");
        c.items.clear(); c.series.clear();
        addonCats_[ri].more = false; addonCats_[ri].nextSkip = 0;
        if (!addonLoadPage(t, c, addonCats_[ri], 0)) return false;
        c.loaded = true;
        say(c.name + ": " + std::to_string(c.size()) + " itens");
        return true;
    }
    // Carrega em SEGUNDO PLANO (uma por vez, sem bloquear) as categorias dos addons que ainda nao foram abertas: antes o conteudo de cada
    // categoria so aparecia depois de passar por ela. Chamar a cada ~250 ms no menu. true = entrou conteudo novo (redesenhar).
    struct AddonPf { std::string key; int t; int idx; };
    std::vector<AddonPf> addonPf_;                        // pedidos de categoria em andamento (ate kAddonPfInFlight ao mesmo tempo)
    std::string addonPfSig_; int addonPfDone_ = 0, addonPfTotal_ = 0, addonPfShown_ = -1; bool addonPfBusy_ = false;
    std::unordered_set<std::string> addonPfTried_;
    std::vector<std::pair<int, int>> addonDropped_;       // (tipo 0 filmes/1 series/2 canais, posicao) das categorias vazias removidas; a tela consome
    std::vector<std::pair<int, int>> addonTakeDropped() { auto v = std::move(addonDropped_); addonDropped_.clear(); return v; }
    static constexpr size_t kAddonPfInFlight = 8;
    // Baixa as categorias em segundo plano (varias ao mesmo tempo) e as preenche na thread principal, como a lista M3U: "Carregando catalogo... N/M".
    bool addonPrefetchTick() {
        if (!addonMode || addonCats_.empty()) { addonPf_.clear(); return false; }
        if (addonPfSig_ != addonSig_) { addonPfSig_ = addonSig_; addonPf_.clear(); addonPfTried_.clear(); addonPfDone_ = 0; addonPfTotal_ = -1; addonPfShown_ = -1; addonPfBusy_ = false; }
        auto vec = [&](int t) -> std::vector<Category> & { return t == 2 ? list.channelCats : t == 0 ? list.movieCats : list.seriesCats; };
        auto tabOf = [](int t) { return t == 2 ? Tab::Channels : t == 0 ? Tab::Movies : Tab::Series; };
        auto refIdx = [&](const Category &c) -> long { if (c.id.empty()) return -1; const bool ch = isAddonChanId(c.id); if (c.id.size() <= (ch ? 2u : 0u)) return -1; long ri = atol(c.id.c_str() + (ch ? 2 : 0)); return ri >= 0 && (size_t)ri < addonCats_.size() ? ri : -1; };
        auto eligible = [&](int t, const Category &c) { return c.unloaded() && !(t == 2 && !isAddonChanId(c.id)) && refIdx(c) >= 0; };
        if (addonPfTotal_ < 0) {                                           // primeira vez com estas categorias: conta quantas vao carregar
            addonPfTotal_ = 0;
            for (int t : {0, 1, 2}) for (auto &c : vec(t)) if (eligible(t, c)) addonPfTotal_++;
        }
        bool changed = false;
        const auto t0 = std::chrono::steady_clock::now();
        // 1) recolhe o que ja chegou (no maximo ~12 ms por chamada: a tela nao trava)
        for (size_t i = 0; i < addonPf_.size();) {
            const int st = addonSvc.state(addonPf_[i].key);
            if (st == addons::Pending || st == addons::Loading) { i++; continue; }
            if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > 0.012) break;
            AddonPf pf1 = addonPf_[i]; addonPf_.erase(addonPf_.begin() + i);
            addonPfDone_++;
            std::vector<Category> &cv = vec(pf1.t);
            if (st != addons::Ready || pf1.idx < 0 || pf1.idx >= (int)cv.size()) continue;
            Category &c = cv[pf1.idx];
            if (!c.unloaded()) continue;                                    // o usuario ja abriu esta categoria
            const long ri = refIdx(c); if (ri < 0) continue;
            addons::CatalogPage pg; std::string err; addons::Info a;
            if (addonSvc.catalogGet(pf1.key, pg, err) != addons::Ready || !addonMgr.find(addonCats_[ri].addonUrl, a)) continue;
            c.items.clear(); c.series.clear();
            addonAddItems(tabOf(pf1.t), a, pg.items, &c);
            addonCats_[ri].nextSkip = pg.nextSkip; addonCats_[ri].more = pg.more;
            c.loaded = true;
            changed = true;
            if (c.items.empty() && c.series.empty()) {                      // categoria sem nenhum titulo: some da lista (a tela ajusta o cursor)
                cv.erase(cv.begin() + pf1.idx);
                for (auto &o : addonPf_) if (o.t == pf1.t && o.idx > pf1.idx) o.idx--;
                addonDropped_.push_back({pf1.t, pf1.idx});
            }
        }
        // 2) completa a fila de pedidos
        for (int t : {0, 1, 2}) {
            if (addonPf_.size() >= kAddonPfInFlight) break;
            std::vector<Category> &cv = vec(t);
            for (int i = 0; i < (int)cv.size() && addonPf_.size() < kAddonPfInFlight; i++) {
                Category &c = cv[i];
                if (!eligible(t, c)) continue;
                const std::string tk = std::to_string(t) + ":" + c.id;
                if (addonPfTried_.count(tk)) continue;
                addonPfTried_.insert(tk);
                const long ri = refIdx(c);
                const AddonCatRef &ref = addonCats_[ri];
                addons::Info a; if (!addonMgr.find(ref.addonUrl, a)) { addonPfDone_++; continue; }
                const addons::Catalog *cat = nullptr;
                for (auto &k : a.catalogs) if (k.type == ref.type && k.id == ref.id) { cat = &k; break; }
                if (!cat) { addonPfDone_++; continue; }
                std::string key, err;
                if (!addonSvc.requestCatalog(a, *cat, "", 0, key, err, ref.genre)) { addonPfDone_++; continue; }
                addonPf_.push_back({key, t, i});
            }
        }
        // 3) progresso
        if (!addonPf_.empty()) {
            addonPfBusy_ = true;
            if (addonPfDone_ > addonPfTotal_) addonPfTotal_ = addonPfDone_;
            if (addonPfShown_ != addonPfDone_) {                            // so redesenha quando o contador anda
                addonPfShown_ = addonPfDone_;
                say("Carregando catalogo... " + std::to_string(addonPfDone_) + "/" + std::to_string(addonPfTotal_) + " categorias");
                changed = true;
            }
        } else if (addonPfBusy_) {
            addonPfBusy_ = false;
            say("Catalogo carregado: " + std::to_string(list.movies.size()) + " filmes | " + std::to_string(list.seriesInfo.size()) + " series | " + std::to_string(list.channels.size()) + " canais");
            changed = true;
        }
        return changed;
    }
    // Chegou ao fim da lista: abre a proxima pagina do catalogo (paginacao do Stremio). true = entraram itens novos.
    bool addonMore(Tab t, const std::string &catId) {
        if (!addonMode || (t != Tab::Movies && t != Tab::Series) || catId.empty()) return false;
        std::vector<Category> &cv = t == Tab::Movies ? list.movieCats : list.seriesCats;
        const size_t ri = (size_t)atoi(catId.c_str());
        if (ri >= addonCats_.size()) return false;
        for (auto &c : cv) {
            if (c.id != catId) continue;
            AddonCatRef &ref = addonCats_[ri];
            if (!c.loaded || !ref.more || c.size() >= kAddonMaxCatItems) return false;
            const size_t before = c.size();
            addonLoadPage(t, c, ref, ref.nextSkip);
            return c.size() > before;
        }
        return false;
    }

    // Busca estilo Stremio: pergunta aos catalogos com busca (type movie/series) e poe os resultados nas listas (fora das categorias): a busca do app acha por nome.
    void addonSearch(const std::string &q) {
        if (!addonMode || q.empty()) return;
        std::vector<addons::Info> infos = addonMgr.snapshot();
        struct Job { std::string key; addons::Info a; Tab t; };
        std::vector<Job> jobs;
        for (auto &a : infos) {
            if (a.state != addons::Ready || !a.hasCatalog) continue;
            for (auto &c : a.catalogs) {
                if (c.type != "movie" && c.type != "series") continue;
                if (!c.supports("search")) continue;
                bool otherRequired = false;
                for (auto &e : c.extras) if (e.required && e.name != "search") otherRequired = true;
                if (otherRequired || jobs.size() >= 5) continue;
                std::string key, err;
                if (addonSvc.requestCatalog(a, c, q, 0, key, err)) jobs.push_back({key, a, c.type == "movie" ? Tab::Movies : Tab::Series});
            }
        }
        for (auto &j : jobs) {
            if (addonWait(j.key, "Buscando nos addons...", 10000) != addons::Ready) continue;
            addons::CatalogPage pg; std::string err;
            if (addonSvc.catalogGet(j.key, pg, err) == addons::Ready) addonAddItems(j.t, j.a, pg.items, nullptr);
        }
    }

    // ---- detalhes (meta)
    static int addonRuntimeMin(const std::string &rt) {              // "148 min" | "2h 28min" | "1h" -> minutos
        int h = 0, m = 0; size_t i = 0;
        while (i < rt.size()) {
            if (!std::isdigit((unsigned char)rt[i])) { i++; continue; }
            int n = 0; while (i < rt.size() && std::isdigit((unsigned char)rt[i])) n = n * 10 + (rt[i++] - '0');
            while (i < rt.size() && rt[i] == ' ') i++;
            if (i < rt.size() && (rt[i] == 'h' || rt[i] == 'H')) h = n; else m = n;
        }
        return h * 60 + m;
    }
    static void addonFillMeta(const addons::Meta &m, DetailMeta &d) {
        d.plot = dm::trimA(m.description); d.backdrop = m.background; d.rating = m.imdbRating; d.poster = m.poster;
        d.runtimeMin = addonRuntimeMin(m.runtime); d.genres = m.genres;
        d.year = addonYear(m.releaseInfo);
    }
    bool addonFetchMetaOne(const addons::Info &a, const std::string &type, const std::string &id, addons::Meta &out, int waitMs) {
        std::string key, err;
        if (!addonSvc.requestMeta(a, type, id, key, err)) return false;
        if (addonWait(key, "Carregando detalhes...", waitMs) != addons::Ready) return false;
        return addonSvc.metaGet(key, out, err) == addons::Ready;
    }
    // Detalhes (sinopse/capa): tenta o addon de origem; se ele nao tem o titulo (ou nao respondeu), tenta ate 2 outros addons que
    // atendem o mesmo tipo/id (ex.: Cinemeta para ids "tt..."). Antes, um addon sem meta deixava o titulo sem descricao e sem capa.
    bool addonFetchMeta(const std::string &addonUrl, const std::string &type, const std::string &id, addons::Meta &out) {
        addons::Info a;
        if (addonMgr.find(addonUrl, a) && addonFetchMetaOne(a, type, id, out, 9000)) return true;
        int tries = 0;
        for (auto &o : addonMgr.snapshot()) {
            if (tries >= 2) break;
            if (o.url == addonUrl || o.state != addons::Ready || !o.hasMeta) continue;
            if (!o.types.empty() && std::find(o.types.begin(), o.types.end(), type) == o.types.end()) continue;
            if (!addons::idHasPrefix(o.metaPrefixes, id)) continue;
            tries++;
            if (addonFetchMetaOne(o, type, id, out, 6000)) return true;
        }
        return false;
    }
    bool addonMovieMeta(const std::string &ref, DetailMeta &m) {
        const std::string key = "am:" + ref;
        auto c = metaCache.find(key);
        if (c == metaCache.end()) {
            auto src = addonSrc_.find(ref);
            if (src == addonSrc_.end()) return false;
            pf.busy("Carregando detalhes...");
            addons::Meta am; DetailMeta d;
            if (!addonFetchMeta(src->second.addonUrl, "movie", src->second.id, am)) return false;
            addonFillMeta(am, d);
            c = metaCache.emplace(key, d).first;
        }
        applyMeta(c->second, m);
        return true;
    }
    // Episodios de uma serie de addon (meta -> videos). true = tem episodios na arvore.
    bool ensureAddonSeries(const std::string &name) {
        auto it = list.seriesTree.find(name);
        if (it != list.seriesTree.end() && !it->second.empty()) return true;
        auto src = addonSrc_.find(name); auto ri = list.seriesInfo.find(name);
        if (src == addonSrc_.end() || ri == list.seriesInfo.end()) { say("Serie sem identificacao no addon"); return false; }
        say("Carregando episodios...");
        pf.busy("Carregando episodios...");
        addons::Meta am;
        if (!addonFetchMeta(src->second.addonUrl, "series", src->second.id, am)) { say("Falha ao carregar os episodios (o addon nao respondeu)"); return false; }
        std::string cover = !am.poster.empty() ? am.poster : ri->second.cover;
        if (ri->second.cover.empty()) ri->second.cover = cover;
        { DetailMeta d; addonFillMeta(am, d); metaCache["as:" + name] = d; if (!am.background.empty()) ri->second.backdrop = am.background; }
        std::map<int, std::vector<Entry>> seasons;
        for (const auto &v : am.videos) {
            if (v.id.empty()) continue;
            Entry e; e.kind = Kind::Series; e.season = v.season; e.episode = v.episode > 0 ? v.episode : 0;
            e.name = v.title.empty() ? "Episodio " + std::to_string(e.episode) : v.title;
            e.url = "stremio:series/" + v.id; e.logo = cover;
            seasons[v.season].push_back(std::move(e));
        }
        if (seasons.size() > 1) seasons.erase(0);                  // temporada 0 = extras/especiais: so fica se for a unica
        if (seasons.empty()) { say("A serie \"" + name + "\" esta sem episodios no addon"); return false; }
        size_t n = 0; for (auto &kv : seasons) n += kv.second.size();
        list.seriesEpisodes += n;
        list.seriesTree[name] = std::move(seasons);
        return true;
    }

    // ---- video: troca "stremio:filme/ID" (ou "stremio:series/ID:T:E") pelos links diretos dos addons de stream, do melhor ao pior.
    // tick (opcional): chamado enquanto espera (desenhar o "aguarde" e ler o cancelar); true = o usuario cancelou.
    std::unordered_set<std::string> addonDirectOk_, addonTorrentOnly_;   // aprendido na sessao: quem ja entregou link direto / so tinha torrent
    // Catalogos como o RealCine usam ids proprios (brs_...): os addons de stream so entendem IMDb (tt...). Acha o IMDb pelo nome (Cinemeta).
    std::map<std::string, std::string> imdbCache_;
    bool imdbLookup(const std::string &type, std::string title, std::string &tt) {
        std::string year;
        { size_t a = title.rfind('('); if (a != std::string::npos && title.size() >= a + 6 && title[a + 5] == ')') { year = title.substr(a + 1, 4); title.erase(a); } }
        while (!title.empty() && (title.back() == ' ' || title.back() == '-')) title.pop_back();
        if (title.empty()) return false;
        const std::string key = type + "|" + title + "|" + year;
        auto it = imdbCache_.find(key); if (it != imdbCache_.end()) { tt = it->second; return !tt.empty(); }
        std::string body, url = "https://v3-cinemeta.strem.io/catalog/" + addons::pctEncode(type) + "/top/search=" + addons::pctEncode(title) + ".json";
        if (!pf.httpGet(url, body)) return false;
        jsonp::Reader r{body.data(), body.data() + body.size()}; Json j;
        if (!jsonp::parseValue(r, j) || !j.isObj()) return false;
        const Json *ms = j.get("metas"); if (!ms || !ms->isArr()) return false;
        std::string first;
        for (const Json &e : ms->arr) {
            const std::string id = e.str("imdb_id", e.str("id"));
            if (id.compare(0, 2, "tt") != 0) continue;
            if (first.empty()) first = id;
            if (!year.empty() && e.str("releaseInfo").compare(0, 4, year) == 0) { first = id; break; }
        }
        imdbCache_[key] = first; tt = first;
        return !first.empty();
    }
    bool addonResolve(const std::string &ref, std::vector<addons::StreamOpt> &out, std::string &err, const std::function<bool()> &tick = nullptr, const std::string &title = std::string()) {
        out.clear();
        const size_t sl = ref.find('/');
        if (!urlIsStremioRef(ref) || sl == std::string::npos || sl <= 8) { err = "endereco do titulo invalido"; return false; }
        const std::string type = ref.substr(8, sl - 8); std::string id = ref.substr(sl + 1);
        if (type != "tv" && id.compare(0, 2, "tt") != 0 && !title.empty()) {
            if (!tick) pf.busy("Procurando o titulo (IMDb)...");
            std::string tt;
            if (imdbLookup(type, title, tt)) { const size_t c = id.find(':'); if (addonSvc.log) addonSvc.log("addon-imdb: " + title.substr(0, 30) + " -> " + tt); id = tt + (c == std::string::npos ? std::string() : id.substr(c)); }
            else if (addonSvc.log) addonSvc.log("addon-imdb-nao-achei: " + title.substr(0, 30));
        }
        std::vector<std::string> keys, keyAddon;
        std::string firstErr;
        {   // Ordem: addons que ja deram link direto, depois os desconhecidos, por ultimo os que so tinham torrent. Antes eram so os 5 primeiros da
            // lista: 5 addons de torrent ocupavam todas as vagas e os addons de link direto nem eram consultados ("nao consigo assistir nada").
            std::vector<addons::Info> ord = addonMgr.snapshot();
            auto rank = [&](const addons::Info &a) { return addonDirectOk_.count(a.url) ? 0 : addonTorrentOnly_.count(a.url) ? 2 : 1; };
            std::stable_sort(ord.begin(), ord.end(), [&](const addons::Info &x, const addons::Info &y) { return rank(x) < rank(y); });
            int nNotReady = 0, nNoStream = 0, nType = 0, nId = 0, nFull = 0;
            for (auto &a : ord) {
                if (a.state != addons::Ready) { nNotReady++; if (addonSvc.log) addonSvc.log("addon-stream-pulou: " + a.name + " (manifest nao carregou)"); continue; }
                if (keys.size() >= 9) { nFull++; continue; }
                std::string k, e;
                if (addons::streamServes(a, type, id)) { if (addonSvc.requestStream(a, type, id, k, e)) { keys.push_back(k); keyAddon.push_back(a.url); } }
                else {
                    const std::vector<std::string> &ts = a.streamTypes.empty() ? a.types : a.streamTypes;
                    bool tOk = ts.empty(); for (auto &t : ts) if (t == type) tOk = true;
                    const char *why = !a.hasStream ? "sem recurso stream" : !tOk ? "tipo nao bate" : "id nao bate (idPrefixes)";
                    if (!a.hasStream) nNoStream++; else if (!tOk) nType++; else nId++;
                    if (addonSvc.log) addonSvc.log("addon-stream-pulou: " + a.name + " (" + why + ") pedido=" + type + "/" + id.substr(0, 20));
                }
            }
            if (keys.empty()) {
                err = "Nenhum addon respondeu para este titulo (" + std::to_string(ord.size()) + " instalados";
                if (nNotReady) err += ", " + std::to_string(nNotReady) + " sem carregar";
                if (nNoStream) err += ", " + std::to_string(nNoStream) + " sem stream";
                if (nType) err += ", " + std::to_string(nType) + " de outro tipo";
                if (nId) err += ", " + std::to_string(nId) + " de outro id";
                err += ")";
                if (addonSvc.log) addonSvc.log("addon-stream-nenhum: " + err);
                return false;
            }
            if (addonSvc.log) addonSvc.log("addon-stream-consultando " + std::to_string(keys.size()) + " addons para " + type + "/" + id.substr(0, 20));
        }
        const auto t0 = std::chrono::steady_clock::now();
        std::chrono::steady_clock::time_point firstOk{}; bool haveFirst = false;
        std::vector<addons::StreamOpt> got;
        unsigned seen = ~0u;
        for (;;) {
            const unsigned v = addonSvc.version();
            if (tick && tick()) { err = "Cancelado"; return false; }
            if (v != seen) {
                seen = v; got.clear();
                for (auto &k : keys) { std::vector<addons::StreamOpt> s; std::string e; if (addonSvc.streamGet(k, s, e) == addons::Ready) for (auto &x : s) got.push_back(std::move(x)); }
                bool anyDirect = false; for (auto &x : got) if (!x.torrent) { anyDirect = true; break; }      // torrent sozinho nao encerra a espera: os addons de link direto ainda podem chegar
                if (anyDirect && !haveFirst) { haveFirst = true; firstOk = std::chrono::steady_clock::now(); }
            }
            int pending = 0;
            for (auto &k : keys) { int st = addonSvc.state(k); if (st == addons::Pending || st == addons::Loading) pending++; }
            const auto now = std::chrono::steady_clock::now();
            if (pending == 0) break;
            if (haveFirst && now - firstOk > std::chrono::milliseconds(2500)) break;       // ja tem link: so da um tempinho para os outros addons
            if (now - t0 > std::chrono::milliseconds(25000)) break;
            if (!tick) pf.busy("Buscando links de video...");
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
        got.clear();
        for (size_t ki = 0; ki < keys.size(); ki++) {                                       // recolhe tudo (pode ter chegado no ultimo instante) e aprende quem serve link direto
            std::vector<addons::StreamOpt> s; std::string e; int st = addonSvc.streamGet(keys[ki], s, e);
            if (st == addons::Ready && !s.empty()) {
                bool anyD = false; for (auto &x : s) if (!x.torrent) anyD = true;
                if (anyD) { addonDirectOk_.insert(keyAddon[ki]); addonTorrentOnly_.erase(keyAddon[ki]); } else addonTorrentOnly_.insert(keyAddon[ki]);
                for (auto &x : s) got.push_back(std::move(x));
            } else if (st == addons::Failed && firstErr.empty()) firstErr = e;
        }
        std::vector<addons::StreamOpt> direct, tors;
        for (auto &x : got) (x.torrent ? tors : direct).push_back(std::move(x));
        if (direct.empty() && tors.empty()) { err = firstErr.empty() ? "Nenhum link encontrado nos addons" : "Nenhum link: " + firstErr; return false; }
        auto byScore = [](const addons::StreamOpt &x, const addons::StreamOpt &y) { return x.score > y.score; };
        std::stable_sort(direct.begin(), direct.end(), byScore);
        // Servidores que recusaram ha pouco (429/403/queda) vao para o fim; no maximo 2 links por servidor para dar variedade (antes 6 links do mesmo
        // servidor ruim ocupavam a lista toda e os outros addons nem eram tentados).
        const auto nowT = std::chrono::steady_clock::now();
        auto isBad = [&](const std::string &u) { auto it = addonBadHost_.find(addons::hostOf(u)); return it != addonBadHost_.end() && nowT - it->second < std::chrono::minutes(10); };
        std::stable_sort(direct.begin(), direct.end(), [&](const addons::StreamOpt &x, const addons::StreamOpt &y) { return !isBad(x.url) && isBad(y.url); });
        std::unordered_set<std::string> seenUrl; std::map<std::string, int> perHost; size_t goodN = 0;
        for (auto &x : direct) {
            if (out.size() >= 8) break;
            if (perHost[addons::hostOf(x.url)]++ >= 2) continue;
            if (seenUrl.insert(x.url).second) { if (type != "tv") urlMarkVod(x.url); if (!isBad(x.url)) goodN++; out.push_back(x); }   // canal (tv) NAO e filme: toca ao vivo
        }
        if (!out.empty() && (goodN > 0 || tors.empty())) return true;
        // So ha torrent (ou os links diretos sao todos de servidores que recusaram): converte em HTTP (Real-Debrid/AllDebrid e/ou servidor na rede local)
        const std::vector<addons::StreamOpt> directKept = out;
        loadTorrentCfg();
        std::stable_sort(tors.begin(), tors.end(), byScore);
        // Cliente torrent embutido (ultimo recurso, sem servidor nem conta): o app baixa direto dos pares e entrega ao player.
        auto builtin = [&](std::vector<addons::StreamOpt> &dst) {
            int n = 0;
            for (auto &c : tors) {
                if (n >= 2) break;
                if (c.infoHash.size() != 40) continue;
                std::string u = "ktorrent://" + c.infoHash + "/" + std::to_string(c.fileIdx) + "?";
                std::string t = c.trackers; size_t p = 0;
                while (p < t.size()) { size_t e = t.find('\n', p); if (e == std::string::npos) e = t.size(); if (e > p) u += "tr=" + addons::pctEncode(t.substr(p, e - p)) + "&"; p = e + 1; }
                addons::StreamOpt o = c; o.torrent = false; o.url = u; o.name = "Torrent direto " + c.name;
                if (type != "tv") urlMarkVod(o.url);
                dst.push_back(o); n++;
            }
        };
        if (rdToken_.empty() && torrentServer_.empty()) {
            out = directKept;
            builtin(out);
            if (out.empty()) { err = "Este titulo so tem TORRENT e nao consegui usar o torrent embutido"; return false; }
            return true;
        }
        out.clear();
        std::string lastErr;
        if (!rdToken_.empty()) {
            const bool isAd = rdToken_.compare(0, 3, "ad:") == 0;                       // "ad:CHAVE" = AllDebrid; sem prefixo = Real-Debrid
            const std::string svc = isAd ? "AllDebrid" : "Real-Debrid";
            const std::string auth = "Bearer " + (isAd ? rdToken_.substr(3) : rdToken_);
            t2h::Api api = [this, auth](bool post, const std::string &u, const std::string &body, std::string &o, int &st) {
                return pf.httpApi(post ? "POST" : "GET", u, auth, body, o, st);
            };
            int tried = 0;
            for (auto &c : tors) {
                if (tried >= 4) break;
                if (tick && tick()) { err = "Cancelado"; return false; }
                tried++;
                if (!tick) pf.busy("Convertendo torrent (" + svc + ")...");
                std::string url, e;
                if (isAd ? t2h::adResolve(api, c, tick, url, e) : t2h::rdResolve(api, c, tick, url, e)) {
                    addons::StreamOpt o = c; o.torrent = false; o.url = url; o.name = svc + " " + c.name;
                    if (type != "tv") urlMarkVod(o.url);
                    out.push_back(o);
                    break;
                }
                lastErr = e;
                if (e.find("invalido") != std::string::npos) break;                // token ruim: nao adianta tentar os outros
            }
        }
        if (!torrentServer_.empty()) {
            int n = 0;
            for (auto &c : tors) {
                if (n >= 2) break;
                addons::StreamOpt o = c; o.torrent = false; o.url = t2h::serverUrl(torrentServer_, c); o.name = "Servidor " + c.name;
                if (type != "tv") urlMarkVod(o.url);
                out.push_back(o); n++;
            }
        }
        builtin(out);                                                                           // por ultimo: torrent embutido
        if (!directKept.empty()) { out.insert(out.end(), directKept.begin(), directKept.end()); return true; }   // convertidos primeiro; os diretos ruins por ultimo
        if (out.empty()) { err = lastErr.empty() ? "Nao consegui converter o torrent em HTTP" : lastErr; return false; }
        return true;
    }
    std::map<std::string, std::chrono::steady_clock::time_point> addonBadHost_;          // servidor -> quando recusou o ultimo link
    void addonNoteBadHost(const std::string &url) { addonBadHost_[addons::hostOf(url)] = std::chrono::steady_clock::now(); }

    // Torrent -> HTTP (configuracao guardada: token do Real-Debrid e/ou endereco do servidor de torrent)
    std::string rdToken_, torrentServer_; bool torrentCfgLoaded_ = false;
    void loadTorrentCfg() { if (torrentCfgLoaded_) return; torrentCfgLoaded_ = true; rdToken_ = pf.loadSetting("rdtoken"); torrentServer_ = pf.loadSetting("tserver"); }
    const std::string &rdToken() { loadTorrentCfg(); return rdToken_; }
    const std::string &torrentServer() { loadTorrentCfg(); return torrentServer_; }
    void setRdToken(const std::string &raw) {
        loadTorrentCfg();
        std::string t; for (unsigned char c : raw) if (c > 32 && c < 127) t += (char)c;           // token: so caracteres visiveis
        if (t.size() > 200) t.resize(200);
        rdToken_ = t; pf.saveSetting("rdtoken", t);
        say(t.empty() ? "Servico de torrent removido" : (t.compare(0, 3, "ad:") == 0 ? "AllDebrid salvo" : "Real-Debrid salvo"));
    }
    void setTorrentServer(const std::string &raw) {
        loadTorrentCfg();
        const std::string t = raw.find_first_not_of(" \t\r\n") == std::string::npos ? std::string() : t2h::normServer(raw);
        if (t.empty() && raw.find_first_not_of(" \t\r\n") != std::string::npos) { say("Endereco do servidor invalido"); return; }
        torrentServer_ = t; pf.saveSetting("tserver", t);
        say(t.empty() ? "Servidor de torrent removido" : "Servidor de torrent salvo: " + t);
    }

    bool addonMeta(size_t addonIdx, const std::string &type, const std::string &id, std::string &key) {
        addons::Info a;
        if (!addonMgr.get(addonIdx, a) || a.state != addons::Ready) { say("Addon: o manifest ainda nao foi lido"); return false; }
        std::string err;
        if (!addonSvc.requestMeta(a, type, id, key, err)) { say("Addon: " + err); return false; }
        return true;
    }
    bool addonAdd(const std::string &link) {
        std::string err;
        if (addonMgr.add(link, err)) { say("Addon adicionado: lendo o manifest em segundo plano"); return true; }
        say("Addon: " + err);
        return false;
    }

    static std::string fmtMB(size_t bytes) {
        char b[32]; snprintf(b, sizeof b, "%.1f MB", bytes / 1048576.0); return b;
    }

    // useCache=true (abrir o app): usa a copia salva no console, se houver (sem baixar nada).
    // useCache=false (usuario confirmou o link): baixa de novo e atualiza a copia salva.
    // Conexao com painel Xtream: guarda so as categorias (ver xtload.hpp).
    // ---- Cache local so das CATEGORIAS Xtream (nomes+ids). Abre na hora; a rede so atualiza. ----
    static std::string xtCatCacheKey(const XtreamAcct &a) { return a.base + "\t" + a.user + "\t" + a.pass; }
    void saveXtreamCatCache(const XtreamAcct &a, const Playlist &p) {
        if (!p.xtream || !a.valid()) return;
        std::string o = "XT1\n" + xtCatCacheKey(a) + "\n";
        auto dump = [&](char tag, const std::vector<Category> &cv) {
            for (const auto &c : cv) {
                if (c.id.empty() || c.name.empty()) continue;
                o.push_back(tag); o.push_back('\t'); o += c.id; o.push_back('\t'); o += c.name; o.push_back('\n');
            }
        };
        dump('C', p.channelCats); dump('M', p.movieCats); dump('S', p.seriesCats);
        if (o.size() > 400 * 1024) return;
        try { pf.saveBlob("xtcats", o); } catch (...) {}
    }
    bool loadXtreamCatCache(const std::string &url, XtreamAcct &acct, Playlist &out) {
        out = Playlist();
        if (!xtreamParse(url, acct)) return false;
        std::string blob;
        try { blob = pf.loadBlob("xtcats", 400 * 1024 + 64); } catch (...) { return false; }
        if (blob.size() < 8 || blob.compare(0, 4, "XT1\n") != 0) return false;
        size_t p = 4, nl = blob.find('\n', p);
        if (nl == std::string::npos) return false;
        if (blob.substr(p, nl - p) != xtCatCacheKey(acct)) return false;
        p = nl + 1;
        Playlist pl; pl.xtream = true;
        while (p < blob.size()) {
            nl = blob.find('\n', p);
            std::string line = blob.substr(p, (nl == std::string::npos ? blob.size() : nl) - p);
            p = (nl == std::string::npos) ? blob.size() : nl + 1;
            if (line.size() < 5) continue;
            char tag = line[0];
            if ((tag != 'C' && tag != 'M' && tag != 'S') || line[1] != '\t') continue;
            size_t t2 = line.find('\t', 2);
            if (t2 == std::string::npos) continue;
            Category c; c.id = line.substr(2, t2 - 2); c.name = line.substr(t2 + 1);
            c.lazy = true; c.loaded = false;
            if (c.id.empty() || c.name.empty()) continue;
            if (tag == 'C') pl.channelCats.push_back(std::move(c));
            else if (tag == 'M') pl.movieCats.push_back(std::move(c));
            else pl.seriesCats.push_back(std::move(c));
        }
        if (pl.channelCats.empty() && pl.movieCats.empty() && pl.seriesCats.empty()) return false;
        out = std::move(pl);
        return true;
    }

    void useXtream(const XtreamAcct &a, Playlist &&p) {
        xt.active = true; xt.acct = a; metaAcct = a;
        stopPrefetch(0.5);
        list = std::move(p);
        srcMode = "iptv";
        try { pf.saveSetting("srcmode", "iptv"); } catch (...) {}
        if (addonMode) { addonMode = false; addonSig_.clear(); }
        saveXtreamCatCache(a, list);
        prefetchDeferFrames = prefetch ? 90 : 0;   // prefetch so se pedido (padrao OFF = categorias sob demanda, rapido)
        say("Painel IPTV: " + std::to_string(list.channelCats.size()) + " categorias de canais | " +
            std::to_string(list.movieCats.size()) + " de filmes | " + std::to_string(list.seriesCats.size()) + " de series");
    }
    void noteAccount(const std::string &url) { XtreamAcct a; if (xtreamParse(url, a)) metaAcct = a; else metaAcct = XtreamAcct(); }
    void clearXtream() { stopPrefetch(0.5); xt = XtState(); metaCache.clear(); }

    // ---- Atualizar lista em segundo plano (nao trava a UI; mantem a lista atual ate terminar) ----
    struct BgReload {
        std::atomic<bool> busy{false}, done{false};
        std::mutex mu;
        int code = 0;
        std::string msg, url;
        bool isXtream = false;
        XtreamAcct acct;
        Playlist list;
    } bgReload_;
    bool bgReloadBusy() const { return bgReload_.busy.load(); }
    void startBackgroundReload(const std::string &url) {
        if (url.empty()) { say("Nenhuma lista configurada neste app"); return; }
        if (bgReload_.busy.exchange(true)) { say("Ja estou atualizando a lista..."); return; }
        bgReload_.done = false;
        {
            std::lock_guard<std::mutex> lk(bgReload_.mu);
            bgReload_.code = 0; bgReload_.msg.clear(); bgReload_.url = url;
            bgReload_.isXtream = false; bgReload_.list = Playlist(); bgReload_.acct = XtreamAcct();
        }
        say("Atualizando lista em segundo plano...");
        Platform *plat = &pf;
        std::string u = url;
        std::thread([this, plat, u]() {
            try {
                bgPrio();
                XtreamAcct acct; Playlist xp; std::string msg;
                int r = xtreamConnect([&](const std::string &req, std::string &b) {
                    return plat->httpGet(req, b);
                }, u, acct, xp, msg, [&]() { return plat->lastHttpStatus(); }, 3, 200);
                std::lock_guard<std::mutex> lk(bgReload_.mu);
                bgReload_.code = r; bgReload_.msg = msg; bgReload_.url = u;
                if (r == 1) { bgReload_.isXtream = true; bgReload_.acct = acct; bgReload_.list = std::move(xp); }
            } catch (...) {
                std::lock_guard<std::mutex> lk(bgReload_.mu);
                bgReload_.code = 3; bgReload_.msg = "Falha ao atualizar a lista";
            }
            bgReload_.done = true;
            bgReload_.busy = false;
        }).detach();
    }
    // Thread principal: se terminou, aplica. true = UI deve redesenhar.
    bool pollBackgroundReload() {
        if (!bgReload_.done.exchange(false)) return false;
        int code; std::string msg, url; bool isXt; XtreamAcct acct; Playlist pl;
        {
            std::lock_guard<std::mutex> lk(bgReload_.mu);
            code = bgReload_.code; msg = bgReload_.msg; url = bgReload_.url;
            isXt = bgReload_.isXtream; acct = bgReload_.acct; pl = std::move(bgReload_.list);
        }
        if (code == 1 && isXt) {
            clearXtream();
            useXtream(acct, std::move(pl));
            say("Lista atualizada: " + std::to_string(list.channelCats.size()) + " cat. canais | " +
                std::to_string(list.movieCats.size()) + " filmes | " + std::to_string(list.seriesCats.size()) + " series");
            return true;
        }
        say(msg.empty() ? "Falha ao atualizar a lista (mantida a atual)" : msg + " (mantida a atual)");
        return true;
    }

    // Painel Xtream (user+pass): so categorias. Link comum: M3U (testes).
    // Cache local das categorias + 3 tentativas rapidas (timeout HTTP 12s).
    bool loadM3U(const std::string &url, bool useCache = false) {
        noteAccount(url);
        // Cache hit: categorias NA HORA. Atualiza o painel em segundo plano (nao trava).
        if (useCache) {
            XtreamAcct ca; Playlist cp;
            if (loadXtreamCatCache(url, ca, cp)) {
                clearXtream();
                useXtream(ca, std::move(cp));
                say("Categorias prontas (cache)");
                if (!bgReload_.busy.load()) startBackgroundReload(url);
                return true;
            }
        }
        {
            XtreamAcct acct; Playlist xp; std::string msg;
            say("Carregando categorias...");
            pf.busy("Carregando categorias...");
            int r = xtreamConnect([&](const std::string &u, std::string &b) { return pf.httpGet(u, b); }, url, acct, xp, msg,
                                  [&]() { return pf.lastHttpStatus(); }, 3, 200);
            if (xtLog) xtLog("xtream-conectar resultado=" + std::to_string(r) + " http=" + std::to_string(pf.lastHttpStatus()) + (r >= 2 ? " | " + msg : std::string()));
            if (r == 1) { clearXtream(); useXtream(acct, std::move(xp)); return true; }
            if (r == 3 && useCache) {
                clearXtream();
                if (loadCached(url) == 1) { say("Painel sem resposta - usando a copia salva da lista"); return true; }
            }
            if (r == 2 || r == 3) { say(msg); return false; }
        }
        clearXtream();
        if (useCache) {
            int r = loadCached(url);
            if (r == 1) return true;
            if (r == -1) return false;
        }
        PlaylistBuilder b;
        size_t bytes = 0;
        bool oom = false;
        say("Baixando lista M3U...  (O cancela)");
        pf.cacheBegin();
        bool ok = pf.httpStream(url, [&](const char *d, size_t n) {
            pf.cacheWrite(d, n);
            try { b.feed(d, n); } catch (const std::bad_alloc &) { oom = true; return false; }
            bytes += n;
            say("Baixando lista M3U... " + fmtMB(bytes) + "  |  " + std::to_string(b.count()) + " itens  (O cancela)");
            return true;
        });
        try { b.finish(); } catch (...) {}
        size_t total = b.count();
        pf.cacheEnd(url, ok && total > 0);
        if (oom) {
            if (total == 0) { say("Memoria insuficiente para carregar a lista"); return false; }
            list = b.take();
            say("Aviso: acabou a memoria, so parte da lista foi carregada - " + summary());
            return true;
        }
        if (!ok) {
            if (pf.wasCancelled()) { say("Download da lista cancelado"); return false; }
            if (total == 0) { say("Falha ao baixar a lista M3U: " + httpReason(pf.lastHttpStatus())); return false; }
            list = b.take();
            say("Aviso: lista incompleta (conexao caiu) - " + summary());
            return true;
        }
        if (total == 0) {
            std::string pv = bodyPreview(pf.lastBodyHead());
            say("Falha: o link nao devolveu uma lista M3U valida" + (pv.empty() ? std::string() : " - o provedor respondeu: \"" + pv + "\""));
            return false;
        }
        list = b.take();
        say(summary() + truncNote());
        return true;
    }

    // 1 = carregou da copia salva | 0 = nao tem copia valida (baixa) | -1 = o usuario cancelou
    int loadCached(const std::string &url) {
        PlaylistBuilder b;
        size_t bytes = 0;
        bool oom = false;
        say("Carregando lista salva...  (O cancela)");
        bool ok = pf.cacheLoad(url, [&](const char *d, size_t n) {
            try { b.feed(d, n); } catch (const std::bad_alloc &) { oom = true; return false; }
            bytes += n;
            say("Carregando lista salva... " + fmtMB(bytes) + "  |  " + std::to_string(b.count()) + " itens  (O cancela)");
            return true;
        });
        try { b.finish(); } catch (...) {}
        if (oom && b.count() > 0) {
            list = b.take();
            say("Aviso: acabou a memoria, so parte da lista foi carregada - " + summary());
            return 1;
        }
        if (!ok) { if (pf.wasCancelled()) { say("Carregamento cancelado"); return -1; } return 0; }
        if (b.count() == 0) return 0;
        list = b.take();
        say(summary() + "  |  lista salva" + truncNote());
        return 1;
    }

    // ---------- Xtream: itens por categoria ----------
    static constexpr size_t kXtDropAt = 100000;   // acima disso (itens carregados) as categorias antigas sao descartadas ao abrir outra

    void dropLoaded() {
        stopPrefetch(0.3);                                  // indices mudam: o catalogo em segundo plano para
        std::vector<Entry>().swap(list.channels); std::vector<Entry>().swap(list.movies); addonChanIdx_.clear();
        list.seriesTree.clear(); list.seriesInfo.clear(); list.seriesEpisodes = 0;
        for (auto *cv : {&list.channelCats, &list.movieCats, &list.seriesCats})
            for (auto &c : *cv) if (c.lazy && c.loaded) { std::vector<uint32_t>().swap(c.items); std::vector<std::string>().swap(c.series); c.loaded = false; }
    }

    // Baixa os itens da categoria (se ainda nao baixou). true = categoria pronta.
    std::function<void(const std::string &)> xtLog;              // diagnostico (ligado pela plataforma)
    bool ensureCategory(Tab t, int idx) {
        if (addonMode && (t == Tab::Movies || t == Tab::Series)) return ensureAddonCategory(t, idx);
        if (addonMode && t == Tab::Channels && idx >= 0 && idx < (int)list.channelCats.size() && isAddonChanId(list.channelCats[idx].id)) return ensureAddonCategory(t, idx);
        if (!xt.active || t == Tab::Kick) return true;
        std::vector<Category> &cv = t == Tab::Channels ? list.channelCats : t == Tab::Movies ? list.movieCats : list.seriesCats;
        if (idx < 0 || idx >= (int)cv.size()) return false;
        if (!cv[idx].unloaded()) return true;
        if (list.channels.size() + list.movies.size() + list.seriesInfo.size() > kXtDropAt) dropLoaded();
        Category &c = cv[idx];
        // Prefetch usa a mesma rede: para para a categoria do usuario abrir na hora
        stopPrefetch(0.12);
        say("Carregando \"" + c.name + "\"...");
        pf.busy("Carregando \"" + c.name + "\"...");
        const char *action = t == Tab::Channels ? "get_live_streams" : t == Tab::Movies ? "get_vod_streams" : "get_series";
        std::string body;
        const auto tc0 = std::chrono::steady_clock::now();
        if (!pf.httpGet(xtreamApi(xt.acct, action, "category_id=" + c.id), body)) { say("Falha ao carregar a categoria (o painel nao respondeu)"); return false; }
        const auto tc1 = std::chrono::steady_clock::now();
        if (xtLog) xtLog("categoria-baixada " + std::to_string((int)std::chrono::duration_cast<std::chrono::milliseconds>(tc1 - tc0).count()) + "ms bytes=" + std::to_string(body.size()));
        if (!applyCategoryBody(t, c, body)) { say("Falha ao carregar a categoria (resposta invalida do painel)"); return false; }
        say(c.name + ": " + std::to_string(c.size()) + " itens");
        return true;
    }

    // Le o JSON da categoria e preenche a lista (so a thread principal mexe em 'list'). false = resposta que nao e uma lista.
    bool applyCategoryBody(Tab t, Category &c, const std::string &body) {
        size_t f = body.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
        if (f == std::string::npos || body[f] != '[') return false;
        std::vector<uint32_t> items; std::vector<std::string> names;
        try {
            jsonForEach(body, [&](const Json &it) {
                std::string name = it.str("name");
                if (name.empty()) return;
                if (t == Tab::Series) {
                    std::string id = it.str("series_id");
                    if (id.empty() || list.seriesInfo.count(name)) return;
                    list.seriesInfo[name] = SeriesRef{id, it.str("cover"), xtBackdrop(it), dm::trimA(it.str("plot"))};
                    names.push_back(name);
                    return;
                }
                std::string id = it.str("stream_id");
                if (id.empty()) return;
                Entry e; e.name = name; e.logo = it.str("stream_icon");
                if (t == Tab::Channels) { e.kind = Kind::Channel; e.url = xtreamLiveUrl(xt.acct, id); list.channels.push_back(std::move(e)); items.push_back((uint32_t)list.channels.size() - 1); }
                else {
                    e.kind = Kind::Movie; e.url = xtreamMovieUrl(xt.acct, id, it.str("container_extension"));
                    e.added = (int)it.num("added");
                    { double rt = atof(it.str("rating").c_str()); if (rt > 0 && rt <= 10) e.rate10 = (int)(rt * 10 + 0.5); }
                    list.movies.push_back(std::move(e)); items.push_back((uint32_t)list.movies.size() - 1); }
            });
        } catch (const std::bad_alloc &) { say("Memoria insuficiente para esta categoria"); }
        std::sort(names.begin(), names.end());
        c.items = std::move(items); c.series = std::move(names); c.loaded = true;
        return true;
    }

    // ---------- Xtream: carrega o catalogo todo em segundo plano ----------
    // Uma thread so baixa o JSON de cada categoria (rede); a thread principal e que le e preenche a lista (prefetchTick), um por vez e
    // so no menu (nunca durante o video). Passou do limite de memoria: para e o resto abre por categoria, como antes.
    static constexpr size_t kXtPrefetchCap = 80000;
    // Registro ja lido do JSON (a leitura pesada acontece na THREAD DE REDE; a principal so monta a lista, em fatias pequenas)
    struct PfRec { std::string name, id, logo, ext, cover, backdrop, plot; int added = 0, rate10 = 0; };
    struct PfItem { Tab t; int idx; std::string body; bool ok; std::vector<PfRec> recs; };
    // le o corpo JSON de uma categoria em registros (funcao pura: roda em qualquer thread). false = nao e uma lista
    static bool parseCategoryRecs(Tab t, const std::string &body, std::vector<PfRec> &out) {
        size_t f = body.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
        if (f == std::string::npos || body[f] != '[') return false;
        try {
            jsonForEach(body, [&](const Json &it) {
                PfRec r; r.name = it.str("name");
                if (r.name.empty()) return;
                if (t == Tab::Series) { r.id = it.str("series_id"); if (r.id.empty()) return; r.cover = it.str("cover"); r.backdrop = xtBackdrop(it); r.plot = dm::trimA(it.str("plot")); }
                else {
                    r.id = it.str("stream_id"); if (r.id.empty()) return;
                    r.logo = it.str("stream_icon");
                    if (t == Tab::Movies) { r.ext = it.str("container_extension"); r.added = (int)it.num("added"); double rt = atof(it.str("rating").c_str()); if (rt > 0 && rt <= 10) r.rate10 = (int)(rt * 10 + 0.5); }
                }
                out.push_back(std::move(r));
            });
        } catch (const std::bad_alloc &) { out.clear(); out.shrink_to_fit(); return false; }
        return true;
    }
    // Aplicacao em FATIAS (thread principal): monta Entry/lista a partir dos registros ja lidos. true = terminou esta categoria.
    PfItem cur_; size_t curPos_ = 0; bool curActive_ = false;
    std::vector<uint32_t> curItems_; std::vector<std::string> curNames_;
    bool applySlice(double budgetSec) {
        std::vector<Category> &cv = cur_.t == Tab::Channels ? list.channelCats : cur_.t == Tab::Movies ? list.movieCats : list.seriesCats;
        if (cur_.idx < 0 || cur_.idx >= (int)cv.size() || !cv[cur_.idx].unloaded()) { curActive_ = false; return true; }     // o usuario abriu esta no meio: descarta
        auto t0 = std::chrono::steady_clock::now();
        while (curPos_ < cur_.recs.size()) {
            PfRec &r = cur_.recs[curPos_++];
            if (cur_.t == Tab::Series) {
                if (list.seriesInfo.count(r.name)) continue;
                list.seriesInfo[r.name] = SeriesRef{r.id, std::move(r.cover), std::move(r.backdrop), std::move(r.plot)};
                curNames_.push_back(std::move(r.name));
            } else {
                Entry e; e.name = std::move(r.name); e.logo = std::move(r.logo);
                if (cur_.t == Tab::Channels) { e.kind = Kind::Channel; e.url = xtreamLiveUrl(xt.acct, r.id); list.channels.push_back(std::move(e)); curItems_.push_back((uint32_t)list.channels.size() - 1); }
                else { e.kind = Kind::Movie; e.url = xtreamMovieUrl(xt.acct, r.id, r.ext); e.added = r.added; e.rate10 = r.rate10; list.movies.push_back(std::move(e)); curItems_.push_back((uint32_t)list.movies.size() - 1); }
            }
            if ((curPos_ & 63) == 0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > budgetSec) return false;
        }
        std::sort(curNames_.begin(), curNames_.end());
        Category &c = cv[cur_.idx];
        c.items = std::move(curItems_); c.series = std::move(curNames_); c.loaded = true;
        curActive_ = false; cur_ = PfItem(); curItems_.clear(); curNames_.clear();
        return true;
    }
    struct PfShared { std::atomic<bool> stop{false}, finished{false}; std::mutex m; std::deque<PfItem> q; size_t total = 0, done = 0; };
    std::shared_ptr<PfShared> pfs_;
    std::thread pfTh_;

    void prefetchMaybeStart() {
        if (prefetchDeferFrames <= 0) return;
        if (--prefetchDeferFrames == 0) startPrefetch();
    }
    void startPrefetch() {
        if (!prefetch || !xt.active) return;
        struct Job { Tab t; int idx; std::string id; };
        std::vector<Job> jobs;
        size_t n[3] = {list.channelCats.size(), list.movieCats.size(), list.seriesCats.size()};
        size_t mx = std::max(n[0], std::max(n[1], n[2]));
        for (size_t i = 0; i < mx; i++) {                      // intercala as abas: a 1a categoria de cada uma chega logo
            if (i < n[1]) jobs.push_back({Tab::Movies, (int)i, list.movieCats[i].id});
            if (i < n[2]) jobs.push_back({Tab::Series, (int)i, list.seriesCats[i].id});
            if (i < n[0] && !isAddonChanId(list.channelCats[i].id)) jobs.push_back({Tab::Channels, (int)i, list.channelCats[i].id});
        }
        if (jobs.empty()) return;
        auto sh = std::make_shared<PfShared>(); sh->total = jobs.size();
        pfs_ = sh;
        XtreamAcct acct = xt.acct; Platform *plat = &pf;
        pfTh_ = std::thread([sh, jobs, acct, plat] {
            bgPrio();
            for (const Job &j : jobs) {
                while (!sh->stop) {                                // a thread principal e mais lenta que a rede: espera ela esvaziar a fila
                    { std::lock_guard<std::mutex> l(sh->m); if (sh->q.size() < 3) break; }
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                if (sh->stop) break;
                const char *action = j.t == Tab::Channels ? "get_live_streams" : j.t == Tab::Movies ? "get_vod_streams" : "get_series";
                PfItem it{j.t, j.idx, std::string(), false};
                try { it.ok = plat->httpGet(xtreamApi(acct, action, "category_id=" + j.id), it.body); } catch (...) { it.ok = false; }
                if (it.ok) { it.ok = parseCategoryRecs(j.t, it.body, it.recs); std::string().swap(it.body); }          // leitura pesada AQUI, fora da thread principal
                std::lock_guard<std::mutex> l(sh->m);
                sh->q.push_back(std::move(it));
            }
            sh->finished = true;
        });
    }
    void stopPrefetch(double waitSec = 0.3) {
        curActive_ = false; cur_ = PfItem(); curItems_.clear(); curNames_.clear();
        if (!pfs_) return;
        pfs_->stop = true;
        auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(waitSec);
        while (!pfs_->finished && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (pfTh_.joinable()) { if (pfs_->finished) pfTh_.join(); else pfTh_.detach(); }
        pfs_.reset();
    }
    bool prefetching() const { if (prefetchDeferFrames > 0) return true; return curActive_ || (pfs_ && !(pfs_->finished && pfs_->done >= pfs_->total)); }
    size_t loadedCount() const { return list.channels.size() + list.movies.size() + list.seriesInfo.size(); }
    // Thread principal, uma vez por quadro no menu. true = algo novo na lista (redesenhar).
    bool prefetchTick() {
        prefetchMaybeStart();  // testes e loop: avanca o atraso e inicia o prefetch
        if (!pfs_ || !xt.active) return false;
        if (curActive_) {                                       // continua a categoria em andamento (fatia de ~10 ms)
            bool fin = applySlice(0.010);
            if (fin) { say("Carregando catalogo... " + std::to_string(pfs_ ? pfs_->done : 0) + "/" + std::to_string(pfs_ ? pfs_->total : 0) + " categorias"); }
            return true;
        }
        PfItem it; bool got = false;
        { std::lock_guard<std::mutex> l(pfs_->m); if (!pfs_->q.empty()) { it = std::move(pfs_->q.front()); pfs_->q.pop_front(); got = true; } }
        if (!got) {
            if (pfs_->finished) {
                bool empty; { std::lock_guard<std::mutex> l(pfs_->m); empty = pfs_->q.empty(); }      // (o lock tem que soltar ANTES do reset abaixo)
                if (empty) { if (pfTh_.joinable()) pfTh_.join(); if (loadedCount() > 0) say("Catalogo carregado: " + summaryXt()); pfs_.reset(); return true; }
            }
            return false;
        }
        pfs_->done++;
        std::vector<Category> &cv = it.t == Tab::Channels ? list.channelCats : it.t == Tab::Movies ? list.movieCats : list.seriesCats;
        if (it.idx < 0 || it.idx >= (int)cv.size()) return false;
        if (loadedCount() >= kXtPrefetchCap) {                  // memoria: o resto continua por categoria
            pfs_->stop = true;
            if (pfTh_.joinable()) pfTh_.detach();
            say("Catalogo grande: " + summaryXt() + "  |  o resto abre por categoria");
            pfs_.reset();
            return true;
        }
        Category &c = cv[it.idx];
        if (!c.unloaded()) return false;                        // o usuario ja abriu esta
        if (!it.ok) return false;                               // falhou: continua lazy (abre ao apertar X)
        say("Carregando catalogo... " + std::to_string(pfs_->done) + "/" + std::to_string(pfs_->total) + " categorias");
        cur_ = std::move(it); curPos_ = 0; curActive_ = true; curItems_.clear(); curNames_.clear();
        applySlice(0.010);
        return true;
    }
    std::string summaryXt() const {
        return std::to_string(list.channels.size()) + " canais | " + std::to_string(list.movies.size()) + " filmes | " + std::to_string(list.seriesInfo.size()) + " series";
    }

    // Episodios de uma serie do painel (get_series_info). true = tem episodios na arvore.
    bool ensureSeries(const std::string &name) {
        if (addonMode && addonSrc_.count(name)) return ensureAddonSeries(name);
        if (!xt.active) return true;
        auto it = list.seriesTree.find(name);
        if (it != list.seriesTree.end() && !it->second.empty()) return true;
        auto ri = list.seriesInfo.find(name);
        if (ri == list.seriesInfo.end()) { say("Serie sem identificacao no painel"); return false; }
        say("Carregando episodios...");
        pf.busy("Carregando episodios...");
        std::string body; Json j;
        if (!pf.httpGet(xtreamApi(xt.acct, "get_series_info", "series_id=" + ri->second.id), body)) { say("Falha ao carregar os episodios (o painel nao respondeu)"); return false; }
        if (!jsonParse(body, j) || !j.isObj()) { say("Falha ao carregar os episodios (resposta invalida do painel)"); return false; }
        const Json *info = j.get("info");
        std::string cover = info ? info->str("cover") : "";
        if (cover.empty()) cover = ri->second.cover; else if (ri->second.cover.empty()) ri->second.cover = cover;
        if (info && info->isObj()) { DetailMeta m; xtFillMeta(*info, m); metaCache["s:" + ri->second.id] = m; }
        std::map<int, std::vector<Entry>> seasons;
        auto addSeason = [&](int sn, const Json &arr) {
            if (!arr.isArr()) return;
            int pos = 0;
            for (const Json &ep : arr.arr) {
                pos++;
                std::string id = ep.str("id");
                if (id.empty()) continue;
                Entry e; e.kind = Kind::Series; e.season = sn;
                e.episode = (int)ep.num("episode_num", pos);
                e.name = ep.str("title"); if (e.name.empty()) e.name = "Episodio " + std::to_string(e.episode);
                e.url = xtreamEpisodeUrl(xt.acct, id, ep.str("container_extension"));
                e.logo = cover;
                if (const Json *ei = ep.get("info")) {
                    std::string mi = ei->str("movie_image"); if (!mi.empty()) e.logo = mi;
                    e.mins = xtDurationMin(*ei);
                }
                seasons[sn].push_back(std::move(e));
            }
        };
        const Json *eps = j.get("episodes");
        if (eps && eps->isObj()) for (const auto &kv : eps->obj) addSeason(atoi(kv.first.c_str()), kv.second);
        else if (eps && eps->isArr()) { int sn = 0; for (const Json &arr : eps->arr) addSeason(++sn, arr); }
        if (seasons.empty()) { say("A serie \"" + name + "\" esta sem episodios no painel"); return false; }
        size_t n = 0; for (auto &kv : seasons) n += kv.second.size();
        list.seriesEpisodes += n;
        list.seriesTree[name] = std::move(seasons);
        return true;
    }

    // ---------- Metadados do painel (sinopse, nota, generos, duracao) ----------
    static void applyMeta(const DetailMeta &src, DetailMeta &dst) {
        if (!src.plot.empty()) dst.plot = src.plot;
        if (!src.backdrop.empty()) dst.backdrop = src.backdrop;
        if (!src.poster.empty()) dst.poster = src.poster;
        if (!src.rating.empty()) dst.rating = src.rating;
        if (src.runtimeMin > 0) dst.runtimeMin = src.runtimeMin;
        if (!src.genres.empty()) dst.genres = src.genres;
        if (dst.year.empty()) dst.year = src.year;
    }
    const XtreamAcct &metaAccount() const { return xt.active ? xt.acct : metaAcct; }

    bool movieMeta(const Entry &e, DetailMeta &m) {
        if (addonMode && urlIsStremioRef(e.url)) return addonMovieMeta(e.url, m);
        std::string id = xtMovieIdFromUrl(e.url);
        const XtreamAcct &a = metaAccount();
        if (id.empty() || !a.valid()) return false;
        const std::string key = "m:" + id;
        auto c = metaCache.find(key);
        if (c == metaCache.end()) {
            pf.busy("Carregando detalhes...");
            std::string body; Json j;
            if (!pf.httpGet(xtreamApi(a, "get_vod_info", "vod_id=" + id), body) || !jsonParse(body, j)) return false;
            DetailMeta d;
            if (const Json *info = j.get("info")) xtFillMeta(*info, d);
            c = metaCache.emplace(key, d).first;
        }
        applyMeta(c->second, m);
        return true;
    }
    // Series (so painel Xtream): os dados vieram junto com os episodios (ensureSeries).
    bool seriesMeta(const std::string &name, DetailMeta &m) {
        if (addonMode && addonSrc_.count(name)) {
            auto c = metaCache.find("as:" + name);
            if (c == metaCache.end()) return false;
            applyMeta(c->second, m);
            return true;
        }
        auto ri = list.seriesInfo.find(name);
        if (ri == list.seriesInfo.end()) return false;
        auto c = metaCache.find("s:" + ri->second.id);
        if (c == metaCache.end()) return false;
        applyMeta(c->second, m);
        return true;
    }


    // ---------- Banner do Inicio: imagem larga (backdrop) e sinopse dos filmes ----------
    // A lista de filmes do painel so traz o poster. O backdrop e a sinopse vem de get_vod_info (1 consulta por filme do banner, no maximo
    // uns 3). Uma thread so faz essas consultas, uma de cada vez e com pausa, para nunca competir com o video nem com as capas.
    // (As series ja trazem backdrop/sinopse na propria lista: SeriesRef.)
    struct HeroInfo { std::string backdrop, plot, logo; };
    struct HeroReq { std::string key, id; };
    struct Trend { std::string id, title, orig, year, backdrop, overview; };      // filme em alta/recente do TMDB
    struct HeroShared {
        std::mutex m; std::deque<HeroReq> q; std::unordered_map<std::string, HeroInfo> info; std::unordered_map<std::string, bool> asked;
        std::vector<Trend> trend; bool trendDone = false;
        std::atomic<bool> stop{false}; bool running = false;
    };
    std::string tmdbKey;                                  // chave TMDB (logos e filmes em alta); vazia = sem
    bool heroInfoEnabled = false;                         // a plataforma liga; os testes ficam sem consultas extras
    std::shared_ptr<HeroShared> heroSh_ = std::make_shared<HeroShared>();
    std::thread heroTh_;

    bool heroInfoGet(const std::string &key, HeroInfo &out) {
        std::lock_guard<std::mutex> l(heroSh_->m);
        auto it = heroSh_->info.find(key);
        if (it == heroSh_->info.end()) return false;
        out = it->second; return true;
    }
    bool trendingGet(std::vector<Trend> &out) {
        std::lock_guard<std::mutex> l(heroSh_->m);
        if (!heroSh_->trendDone) return false;
        out = heroSh_->trend; return true;
    }
    void trendingRequest() { if (!tmdbKey.empty()) heroInfoRequest("T", "T"); }
    // logo do TMDB: devolve o endereco do melhor PNG (pt > en > sem idioma, depois a nota) ou vazio
    static std::string tmdbBestLogo(Platform *plat, const std::string &tk, bool tv, const std::string &tmdbId) {
        try {
            std::string b2; Json j2;
            std::string u = std::string("https://api.themoviedb.org/3/") + (tv ? "tv/" : "movie/") + tmdbId + "/images?api_key=" + tk + "&include_image_language=pt,en,null";
            if (plat->httpGet(u, b2) && jsonParse(b2, j2))
                if (const Json *ls = j2.get("logos"); ls && ls->isArr()) {
                    double best = -1; std::string bp;
                    for (const Json &e : ls->arr) {
                        std::string fp = e.str("file_path"); if (fp.size() < 5 || fp.compare(fp.size() - 4, 4, ".png") != 0) continue;
                        std::string lang = e.str("iso_639_1");
                        double sc = (lang == "pt" ? 20.0 : lang == "en" ? 10.0 : 0.0) + (e.get("vote_average") ? e.get("vote_average")->n : 0.0);
                        if (sc > best) { best = sc; bp = fp; }
                    }
                    if (!bp.empty()) return "https://image.tmdb.org/t/p/w500" + bp;
                }
        } catch (...) {}
        return "";
    }
    // Pede (uma vez so por chave). Chaves: "m:ID" filme do painel, "s:ID" serie do painel, "t:TMDBID" so a logo, "T" lista de filmes recentes em alta. Nao bloqueia.
    void heroInfoRequest(const std::string &key, const std::string &id) {
        if (!heroInfoEnabled || id.empty() || key.empty()) return;
        const XtreamAcct acct = metaAccount();
        if (!acct.valid() && key != "T" && key[0] != 't') return;
        auto sh = heroSh_;
        bool start = false;
        {
            std::lock_guard<std::mutex> l(sh->m);
            if (sh->asked.count(key)) return;
            sh->asked[key] = true; sh->q.push_back({key, id});
            if (!sh->running) { sh->running = true; start = true; }
        }
        if (!start) return;                                // a thread que ja esta rodando pega este pedido
        if (heroTh_.joinable()) heroTh_.join();            // a anterior ja terminou (running ficou falso)
        Platform *plat = &pf;
        const std::string tk = tmdbKey;
        heroTh_ = std::thread([sh, acct, plat, tk] {
            bgPrio();
            for (;;) {
                HeroReq r;
                {
                    std::lock_guard<std::mutex> l(sh->m);
                    if (sh->stop || sh->q.empty()) { sh->running = false; return; }
                    r = sh->q.front(); sh->q.pop_front();
                }
                if (r.key == "T") {                                        // filmes recentes mais populares (ate 3 paginas = 60)
                    std::vector<Trend> tr;
                    time_t t0 = time(nullptr) - 425 * 86400LL; struct tm g{}; gmtime_r(&t0, &g); char since[16]; strftime(since, sizeof since, "%Y-%m-%d", &g);
                    for (int pg = 1; pg <= 3 && !sh->stop && !tk.empty(); pg++) {
                        try {
                            std::string b, u = "https://api.themoviedb.org/3/discover/movie?api_key=" + tk + "&language=pt-BR&region=BR&include_adult=false&sort_by=popularity.desc&primary_release_date.gte=" + since + "&page=" + std::to_string(pg);
                            Json j;
                            if (plat->httpGet(u, b) && jsonParse(b, j))
                                if (const Json *rs = j.get("results"); rs && rs->isArr())
                                    for (const Json &e : rs->arr) {
                                        Trend x; x.id = e.str("id"); x.title = e.str("title"); x.orig = e.str("original_title"); x.overview = e.str("overview");
                                        std::string d = e.str("release_date"); x.year = d.size() >= 4 ? d.substr(0, 4) : "";
                                        std::string bd = e.str("backdrop_path"); if (!bd.empty()) x.backdrop = "https://image.tmdb.org/t/p/w780" + bd;
                                        if (!x.id.empty() && !x.backdrop.empty() && !x.title.empty()) tr.push_back(x);
                                    }
                        } catch (...) {}
                        std::this_thread::sleep_for(std::chrono::milliseconds(120));
                    }
                    { std::lock_guard<std::mutex> l(sh->m); sh->trend = tr; sh->trendDone = true; }
                    continue;
                }
                HeroInfo hi; std::string body; Json j; std::string tmdbId;
                const bool isSeries = !r.key.empty() && r.key[0] == 's';
                if (r.key[0] == 't') tmdbId = r.id;                        // so a logo (o painel nao e consultado)
                else try {
                    if (plat->httpGet(xtreamApi(acct, isSeries ? "get_series_info" : "get_vod_info", std::string(isSeries ? "series_id=" : "vod_id=") + r.id), body) && jsonParse(body, j))
                        if (const Json *info = j.get("info")) {
                            DetailMeta d; xtFillMeta(*info, d); hi.backdrop = d.backdrop; hi.plot = d.plot;
                            tmdbId = info->str(isSeries ? "tmdb" : "tmdb_id"); if (tmdbId.empty()) tmdbId = info->str("tmdb_id");
                            if (tmdbId == "0") tmdbId.clear();
                        }
                } catch (...) {}
                if (!tk.empty() && !tmdbId.empty() && !sh->stop) hi.logo = tmdbBestLogo(plat, tk, isSeries, tmdbId);
                { std::lock_guard<std::mutex> l(sh->m); sh->info[r.key] = hi; }          // mesmo vazio: nao consulta de novo
                for (int i = 0; i < 15 && !sh->stop; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        });
    }
    void stopHeroInfo(double waitSec = 0.3) {
        auto sh = heroSh_;
        sh->stop = true;
        auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(waitSec);
        for (;;) {
            { std::lock_guard<std::mutex> l(sh->m); if (!sh->running) break; }
            if (std::chrono::steady_clock::now() >= until) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        bool done; { std::lock_guard<std::mutex> l(sh->m); done = !sh->running; }
        if (heroTh_.joinable()) { if (done) heroTh_.join(); else heroTh_.detach(); }
    }

    // aviso quando a lista passou do limite de memoria e so os primeiros itens foram carregados
    std::string truncNote() const { return list.truncated ? "  |  lista enorme: so os primeiros itens cabem na memoria" : ""; }

    std::string summary() const {
        return "Canais: " + std::to_string(list.channels.size()) + " | Filmes: " + std::to_string(list.movies.size()) +
               " | Series: " + std::to_string(list.seriesTree.size());
    }

    // Busca playback_url fresco (as URLs da CDN da Kick expiram em poucos minutos)
    // err: mensagem de erro; retorno vazio = falha
    std::string resolveKickHls(const std::string &input, std::string *err = nullptr) {
        std::string slug = kickSlug(input);
        if (slug.empty()) { if (err) *err = "@ invalido"; return ""; }
        std::string body;
        int st = 0; bool got = false;
        for (const std::string &u : kickApiUrls(slug)) {
            body.clear();
            if (pf.httpGetKick(u, body) && !body.empty()) { got = true; break; }
            st = pf.lastHttpStatus();
            if (st == 404) break;
        }
        if (!got) {
            if (err) {
                if (st == 404) *err = "canal nao existe";
                else if (st > 0) *err = "Kick HTTP " + std::to_string(st);
                else *err = "Kick sem resposta";
            }
            return "";
        }
        if (!kickIsLive(body)) { if (err) *err = "@" + slug + " offline"; return ""; }
        std::string hls = jsonString(body, "playback_url");
        if (hls.empty() && err) *err = "sem playback_url";
        return hls;
    }

    // "Lives agora": as lives mais assistidas (API oficial). false + mensagem em 'err' se nao deu.
    bool kickLives(std::vector<kickapi::Live> &out, std::string &err) {
        pf.busy("Buscando lives na Kick...");
        return kickClient.lives([this](const char *m, const std::string &u, const std::string &a, const std::string &b, std::string &o, int &st) {
            return pf.httpApi(m, u, a, b, o, st);
        }, out, err, 60);
    }
    // Favoritos: ao vivo agora? (endpoint do canal, sem chave). Uma consulta por canal, no maximo 'cap'.
    void kickRefreshStatus(std::vector<kickapi::Live> &items, size_t cap = 12) {
        for (size_t i = 0; i < items.size() && i < cap; i++) {
            std::string body;
            pf.busy("Verificando @" + items[i].slug + " (" + std::to_string(i + 1) + "/" + std::to_string(std::min(cap, items.size())) + ")");
            bool got = false;
            for (auto &u : kickApiUrls(items[i].slug)) { body.clear(); if (pf.httpGetKick(u, body) && !body.empty()) { got = true; break; } }
            if (!got) continue;
            kickapi::Live l = kickapi::parseChannelStatus(items[i].slug, body);
            items[i].live = l.live; items[i].viewers = l.viewers; items[i].title = l.title;
        }
    }

    void watchKick(const std::string &input) {
        std::string slug = kickSlug(input);
        if (slug.empty()) { say("@ invalido"); return; }
        say("Abrindo @" + slug + "...");
        pf.busy("Abrindo @" + slug + "...");                    // desenha um quadro antes da consulta de rede (que bloqueia)
        std::string err, hls = resolveKickHls(slug, &err);
        if (hls.empty()) {
            if (err.find("offline") != std::string::npos) say("@" + slug + " esta offline");
            else if (err.find("nao existe") != std::string::npos) say("Falha: o canal @" + slug + " nao existe na Kick");
            else if (!err.empty()) say("Falha ao consultar a Kick (" + err + ")");
            else say("Falha ao consultar a Kick");
            return;
        }
        say("Assistindo @" + slug);
        pf.play(hls, "@" + slug);
    }
};
