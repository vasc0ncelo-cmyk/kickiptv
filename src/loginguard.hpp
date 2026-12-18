#pragma once
// Login proprio do app (plano B), separado da lista/Xtream.
// - Guarda o usuario ("applogin") e, DEPOIS de um login liberado, a senha ("appsenha") em /data, para entrar sozinho nas proximas aberturas.
//   A senha e apagada do disco quando o servidor responde que o acesso foi bloqueado (ai o login e pedido de novo).
// - Nunca grava o status "liberado" em disco: ele vem so da rede.
// - POST JSON em RPC status_login no Supabase; so libera com HTTP 200 e corpo true.
// As funcoes que usam Platform sao definidas no final de app.hpp (apos struct Platform).

#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

struct Platform;

namespace loginguard {

static constexpr const char *kRpcUrl =
    "https://niwplivwwsawypqznauo.supabase.co/rest/v1/rpc/status_login";
static constexpr const char *kApiKey =
    "sb_publishable_381wKemUlkbAcnoVjIoV8Q_m0QJ9GkM";
static constexpr int kTimeoutSec = 6;
static constexpr int kRecheckSec = 10 * 60;

inline std::string trimLogin(std::string s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    s = s.substr(a, b - a + 1);
    if (s.size() > 64) s.resize(64);
    return s;
}

inline std::string jsonString(const std::string &s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    o += '"';
    return o;
}

inline bool bodyIsTrue(std::string body) {
    size_t a = body.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return false;
    size_t b = body.find_last_not_of(" \t\r\n");
    body = body.substr(a, b - a + 1);
    if (body == "true" || body == "True" || body == "TRUE") return true;
    if (body.size() >= 2 && body.front() == '"' && body.back() == '"') {
        std::string inner = body.substr(1, body.size() - 2);
        if (inner == "true" || inner == "True" || inner == "TRUE") return true;
    }
    for (size_t i = 0; i + 4 <= body.size(); i++) {
        if ((body[i] == 't' || body[i] == 'T') &&
            (i == 0 || !std::isalnum((unsigned char)body[i - 1])) &&
            (body.compare(i, 4, "true") == 0 || body.compare(i, 4, "True") == 0) &&
            (i + 4 >= body.size() || !std::isalnum((unsigned char)body[i + 4])))
            return true;
    }
    return false;
}

bool checkOnce(Platform &pf, const std::string &login, const std::string &pass, int &httpStatus, bool &netOk);

struct Guard {
    std::atomic<bool> liberado{false};
    std::atomic<bool> checking{false};
    std::atomic<bool> hasLogin{false};
    std::atomic<int> lastHttp{0};
    std::atomic<bool> lastNetOk{false};
    std::atomic<int64_t> lastCheckMs{0};
    std::mutex mu;
    std::string login;
    std::string pass;   // senha: SO na memoria (nunca vai para o disco)

    std::string currentLogin() {
        std::lock_guard<std::mutex> lk(mu);
        return login;
    }
    void setLogin(const std::string &s) {
        std::lock_guard<std::mutex> lk(mu);
        login = trimLogin(s);
        hasLogin.store(!login.empty());
    }

    std::string currentPass() {
        std::lock_guard<std::mutex> lk(mu);
        return pass;
    }
    void setPass(const std::string &s) {
        std::lock_guard<std::mutex> lk(mu);
        pass = s.size() > 64 ? s.substr(0, 64) : s;
    }

    bool passPersisted = false;   // a senha atual ja esta no disco
    // Sem resposta definitiva de "bloqueado" nao mexe: so vale com rede OK + HTTP 200 + resposta false.
    bool blockedVerdict() const {
        return !checking.load() && lastCheckMs.load() != 0 && lastNetOk.load() && lastHttp.load() == 200 && !liberado.load();
    }
    void savePassToDisk(Platform &pf);
    void clearPassOnDisk(Platform &pf);

    void loadFromDisk(Platform &pf);
    void saveToDisk(Platform &pf);
    // keepOnNetFail: se ja liberado e a rede falhar, nao derruba (nao corta video/sessao).
    void startCheck(Platform &pf, bool keepOnNetFail, std::function<void()> onDone = {});
    bool dueForRecheck(int everySec = kRecheckSec) const {
        const int64_t last = lastCheckMs.load();
        if (last == 0) return true;
        using clock = std::chrono::steady_clock;
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                clock::now().time_since_epoch())
                                .count();
        return (now - last) >= (int64_t)everySec * 1000;
    }
    bool isOpen() const { return liberado.load(); }
    bool isChecking() const { return checking.load(); }
    bool hasSavedLogin() const { return hasLogin.load(); }
};

}  // namespace loginguard
