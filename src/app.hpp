#pragma once
#include "thrprio.hpp"
#include <ctime>
#include <random>
#include <cstdlib>
// Logica do app independente de plataforma (testavel no PC).
#include "kick.hpp"
#include "kickapi.hpp"
#include "kickkey.hpp"
#include "m3u.hpp"
#include "urlutil.hpp"
#include "xtload.hpp"
#include "xtmeta.hpp"
#include "loginguard.hpp"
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
#include <set>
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
    virtual void diag(const std::string & /*msg*/) {}                       // linha no log do app (diagnostico)
    virtual std::string readLocalFile(const std::string & /*path*/, size_t /*maxBytes*/) { return ""; }   // arquivo local (listas colocadas por FTP)
    virtual bool localFileExists(const std::string & /*path*/) { return false; }
    virtual bool wasCancelled() { return false; }   // o ultimo httpStream foi cancelado pelo usuario?
    virtual void play(const std::string &url, const std::string &title) = 0;
    virtual void playAt(const std::string &url, const std::string &title, long long /*startSec*/) { play(url, title); }   // comeca no minuto indicado
    virtual void watchBegin(const WatchRec & /*meta*/) {}                    // avisa o que vai tocar (para gravar o historico); chamar ANTES de play/playAt
    virtual void watchList(std::vector<WatchRec> & /*out*/) {}               // historico, do mais recente para o mais antigo
    virtual void watchRemove(const std::string & /*id*/, const std::string & /*series*/) {}   // apaga do historico: o filme (id) ou TODOS os episodios da serie
    // Opcional: lista de episodios da temporada (para L1/R1 pular no player). Padrao: limpa.
    virtual void setEpisodeList(const std::vector<std::string> & /*urls*/,
                                const std::vector<std::string> & /*titles*/, int /*index*/) {}
    virtual void requestText(const std::string &prompt) = 0; // abre o teclado (IME); depois chame UI::onText
    // Consulta a API da Kick (o Cloudflare da Kick recusa clientes que "parecem robo": a plataforma pode tentar outros cabecalhos).
    virtual bool httpGetKick(const std::string &url, std::string &body) { return httpGet(url, body); }
    // API oficial da Kick (POST do token + GET com "Authorization: Bearer"). Padrao: sem suporte.
    virtual bool httpApi(const char * /*method*/, const std::string & /*url*/, const std::string & /*authHeader*/, const std::string & /*body*/,
                         std::string & /*out*/, int & /*status*/) { return false; }
    // POST JSON generico (login RPC, etc.): Content-Type application/json + apikey + Authorization Bearer <apikey>.
    // timeoutSec <= 0 usa o padrao da plataforma. true = conseguiu falar com o servidor (status preenchido).
    virtual bool httpJsonPost(const std::string & /*url*/, const std::string & /*apikey*/, const std::string & /*jsonBody*/,
                              std::string & /*out*/, int & /*status*/, int /*timeoutSec*/ = 0) { return false; }
    virtual std::string lastBodyHead() { return ""; }                                // primeiros bytes da ultima lista baixada (para mostrar o que o provedor respondeu)
    virtual void releaseIdleConnections() {}                                        // fecha conexoes ociosas do painel (o painel limita conexoes por usuario: o video espera atras delas)
    virtual int lastHttpStatus() { return 0; }                                       // status HTTP da ultima consulta (0 = sem resposta)
    virtual std::string loadSetting(const std::string &) { return ""; }              // dados guardados (ex.: "m3u", "kick")
    virtual void saveSetting(const std::string &, const std::string &) {}
    // Arquivo maior que uma configuracao (ex.: cache das categorias Xtream): gravacao atomica (arquivo temporario + renomear).
    virtual std::string loadBlob(const std::string & /*name*/, size_t /*maxBytes*/) { return ""; }
    virtual void saveBlob(const std::string & /*name*/, const std::string & /*data*/) {}
    // Copia local da lista M3U (para nao baixar tudo a cada abertura do app).
    // cacheLoad: entrega em pedacos a copia salva DESTA url; false = nao existe / url diferente / cancelado / erro.
    virtual bool cacheLoad(const std::string & /*url*/, const std::function<bool(const char *, size_t)> & /*sink*/) { return false; }
    // true = modo "lista salva": baixa a lista M3U inteira UMA vez, guarda no console e das proximas vezes abre dela (1 s), sem pedir
    // categoria por categoria ao painel. false = painel Xtream (categorias/itens pela API).
    virtual bool preferSavedList() { return false; }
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

    loginguard::Guard loginG;   // login proprio do app (nunca grava liberado em disco)
    Playlist list;
    std::string lastStatus = "Pronto";
    XtState xt;
    XtreamAcct metaAcct;                                   // conta do painel para sinopse/nota (tambem com lista M3U comum)
    std::unordered_map<std::string, DetailMeta> metaCache; // "m:<id>" filmes, "s:<id>" series
    bool prefetchBulk = false;                             // true = baixa o catalogo inteiro de cada aba (18 MB+) antes; false = uma categoria por vez (pequeno e rapido)
    bool prefetch = false;                                 // painel Xtream: baixa as categorias todas em segundo plano ao conectar
    int prefetchDeferFrames = 0;                           // apos conectar, espera antes de saturar a rede
    kickapi::Client kickClient;                            // token da API oficial da Kick (em cache)
    explicit App(Platform &p) : pf(p) { kickClient.setCredentials(kickClientId(), kickClientSecret()); }
    ~App() { stopPrefetch(0.3); stopHeroInfo(0.3); }
    App(const App &) = delete;
    App &operator=(const App &) = delete;

    void say(const std::string &m) { lastStatus = m; }

    bool lazyBrowse() const { return xt.active; }          // categorias que so abrem (baixam) quando escolhidas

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

    // So aplica o cache (sem rede). true = categorias ja na tela.
    bool applyXtreamCacheOnly(const std::string &url) {
        XtreamAcct ca; Playlist cp;
        if (!loadXtreamCatCache(url, ca, cp)) return false;
        clearXtream();
        useXtream(ca, std::move(cp));
        return true;
    }

    void useXtream(const XtreamAcct &a, Playlist &&p) {
        xt.active = true; xt.acct = a; metaAcct = a;
        stopPrefetch(0.5);
        list = std::move(p);
        saveXtreamCatCache(a, list);
        // catalogo-copia (xtitems) continua desligada. Com prefetch=true: baixa o catalogo em 2o plano
        // para a categoria ja abrir com os itens (sem "Carregando..." ao clicar).
        itemsFromCache_ = false;
        // Categorias E itens (canais, filmes, series) vem sempre do painel (player_api.php). startItemsCache() esta desligada (devolve false),
        // entao com prefetch=true o download do catalogo comeca em segundo plano apos alguns quadros (prefetchMaybeStart -> startPrefetch).
        // Com prefetch=false (app no PS4) os itens sobem em fillAllCategoriesProgress na abertura.
        prefetchDeferFrames = 0;
        if (prefetch && !startItemsCache()) startPrefetch();   // CORRECAO-PREFETCH-V2: inicia na hora, sem esperar quadros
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
    static bool sameCats(const std::vector<Category> &x, const std::vector<Category> &y) {
        if (x.size() != y.size()) return false;
        for (size_t i = 0; i < x.size(); i++) if (x[i].id != y[i].id || x[i].name != y[i].name) return false;
        return true;
    }
    bool pollBackgroundReload() {
        if (!bgReload_.done.exchange(false)) return false;
        int code; std::string msg, url; bool isXt; XtreamAcct acct; Playlist pl;
        {
            std::lock_guard<std::mutex> lk(bgReload_.mu);
            code = bgReload_.code; msg = bgReload_.msg; url = bgReload_.url;
            isXt = bgReload_.isXtream; acct = bgReload_.acct; pl = std::move(bgReload_.list);
        }
        if (code == 1 && isXt) {
            // Mesma conta e mesmas categorias da copia que ja esta na tela: NAO refaz nada (antes recarregava o catalogo inteiro do zero).
            if (xt.active && xtCatCacheKey(xt.acct) == xtCatCacheKey(acct) && sameCats(list.channelCats, pl.channelCats) &&
                sameCats(list.movieCats, pl.movieCats) && sameCats(list.seriesCats, pl.seriesCats)) {
                saveXtreamCatCache(acct, list);
                say("Lista conferida: " + summary());
                return true;
            }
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
        const bool isFile = url.compare(0, 7, "file://") == 0;          // lista local (colocada por FTP): sem painel Xtream e sem copia salva (le o arquivo sempre)
        if (isFile) useCache = false;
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
        if (!isFile && !pf.preferSavedList()) {
            XtreamAcct acct; Playlist xp; std::string msg;
            say("Carregando categorias...");
            pf.busy("Carregando categorias..."); // rodape + redesenho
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
        std::vector<Entry>().swap(list.channels); std::vector<Entry>().swap(list.movies);
        list.seriesTree.clear(); list.seriesInfo.clear(); list.seriesEpisodes = 0;
        for (auto *cv : {&list.channelCats, &list.movieCats, &list.seriesCats})
            for (auto &c : *cv) if (c.lazy && c.loaded) { std::vector<uint32_t>().swap(c.items); std::vector<std::string>().swap(c.series); c.loaded = false; }
    }

    // Baixa os itens da categoria (se ainda nao baixou). true = categoria pronta.
    std::function<void(const std::string &)> xtLog;              // diagnostico (ligado pela plataforma)
    bool ensureCategory(Tab t, int idx) {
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
        // Rede + leitura do JSON numa thread; a principal so redesenha "Carregando..." (30 ms) e depois monta a lista em fatias curtas.
        // Assim a UI nao trava (nada de 'laco-lento') e a categoria aparece assim que o painel responde. Sem cache em arquivo.
        struct Res { std::atomic<bool> fin{false}; bool got = false, parsed = false; size_t bytes = 0; std::vector<PfRec> recs; };
        auto res = std::make_shared<Res>();
        XtreamAcct acct = xt.acct; Platform *plat = &pf; const std::string cid = c.id;
        const auto tc0 = std::chrono::steady_clock::now();
        bool started = false; std::thread th;
        try {
            th = std::thread([res, t, action, acct, plat, cid] {
                std::string body;
                try {
                    res->got = plat->httpGet(xtreamApi(acct, action, "category_id=" + cid), body);
                    if (res->got) { res->bytes = body.size(); res->parsed = parseCategoryRecs(t, body, res->recs); }
                } catch (...) { res->got = false; res->parsed = false; res->recs.clear(); }
                res->fin = true;
            });
            started = true;
        } catch (...) { started = false; }
        if (started) {
            auto lastDraw = tc0;
            while (!res->fin.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                const auto now = std::chrono::steady_clock::now();
                if (now - lastDraw > std::chrono::milliseconds(250)) {
                    lastDraw = now;
                    pf.busy("Carregando \"" + c.name + "\"...  (" + std::to_string((int)std::chrono::duration_cast<std::chrono::seconds>(now - tc0).count()) + " s)");
                }
            }
            th.join();
        } else {                                                   // sem thread: caminho antigo (na principal)
            std::string body;
            res->got = pf.httpGet(xtreamApi(xt.acct, action, "category_id=" + c.id), body);
            if (res->got) { res->bytes = body.size(); res->parsed = parseCategoryRecs(t, body, res->recs); }
        }
        const auto tc1 = std::chrono::steady_clock::now();
        if (xtLog) xtLog("categoria-baixada " + std::to_string((int)std::chrono::duration_cast<std::chrono::milliseconds>(tc1 - tc0).count()) + "ms bytes=" + std::to_string(res->bytes));
        if (!res->got) { say("Falha ao carregar a categoria (o painel nao respondeu)"); return false; }
        if (!res->parsed) { say("Falha ao carregar a categoria (resposta invalida do painel)"); return false; }
        cur_ = PfItem{t, idx, std::string(), true, std::move(res->recs)};
        curPos_ = 0; curActive_ = true; curItems_.clear(); curNames_.clear();
        try { while (curActive_) { if (applySlice(0.05)) break; } }
        catch (const std::bad_alloc &) { say("Memoria insuficiente para esta categoria"); curActive_ = false; cur_ = PfItem(); }
        if (!c.loaded) { c.loaded = true; }
        say(c.name + ": " + std::to_string(c.size()) + " itens");
        if (prefetch) startPrefetch();                      // a categoria do usuario passou na frente; o resto continua, uma por vez, so o que falta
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
    struct PfRec { std::string name, id, logo, ext, cover, backdrop, plot, url; int added = 0, rate10 = 0; };   // url: so vindo da copia local
    struct PfItem { Tab t; int idx; std::string body; bool ok; std::vector<PfRec> recs; size_t seq = 0; };
    // le o corpo JSON de uma categoria em registros (funcao pura: roda em qualquer thread). false = nao e uma lista
    // bulk != nullptr: resposta do painel SEM filtro de categoria (catalogo todo); os registros vao agrupados pelo category_id.
    static bool parseCategoryRecs(Tab t, const std::string &body, std::vector<PfRec> &out, std::map<std::string, std::vector<PfRec>> *bulk = nullptr) {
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
                if (bulk) (*bulk)[it.str("category_id")].push_back(std::move(r));
                else out.push_back(std::move(r));
            });
        } catch (const std::bad_alloc &) { out.clear(); out.shrink_to_fit(); if (bulk) bulk->clear(); return false; }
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
                if (cur_.t == Tab::Channels) { e.kind = Kind::Channel; e.url = !r.url.empty() ? std::move(r.url) : xtreamLiveUrl(xt.acct, r.id); list.channels.push_back(std::move(e)); curItems_.push_back((uint32_t)list.channels.size() - 1); }
                else { e.kind = Kind::Movie; e.url = !r.url.empty() ? std::move(r.url) : xtreamMovieUrl(xt.acct, r.id, r.ext); e.added = r.added; e.rate10 = r.rate10; list.movies.push_back(std::move(e)); curItems_.push_back((uint32_t)list.movies.size() - 1); }
            }
            if ((curPos_ & 63) == 0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > budgetSec) return false;
        }
        std::sort(curNames_.begin(), curNames_.end());
        Category &c = cv[cur_.idx];
        c.items = std::move(curItems_); c.series = std::move(curNames_); c.loaded = true;
        curActive_ = false; cur_ = PfItem(); curItems_.clear(); curNames_.clear();
        return true;
    }
    // Na abertura do app: carrega itens de TODAS as categorias com progresso "Carregando categorias 0/N" ... "N/N".
    // SEM cache local: tudo vem do painel. UMA conexao por vez (painel IPTV recusa/devolve vazio com varias conexoes juntas: testei 3+ e
    // as series e os filmes chegaram vazios). Cada aba e pedida inteira (1 pedido grande) numa thread auxiliar enquanto a principal
    // redesenha a tela (contador + segundos), assim o app nunca fica "parado" durante o download.
    bool fillAllCategoriesProgress() {
        if (!xt.active) return true;
        stopPrefetch(0.5);
        const size_t total = list.channelCats.size() + list.movieCats.size() + list.seriesCats.size();
        if (total == 0) return true;
        size_t done = 0;
        const auto t0 = std::chrono::steady_clock::now();
        auto progress = [&](bool withTime) {
            std::string m = "Carregando categorias " + std::to_string(done) + "/" + std::to_string(total) + "...";
            if (withTime) m += "  (" + std::to_string((int)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t0).count()) + " s)";
            say(m);
            pf.busy(m);
        };
        progress(false);
        auto fillTab = [&](Tab t) {
            std::vector<Category> &cv = t == Tab::Channels ? list.channelCats : t == Tab::Movies ? list.movieCats : list.seriesCats;
            if (cv.empty()) return;
            const char *action = t == Tab::Channels ? "get_live_streams" : t == Tab::Movies ? "get_vod_streams" : "get_series";
            // pedido grande da aba numa thread (NAO e de segundo plano: usa a mesma fila de rede de sempre); a principal so espera e redesenha
            struct Res { std::atomic<bool> fin{false}; bool ok = false; std::map<std::string, std::vector<PfRec>> by; };
            auto res = std::make_shared<Res>();
            XtreamAcct acct = xt.acct; Platform *plat = &pf;
            std::vector<std::string> ids; for (const auto &c : cv) ids.push_back(c.id);
            bool started = false;
            std::thread th;
            try {
                th = std::thread([res, t, action, acct, plat, ids] {
                    std::string body; bool ok = false;
                    try { ok = plat->httpGet(xtreamApi(acct, action), body); } catch (...) { ok = false; }
                    if (ok) { std::vector<PfRec> none; try { ok = parseCategoryRecs(t, body, none, &res->by); } catch (...) { ok = false; } }
                    std::string().swap(body);
                    if (ok) {                                           // vazio ou sem nenhum category_id conhecido: nao confia (pede por categoria)
                        size_t items = 0, matched = 0;
                        for (auto &kv : res->by) items += kv.second.size();
                        for (const auto &id : ids) if (res->by.count(id)) matched++;
                        if (items == 0 || matched == 0) ok = false;
                    }
                    if (!ok) res->by.clear();
                    res->ok = ok;
                    res->fin = true;
                });
                started = true;
            } catch (...) { started = false; }
            bool bulkOk = false;
            if (started) {
                auto lastDraw = std::chrono::steady_clock::now();
                while (!res->fin.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                    if (std::chrono::steady_clock::now() - lastDraw > std::chrono::milliseconds(250)) { progress(true); lastDraw = std::chrono::steady_clock::now(); }
                }
                th.join();
                bulkOk = res->ok;
            }
            if (!bulkOk) {                                              // pedido grande falhou: uma categoria por pedido, uma de cada vez
                for (int i = 0; i < (int)cv.size(); i++) { ensureCategory(t, i); ++done; progress(false); }
                return;
            }
            for (int i = 0; i < (int)cv.size(); i++) {
                Category &c = cv[i];
                if (!c.unloaded()) { ++done; progress(false); continue; }
                auto it = res->by.find(c.id);
                if (it == res->by.end() || it->second.empty()) { c.loaded = true; ++done; progress(false); continue; }
                cur_ = PfItem{t, i, std::string(), true, std::move(it->second)};
                curPos_ = 0; curActive_ = true; curItems_.clear(); curNames_.clear();
                while (curActive_) { if (applySlice(2.0)) break; }
                ++done;
                if (i % 4 == 0 || i + 1 == (int)cv.size()) progress(false);
            }
        };
        fillTab(Tab::Channels);
        fillTab(Tab::Movies);
        fillTab(Tab::Series);
        pf.releaseIdleConnections();
        say("Categorias prontas: " + std::to_string(total) + "/" + std::to_string(total));
        pf.busy("Categorias prontas: " + std::to_string(total) + "/" + std::to_string(total));
        return true;
    }

    struct PfShared { std::atomic<bool> stop{false}, finished{false}; std::atomic<bool> ordered{false}; std::atomic<size_t> want{0}; std::mutex m; std::deque<PfItem> q; size_t total = 0, done = 0; };
    std::shared_ptr<PfShared> pfs_;
    std::thread pfTh_;

    void prefetchMaybeStart() {
        if (prefetchDeferFrames <= 0) return;
        if (--prefetchDeferFrames == 0) startPrefetch();
    }
    std::chrono::steady_clock::time_point prefetchT0_{}; long long prefetchWait0_ = 0;
    void startPrefetch() {
        if (!prefetch || !xt.active) return;
        itemsFromCache_ = false;
        struct Job { Tab t; int idx; std::string id; };
        std::vector<Job> jobs;
        size_t n[3] = {list.channelCats.size(), list.movieCats.size(), list.seriesCats.size()};
        size_t mx = std::max(n[0], std::max(n[1], n[2]));
        for (size_t i = 0; i < mx; i++) {                      // intercala as abas: a 1a categoria de cada uma chega logo (so as que faltam carregar)
            if (i < n[1] && list.movieCats[i].unloaded()) jobs.push_back({Tab::Movies, (int)i, list.movieCats[i].id});
            if (i < n[2] && list.seriesCats[i].unloaded()) jobs.push_back({Tab::Series, (int)i, list.seriesCats[i].id});
            if (i < n[0] && list.channelCats[i].unloaded()) jobs.push_back({Tab::Channels, (int)i, list.channelCats[i].id});
        }
        if (jobs.empty()) return;
        say("Carregando categorias 0/" + std::to_string(jobs.size()) + "...");
        prefetchT0_ = std::chrono::steady_clock::now(); prefetchWait0_ = bgWaitedMs().load();
        const bool bulk = prefetchBulk;
        auto sh = std::make_shared<PfShared>(); sh->total = jobs.size(); sh->ordered = true;      // varias conexoes: a thread principal aplica na ORDEM dos pedidos
        pfs_ = sh;
        XtreamAcct acct = xt.acct; Platform *plat = &pf;
        // 5 conexoes em paralelo (cada uma propria, fora da fila geral): o catalogo baixa ~5x mais rapido. Uma thread coordena e espera as outras.
        pfTh_ = std::thread([sh, jobs, acct, plat, bulk] {
            bgPrio();
            // FASE 1 (rapida): o painel responde o catalogo INTEIRO de cada aba num pedido so (sem category_id) e a app separa por categoria.
            // ~105 pedidos pequenos (cada um com ~0,4 s so de espera) viram 3 pedidos grandes. Se o painel nao aceitar, cai no modo antigo
            // (uma categoria por pedido) so para a aba que falhou.
            auto skip = std::make_shared<std::vector<char>>(jobs.size(), 0);
            if (bulk) {
                // As 3 abas baixam em sequencia (uma conexao).
                auto doTab = [&](Tab bt) {
                    bgPrio();
                    if (sh->stop) return;
                    const char *action = bt == Tab::Channels ? "get_live_streams" : bt == Tab::Movies ? "get_vod_streams" : "get_series";
                    const auto b0 = std::chrono::steady_clock::now();
                    std::string body; bool ok = false;
                    try { ok = plat->httpGet(xtreamApi(acct, action), body); } catch (...) { ok = false; }
                    const size_t bytes = body.size();
                    const auto b1 = std::chrono::steady_clock::now();
                    std::map<std::string, std::vector<PfRec>> by; std::vector<PfRec> none;
                    if (ok) ok = parseCategoryRecs(bt, body, none, &by);
                    std::string().swap(body);
                    size_t items = 0, matched = 0;
                    for (auto &kv : by) items += kv.second.size();
                    for (size_t k = 0; k < jobs.size(); k++) if (jobs[k].t == bt && by.count(jobs[k].id)) matched++;
                    if (ok && (items == 0 || matched == 0)) ok = false;           // vazio ou sem category_id: nao confia, usa o modo antigo
                    plat->diag(std::string("catalogo-bulk ") + action + " ok=" + (ok ? "1" : "0") + " bytes=" + std::to_string(bytes) + " itens=" + std::to_string(items) +
                               " cats=" + std::to_string(matched) + " rede=" + std::to_string((int)std::chrono::duration_cast<std::chrono::milliseconds>(b1 - b0).count()) +
                               "ms total=" + std::to_string((int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - b0).count()) + "ms");
                    if (!ok) return;
                    std::lock_guard<std::mutex> l(sh->m);
                    for (size_t k = 0; k < jobs.size(); k++) {
                        if (jobs[k].t != bt) continue;
                        PfItem it{bt, jobs[k].idx, std::string(), true}; it.seq = k;
                        auto f = by.find(jobs[k].id); if (f != by.end()) it.recs = std::move(f->second);
                        (*skip)[k] = 1;
                        sh->q.push_back(std::move(it));
                    }
                };
                // UMA conexao por vez: o painel limita a 1 conexao por usuario (com 3 juntas, filmes/series chegavam vazios e caia no modo
                // lento, 1 pedido por categoria). Sao 3 pedidos grandes em sequencia (~segundos) em vez de ~100 pedidos de ~1 s cada.
                doTab(Tab::Movies);
                doTab(Tab::Series);
                doTab(Tab::Channels);
            }
            auto next = std::make_shared<std::atomic<size_t>>(0);
            auto worker = [sh, jobs, acct, plat, next, skip] {
                bgPrio();
                for (;;) {
                    const size_t k = next->fetch_add(1);
                    if (k >= jobs.size() || sh->stop) break;
                    if ((*skip)[k]) continue;                          // ja veio no pedido grande da aba
                    const Job &j = jobs[k];
                    while (!sh->stop) {                                // a thread principal e mais lenta que a rede: espera ela esvaziar a fila
                        { std::lock_guard<std::mutex> l(sh->m); if (sh->q.size() < 12 || k == sh->want.load()) break; }
                        std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    }
                    if (sh->stop) break;
                    const char *action = j.t == Tab::Channels ? "get_live_streams" : j.t == Tab::Movies ? "get_vod_streams" : "get_series";
                    PfItem it{j.t, j.idx, std::string(), false}; it.seq = k;
                    try { it.ok = plat->httpGet(xtreamApi(acct, action, "category_id=" + j.id), it.body); } catch (...) { it.ok = false; }
                    if (it.ok) { it.ok = parseCategoryRecs(j.t, it.body, it.recs); std::string().swap(it.body); }          // leitura pesada AQUI, fora da thread principal
                    std::lock_guard<std::mutex> l(sh->m);
                    sh->q.push_back(std::move(it));
                }
            };
            std::vector<std::thread> ws;
            for (int w = 0; w < 1; w++) { try { ws.emplace_back(worker); } catch (...) {} }      // modo antigo (so se o pedido grande falhar): 2 conexoes
            worker();
            for (auto &t : ws) t.join();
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
        // Varias categorias por quadro (ate ~12 ms): com a copia local sao centenas de categorias prontas e uma por quadro levaria segundos.
        const auto tb = std::chrono::steady_clock::now();
        bool any = false;
        const double budget = (pfs_ && itemsFromCache_) ? 0.024 : 0.012;     // copia local: tudo ja esta em memoria, usa mais tempo por quadro
        for (int i = 0; i < 4096; i++) {
            any |= prefetchTickOne();
            if (!pfs_ || !xt.active) break;
            if (std::chrono::duration<double>(std::chrono::steady_clock::now() - tb).count() > budget) break;
            if (!curActive_) { std::lock_guard<std::mutex> l(pfs_->m); if (pfs_->q.empty()) break; }
        }
        return any;
    }
    bool prefetchTickOne() {
        if (!pfs_ || !xt.active) return false;
        if (curActive_) {                                       // continua a categoria em andamento (fatia de ~10 ms)
            bool fin = applySlice(0.020);
            if (fin) { say("Carregando categorias " + std::to_string(pfs_ ? pfs_->done : 0) + "/" + std::to_string(pfs_ ? pfs_->total : 0) + "..."); }
            return true;
        }
        PfItem it; bool got = false;
        {
            std::lock_guard<std::mutex> l(pfs_->m);
            if (!pfs_->q.empty()) {
                if (!pfs_->ordered) { it = std::move(pfs_->q.front()); pfs_->q.pop_front(); got = true; }
                else {                                          // ordem dos pedidos (as conexoes em paralelo terminam fora de ordem)
                    for (auto q = pfs_->q.begin(); q != pfs_->q.end(); ++q) if (q->seq == pfs_->want.load()) { it = std::move(*q); pfs_->q.erase(q); got = true; pfs_->want++; break; }
                }
            }
        }
        if (!got) {
            if (pfs_->finished) {
                bool empty; { std::lock_guard<std::mutex> l(pfs_->m); empty = pfs_->q.empty(); }      // (o lock tem que soltar ANTES do reset abaixo)
                if (empty) { if (pfTh_.joinable()) pfTh_.join(); if (loadedCount() > 0) say("Catalogo carregado: " + summaryXt()); pfs_.reset(); if (!itemsFromCache_ && loadedCount() > 0) saveItemsCache();
            if (xtLog) xtLog("catalogo-prefetch-fim ms=" + std::to_string((long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - prefetchT0_).count()) + " esperou-usuario-ms=" + std::to_string(bgWaitedMs().load() - prefetchWait0_) + " " + summaryXt());
            return true; }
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
            if (!itemsFromCache_) saveItemsCache();
            return true;
        }
        Category &c = cv[it.idx];
        if (!c.unloaded()) return false;                        // o usuario ja abriu esta
        if (!it.ok) return false;                               // falhou: continua lazy (abre ao apertar X)
        say("Carregando categorias " + std::to_string(pfs_->done) + "/" + std::to_string(pfs_->total) + "...");
        cur_ = std::move(it); curPos_ = 0; curActive_ = true; curItems_.clear(); curNames_.clear();
        applySlice(0.020);
        return true;
    }
    // ---- Copia local do catalogo (/data/kickiptv_xtitems.dat) ----
    // Formato: "XI1\n<conta>\n<hora>\n" e depois, por categoria carregada, "#\t<C|M|S>\t<id da categoria>\n" seguido de um registro por linha
    // (campos separados por TAB): canais/filmes = nome, logo, url, added, nota | series = nome, id, capa, backdrop, sinopse (cortada).
    bool itemsFromCache_ = false;
    static constexpr size_t kItemsCacheMax = 40u << 20;      // maior que isso: nao grava (memoria do PS4)
    static constexpr long long kItemsBundled = 1;            // "hora" 1 = catalogo embutido no PKG (tools/mkcatalog.cpp)
    static constexpr long kItemsCacheAgeSec = 30L * 24 * 3600; // copia local vale 30 dias (a lista e conferida em segundo plano a cada abertura)
    static void icField(std::string &o, const std::string &v, size_t cap = 0) {
        size_t n = cap && v.size() > cap ? cap : v.size();
        if (n < v.size()) while (n > 0 && ((unsigned char)v[n] & 0xC0) == 0x80) n--;      // nao corta no meio de um caractere UTF-8
        for (size_t i = 0; i < n; i++) { char c = v[i]; o.push_back(c == '\t' || c == '\n' || c == '\r' ? ' ' : c); }
    }
    void invalidateItemsCache() { try { pf.saveBlob("xtitems", ""); } catch (...) {} }
    void saveItemsCache() {
        return; // desligado: sem copia local do catalogo (xtitems)
        if (!xt.active || !xt.acct.valid()) return;
        try {
            std::string o = "XI1\n" + xtCatCacheKey(xt.acct) + "\n" + std::to_string((long long)time(nullptr)) + "\n";
            size_t groups = 0;
            auto dump = [&](char tag, const std::vector<Category> &cv) {
                for (const auto &c : cv) {
                    if (!c.loaded || c.id.empty() || c.recent) continue;
                    o += "#\t"; o.push_back(tag); o.push_back('\t'); icField(o, c.id); o.push_back('\n'); groups++;
                    if (tag == 'S') {
                        for (const auto &n : c.series) {
                            auto it = list.seriesInfo.find(n); if (it == list.seriesInfo.end()) continue;
                            icField(o, n); o.push_back('\t'); icField(o, it->second.id); o.push_back('\t'); icField(o, it->second.cover); o.push_back('\t');
                            icField(o, it->second.backdrop); o.push_back('\t'); icField(o, it->second.plot, 240); o.push_back('\n');
                        }
                    } else {
                        const std::vector<Entry> &ev = tag == 'C' ? list.channels : list.movies;
                        for (uint32_t i : c.items) {
                            if (i >= ev.size()) continue;
                            const Entry &e = ev[i];
                            icField(o, e.name); o.push_back('\t'); icField(o, e.logo); o.push_back('\t'); icField(o, e.url); o.push_back('\t');
                            o += std::to_string(e.added); o.push_back('\t'); o += std::to_string(e.rate10); o.push_back('\n');
                        }
                    }
                    if (o.size() > kItemsCacheMax) return;
                }
            };
            dump('C', list.channelCats); if (o.size() <= kItemsCacheMax) dump('M', list.movieCats); if (o.size() <= kItemsCacheMax) dump('S', list.seriesCats);
            if (groups == 0 || o.size() > kItemsCacheMax) return;
            pf.saveBlob("xtitems", o);
            if (xtLog) xtLog("catalogo-copia-gravada bytes=" + std::to_string(o.size()) + " categorias=" + std::to_string(groups));
        } catch (...) {}
    }
    // Poe o catalogo da copia local na fila do prefetch (uma thread le o arquivo; a principal monta a lista em fatias). true = iniciou.
    bool startItemsCache() {


        if (!xt.active || list.channelCats.size() + list.movieCats.size() + list.seriesCats.size() == 0) return false;
        if (pf.localFileExists("/data/kickiptv_sem_copia")) { if (xtLog) xtLog("catalogo-copia-ignorada: /data/kickiptv_sem_copia"); return false; }    // arquivo vazio = sempre baixa o catalogo da rede
        std::string blob;
        try { blob = pf.loadBlob("xtitems", kItemsCacheMax + 1024); } catch (...) { return false; }
        if (blob.size() < 16 || blob.compare(0, 4, "XI1\n") != 0) { if (xtLog) xtLog("catalogo-copia-ignorada: sem copia (bytes=" + std::to_string(blob.size()) + ")"); return false; }
        size_t p1 = blob.find('\n', 4), p2 = p1 == std::string::npos ? p1 : blob.find('\n', p1 + 1);
        if (p2 == std::string::npos) return false;
        if (blob.compare(4, p1 - 4, xtCatCacheKey(xt.acct)) != 0) { if (xtLog) xtLog("catalogo-copia-ignorada: conta diferente (" + blob.substr(4, p1 - 4) + " x " + xtCatCacheKey(xt.acct) + ")"); return false; }
        const long long when = atoll(blob.c_str() + p1 + 1), now = (long long)time(nullptr);
        if (when != kItemsBundled && (when <= 0 || now - when > kItemsCacheAgeSec || when - now > 86400)) return false;   // when == 1: catalogo que vem DENTRO do app (gerado no build): vale sempre
        std::map<std::string, int> idx[3];                     // id da categoria -> posicao (0 canais, 1 filmes, 2 series)
        for (size_t i = 0; i < list.channelCats.size(); i++) idx[0][list.channelCats[i].id] = (int)i;
        for (size_t i = 0; i < list.movieCats.size(); i++) idx[1][list.movieCats[i].id] = (int)i;
        for (size_t i = 0; i < list.seriesCats.size(); i++) idx[2][list.seriesCats[i].id] = (int)i;
        size_t groups = 0; for (size_t q = p2; (q = blob.find("\n#\t", q)) != std::string::npos; q += 3) groups++;
        if (groups == 0) return false;
        stopPrefetch(0.3);
        auto sh = std::make_shared<PfShared>(); sh->total = groups;
        pfs_ = sh; itemsFromCache_ = true;
        pfTh_ = std::thread([sh, blob = std::move(blob), p2, idx] {
            try {
                const char *b = blob.data(), *end = b + blob.size(), *p = b + p2 + 1;
                Tab curT = Tab::Channels; int curI = -1; bool curOk = false; PfItem it{Tab::Channels, -1, std::string(), true, {}};
                auto flush = [&] {
                    if (!curOk) return;
                    while (!sh->stop) { std::lock_guard<std::mutex> l(sh->m); if (sh->q.size() < 400) { sh->q.push_back(std::move(it)); break; } std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
                    curOk = false; it = PfItem{curT, -1, std::string(), true, {}};
                };
                while (p < end && !sh->stop) {
                    const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p)); if (!nl) nl = end;
                    std::vector<std::string> f; { const char *a = p; for (const char *q = p; q <= nl; q++) if (q == nl || *q == '\t') { f.emplace_back(a, (size_t)(q - a)); a = q + 1; } }
                    if (f.size() >= 3 && f[0] == "#") {
                        flush();
                        const char tg = f[1].empty() ? 0 : f[1][0];
                        const int ti = tg == 'C' ? 0 : tg == 'M' ? 1 : tg == 'S' ? 2 : -1;
                        if (ti >= 0) { auto k = idx[ti].find(f[2]); if (k != idx[ti].end()) { curT = ti == 0 ? Tab::Channels : ti == 1 ? Tab::Movies : Tab::Series; curI = k->second; curOk = true; it = PfItem{curT, curI, std::string(), true, {}}; } }
                    } else if (curOk && f.size() >= 5) {
                        PfRec r; r.name = std::move(f[0]);
                        if (curT == Tab::Series) { r.id = std::move(f[1]); r.cover = std::move(f[2]); r.backdrop = std::move(f[3]); r.plot = std::move(f[4]); }
                        else { r.logo = std::move(f[1]); r.url = std::move(f[2]); r.added = atoi(f[3].c_str()); r.rate10 = atoi(f[4].c_str()); r.id = "-"; }
                        if (!r.name.empty() && !r.id.empty()) it.recs.push_back(std::move(r));
                    }
                    p = nl + 1;
                }
                flush();
            } catch (...) {}
            sh->finished = true;
        });
        if (xtLog) xtLog("catalogo-copia-lendo categorias=" + std::to_string(groups));
        return true;
    }
    std::string summaryXt() const {
        return std::to_string(list.channels.size()) + " canais | " + std::to_string(list.movies.size()) + " filmes | " + std::to_string(list.seriesInfo.size()) + " series";
    }

    // Episodios de uma serie do painel (get_series_info). true = tem episodios na arvore.
    bool ensureSeries(const std::string &name) {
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
        std::string id = xtMovieIdFromUrl(e.url);
        if (id.empty()) return false;
        const std::string key = "m:" + id;
        auto c = metaCache.find(key);
        if (c == metaCache.end()) {
            // Sem travar a tela: a consulta get_vod_info roda na thread de segundo plano; a UI chama de novo (asyncPoll) e os dados entram quando chegarem.
            HeroInfo hi;
            if (!heroInfoGet(key, hi) || !hi.hasFull) { heroInfoRequest(key, id); return false; }
            c = metaCache.emplace(key, hi.full).first;
        }
        applyMeta(c->second, m);
        return true;
    }
    // Series (so painel Xtream): os dados vieram junto com os episodios (ensureSeries).
    bool seriesMeta(const std::string &name, DetailMeta &m) {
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
    struct HeroInfo { std::string backdrop, plot, logo; DetailMeta full; bool hasFull = false; };   // full: todos os dados do get_vod_info (detalhes do filme)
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
                        for (int tent = 0; tent < 3 && !sh->stop; tent++) {          // rede ocupada com o catalogo: tenta de novo (antes uma falha deixava o carrossel vazio para sempre)
                        if (tent > 0) std::this_thread::sleep_for(std::chrono::milliseconds(1500));
                        bool pgOk = false;
                        try {
                            std::string b, u = "https://api.themoviedb.org/3/discover/movie?api_key=" + tk + "&language=pt-BR&region=BR&include_adult=false&sort_by=popularity.desc&primary_release_date.gte=" + since + "&page=" + std::to_string(pg);
                            Json j;
                            if (plat->httpGet(u, b) && jsonParse(b, j))
                                if (const Json *rs = j.get("results"); rs && rs->isArr()) {
                                    pgOk = true;
                                    for (const Json &e : rs->arr) {
                                        Trend x; x.id = e.str("id"); x.title = e.str("title"); x.orig = e.str("original_title"); x.overview = e.str("overview");
                                        std::string d = e.str("release_date"); x.year = d.size() >= 4 ? d.substr(0, 4) : "";
                                        std::string bd = e.str("backdrop_path"); if (!bd.empty()) x.backdrop = "https://image.tmdb.org/t/p/w780" + bd;
                                        if (!x.id.empty() && !x.backdrop.empty() && !x.title.empty()) tr.push_back(x);
                                    }
                                }
                        } catch (...) {}
                        if (pgOk) break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(120));
                    }
                    plat->diag("carrossel-tmdb filmes=" + std::to_string(tr.size()));
                    {
                        std::lock_guard<std::mutex> l(sh->m);
                        if (tr.empty() && !sh->stop) sh->asked.erase("T");            // falhou: libera para pedir de novo (a tela repete a cada ~8 s)
                        else { sh->trend = tr; sh->trendDone = true; }
                    }
                    continue;
                }
                HeroInfo hi; std::string body; Json j; std::string tmdbId;
                const bool isSeries = !r.key.empty() && r.key[0] == 's';
                if (r.key[0] == 't') tmdbId = r.id;                        // so a logo (o painel nao e consultado)
                else try {
                    if (plat->httpGet(xtreamApi(acct, isSeries ? "get_series_info" : "get_vod_info", std::string(isSeries ? "series_id=" : "vod_id=") + r.id), body) && jsonParse(body, j))
                        if (const Json *info = j.get("info")) {
                            DetailMeta d; xtFillMeta(*info, d); hi.backdrop = d.backdrop; hi.plot = d.plot; hi.full = d; hi.hasFull = true;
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


// ---- loginguard: usa Platform (definido acima) ----
inline bool loginguard::checkOnce(Platform &pf, const std::string &login, const std::string &pass, const std::string &device,
                                  int &httpStatus, bool &netOk, Verdict &verdict) {
    httpStatus = 0;
    netOk = false;
    verdict = Verdict{};
    const std::string q = trimLogin(login);
    if (q.empty()) return false;
    // 1) status_login_v2 (motivo + validade + limite de aparelhos)
    {
        const std::string body = std::string("{\"p\":") + jsonString(q) + ",\"s\":" + jsonString(pass) + ",\"d\":" + jsonString(device) + "}";
        std::string out;
        int st = 0;
        const bool ok = pf.httpJsonPost(kRpcUrlV2, kApiKey, body, out, st, kTimeoutSec);
        httpStatus = st;
        netOk = ok;
        if (!ok) return false;
        if (st == 200 && parseVerdict(out, verdict)) return verdict.ok;
        if (st != 404 && !(st == 200)) return false;        // erro real (rede/servidor): nao cai no v1
    }
    // 2) servidor antigo (v2 ainda nao criada): status_login so com {p,s}
    const std::string body = std::string("{\"p\":") + jsonString(q) + ",\"s\":" + jsonString(pass) + "}";
    std::string out;
    int st = 0;
    const bool ok = pf.httpJsonPost(kRpcUrl, kApiKey, body, out, st, kTimeoutSec);
    httpStatus = st;
    netOk = ok;
    if (!ok || st != 200) return false;
    verdict.ok = bodyIsTrue(out);
    return verdict.ok;
}

inline void loginguard::Guard::loadFromDisk(Platform &pf) {
    setLogin(pf.loadSetting("applogin"));
    std::string dv = pf.loadSetting("appdevice");
    if (dv.size() < 8) {                                   // 1a vez: id aleatorio deste aparelho (limite de aparelhos no servidor)
        static const char hx[] = "0123456789abcdef";
        std::mt19937_64 rng((uint64_t)std::chrono::steady_clock::now().time_since_epoch().count() ^ (uint64_t)(uintptr_t)this ^ (uint64_t)time(nullptr) * 0x9E3779B97F4A7C15ull);
        dv.clear();
        for (int i = 0; i < 20; i++) dv += hx[rng() & 15];
        pf.saveSetting("appdevice", dv);
    }
    { std::lock_guard<std::mutex> lk(mu); device = dv; }
    const std::string sv = deobfuscatePass(pf.loadSetting("appsenha"), dv);
    setPass(sv);
    passPersisted = !sv.empty();
}

inline void loginguard::Guard::savePassToDisk(Platform &pf) {
    const std::string pw = currentPass();
    if (pw.empty()) return;
    pf.saveSetting("appsenha", obfuscatePass(pw, currentDevice()));
    passPersisted = true;
}

inline void loginguard::Guard::clearPassOnDisk(Platform &pf) {
    pf.saveSetting("appsenha", "");
    setPass("");
    passPersisted = false;
}

inline void loginguard::Guard::saveToDisk(Platform &pf) {
    pf.saveSetting("applogin", currentLogin());
}

inline void loginguard::Guard::startCheck(Platform &pf, bool keepOnNetFail, std::function<void()> onDone) {
    if (checking.exchange(true)) return;
    const std::string q = currentLogin();
    const std::string pw = currentPass();
    if (q.empty()) {
        liberado.store(false);
        lastHttp.store(0);
        lastNetOk.store(false);
        checking.store(false);
        if (onDone) onDone();
        return;
    }
    std::thread([this, &pf, q, pw, keepOnNetFail, onDone]() {
        int st = 0; bool net = false;
        bool ok = false;
        Verdict vd;
        try { ok = checkOnce(pf, q, pw, currentDevice(), st, net, vd); } catch (...) { ok = false; net = false; st = 0; }
        if (net && st == 200) {
            { std::lock_guard<std::mutex> lk(mu); motivo = vd.motivo; }
            using clk = std::chrono::steady_clock;
            restamAtMs.store(std::chrono::duration_cast<std::chrono::milliseconds>(clk::now().time_since_epoch()).count());
            restamS.store(ok ? vd.restamS : -1);
        }
        lastHttp.store(st);
        lastNetOk.store(net);
        if (ok) liberado.store(true);
        else if (!(keepOnNetFail && !net && liberado.load())) liberado.store(false);
        using clock = std::chrono::steady_clock;
        lastCheckMs.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                              clock::now().time_since_epoch()).count());
        char line[96];
        snprintf(line, sizeof line, "login-check http=%d liberado=%d", st, liberado.load() ? 1 : 0);
        try { pf.diag(line); } catch (...) {}
        checking.store(false);
        if (onDone) { try { onDone(); } catch (...) {} }
    }).detach();
}
