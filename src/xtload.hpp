#pragma once
// Conexao com um painel Xtream (player_api.php): confere o login e busca SO os nomes das categorias (3 requisicoes pequenas).
// Os itens de cada categoria sao baixados depois, quando voce abre a categoria (App::ensureCategory).
// Listas de provedores grandes (200 mil+ itens) nao cabem na memoria do PS4 como M3U; assim nao ha limite.
// Independente de plataforma (a rede entra como funcao): testavel no PC.
#include "thrprio.hpp"
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "json.hpp"
#include "m3u.hpp"
#include "xtream.hpp"

using XtGet = std::function<bool(const std::string &url, std::string &body)>;

// 1 = conectou (out preenchido) | 0 = nao e um painel Xtream (usa a lista M3U) | 2 = o painel recusou o login (msg explica)
// 3 = E um painel Xtream (link com usuario e senha) mas nao respondeu agora (rede/painel lento ou limite de conexoes): NAO cai na lista M3U
//     inteira (centenas de MB, a conexao nao aguenta e a tela so mostrava "conexao caiu"); msg explica e o usuario tenta de novo.
// status = status HTTP da ultima consulta (0 = sem resposta). Cada consulta tenta ate 'attempts' vezes (o painel as vezes demora na 1a).
inline int xtreamConnect(const XtGet &get, const std::string &url, XtreamAcct &acct, Playlist &out, std::string &msg,
                         const std::function<int()> &status = nullptr, int attempts = 3, int retryMs = 500) {
    msg.clear();
    if (!xtreamParse(url, acct)) return 0;
    bool notApi = false;                         // o servidor respondeu 404/405/410: nao tem player_api.php (lista M3U comum)
    auto fetch = [&](const std::string &u, std::string &body) {
        for (int a = 0; a < attempts; a++) {
            body.clear();
            if (get(u, body)) return true;
            int st = status ? status() : 0;
            if (st == 404 || st == 405 || st == 410) { notApi = true; return false; }
            if (a + 1 < attempts && retryMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(retryMs * (a + 1)));
        }
        return false;
    };
    auto fail = [&](const std::string &what) {
        int st = status ? status() : 0;
        msg = "Falha ao conectar no painel IPTV (" + what + (st > 0 ? ", HTTP " + std::to_string(st) : std::string(", sem resposta")) +
              "). A lista inteira nao e baixada: tente de novo.";
        return 3;
    };
    std::string body; Json j;
    if (!fetch(xtreamApi(acct), body)) return notApi ? 0 : fail("login");
    if (!jsonParse(body, j)) return 0;           // respondeu, mas nao e JSON: servidor comum com usuario/senha no link -> lista M3U
    const Json *ui = j.get("user_info");
    if (!ui) return 0;
    if (ui->num("auth", 0) != 1) { msg = "Falha: o painel recusou o usuario/senha (conta expirada?)"; return 2; }
    static const char *actions[3] = {"get_live_categories", "get_vod_categories", "get_series_categories"};
    Playlist p; p.xtream = true;
    std::vector<Category> *dst[3] = {&p.channelCats, &p.movieCats, &p.seriesCats};
    size_t total = 0;
    bool anyFail = false;
    for (int i = 0; i < 3; i++) {
        std::string cb;
        if (!fetch(xtreamApi(acct, actions[i]), cb)) { anyFail = true; continue; }
        jsonForEach(cb, [&](const Json &c) {
            std::string id = c.str("category_id");
            if (id.empty()) return;
            if (isAdultCategory(c.str("category_name"))) return;          // categoria adulta: nao aparece (nem baixa os itens)
            Category cat; cat.id = id; cat.lazy = true; cat.loaded = false;
            cat.name = cleanCategory(c.str("category_name", "Categoria " + id));
            dst[i]->push_back(std::move(cat));
        });
        total += dst[i]->size();
    }
    if (total == 0) return anyFail ? fail("categorias") : 0;      // login ok mas nenhuma categoria chegou: erro (nao baixa a lista); painel realmente vazio: lista M3U
    out = std::move(p);
    return 1;
}

// Conecta numa thread propria (o app abre e responde na hora). A thread so faz rede e monta o resultado.
class XtLoader {
public:
    struct Result { int code = 0; XtreamAcct acct; std::shared_ptr<Playlist> list; std::string msg; };
    XtLoader() = default;
    XtLoader(const XtLoader &) = delete;
    XtLoader &operator=(const XtLoader &) = delete;
    ~XtLoader() { cancel(0.5); }

    void start(const std::string &url, XtGet get) {
        cancel(0.5);
        sh_ = std::make_shared<Shared>();
        taken_ = false;
        auto sh = sh_;
        th_ = std::thread([sh, url, get] {
            bgPrio();
            Result r; r.list = std::make_shared<Playlist>();
            try { r.code = xtreamConnect(get, url, r.acct, *r.list, r.msg); } catch (...) { r.code = 0; }
            { std::lock_guard<std::mutex> l(sh->m); sh->res = std::move(r); }
            sh->finished = true;
        });
    }
    bool cancel(double waitSec = 3.0) {
        if (!sh_) return true;
        auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(waitSec);
        while (!sh_->finished && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (th_.joinable()) { if (sh_->finished) th_.join(); else th_.detach(); }
        return sh_->finished.load();
    }
    bool running() const { return sh_ && !sh_->finished && !taken_; }
    bool stillAlive() const { return sh_ && !sh_->finished; }
    // Thread principal: devolve true UMA vez, quando terminou.
    bool take(Result &out) {
        if (!sh_ || taken_ || !sh_->finished) return false;
        taken_ = true;
        if (th_.joinable()) th_.join();
        std::lock_guard<std::mutex> l(sh_->m);
        out = std::move(sh_->res);
        return true;
    }

private:
    struct Shared { std::atomic<bool> finished{false}; std::mutex m; Result res; };
    std::shared_ptr<Shared> sh_;
    std::thread th_;
    bool taken_ = false;
};
