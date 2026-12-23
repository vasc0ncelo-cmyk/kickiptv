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
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

struct Platform;

namespace loginguard {

static constexpr const char *kRpcUrl =
    "https://niwplivwwsawypqznauo.supabase.co/rest/v1/rpc/status_login";
static constexpr const char *kRpcUrlV2 =
    "https://niwplivwwsawypqznauo.supabase.co/rest/v1/rpc/status_login_v2";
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

// Resposta do servidor (status_login_v2): {"ok":true,"motivo":"ok","restam_s":123,"expira_em":"..."}
struct Verdict {
    bool ok = false;
    std::string motivo;      // ok | bloqueado | expirado | invalido | pendente | limite | tentativas | (vazio = servidor antigo)
    int64_t restamS = -1;    // segundos de acesso que faltam (-1 = sem validade / desconhecido)
    bool v2 = false;         // o servidor respondeu no formato novo
};

// Le um campo simples de um JSON plano (sem aninhamento): texto, numero ou true/false/null.
inline std::string jsonField(const std::string &j, const std::string &key) {
    const std::string k = "\"" + key + "\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return {};
    p = j.find(':', p + k.size());
    if (p == std::string::npos) return {};
    p++;
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' || j[p] == '\n' || j[p] == '\r')) p++;
    if (p >= j.size()) return {};
    if (j[p] == '"') {
        std::string o;
        for (size_t i = p + 1; i < j.size() && j[i] != '"'; i++) { if (j[i] == '\\' && i + 1 < j.size()) i++; o += j[i]; }
        return o;
    }
    size_t e = p;
    while (e < j.size() && j[e] != ',' && j[e] != '}' && j[e] != ' ' && j[e] != '\n' && j[e] != '\r') e++;
    return j.substr(p, e - p);
}

inline bool parseVerdict(const std::string &body, Verdict &v) {
    if (body.find("\"ok\"") == std::string::npos) return false;
    v.v2 = true;
    v.ok = jsonField(body, "ok") == "true";
    v.motivo = jsonField(body, "motivo");
    const std::string r = jsonField(body, "restam_s");
    v.restamS = (r.empty() || r == "null") ? -1 : (int64_t)atoll(r.c_str());
    return true;
}

inline std::string motivoText(const std::string &m) {
    if (m == "expirado") return "Acesso expirado";
    if (m == "bloqueado") return "Acesso bloqueado";
    if (m == "invalido") return "Usuario ou senha invalidos";
    if (m == "pendente") return "Acesso ainda nao ativado";
    if (m == "limite") return "Limite de aparelhos atingido";
    if (m == "tentativas") return "Muitas tentativas. Tente em alguns minutos";
    return {};
}

inline std::string validityText(int64_t restamS) {
    if (restamS < 0) return {};
    const int64_t d = restamS / 86400, h = (restamS % 86400) / 3600, m = (restamS % 3600) / 60;
    char b[64];
    if (d >= 2) snprintf(b, sizeof b, "Acesso: %lld dias", (long long)d);
    else if (d == 1) snprintf(b, sizeof b, "Acesso: 1 dia e %lldh", (long long)h);
    else if (h >= 1) snprintf(b, sizeof b, "Acesso: %lldh %lldmin", (long long)h, (long long)m);
    else snprintf(b, sizeof b, "Acesso: %lld min", (long long)m);
    return b;
}

// Ofuscacao da senha salva no disco (NAO e criptografia: so evita ler a senha abrindo o arquivo). Formato "o1:<hex>".
inline std::string obfuscatePass(const std::string &pw, const std::string &key) {
    if (pw.empty() || key.empty()) return pw;
    std::string o = "o1:";
    char b[4];
    for (size_t i = 0; i < pw.size(); i++) {
        unsigned char c = (unsigned char)pw[i] ^ (unsigned char)key[i % key.size()] ^ (unsigned char)(0x5A + i * 7);
        snprintf(b, sizeof b, "%02x", c);
        o += b;
    }
    return o;
}
inline std::string deobfuscatePass(const std::string &s, const std::string &key) {
    if (s.compare(0, 3, "o1:") != 0) return s;            // formato antigo (texto puro): continua valendo
    if (key.empty() || (s.size() - 3) % 2) return {};
    std::string o;
    for (size_t i = 3, k = 0; i + 1 < s.size(); i += 2, k++) {
        unsigned v = 0;
        if (sscanf(s.c_str() + i, "%2x", &v) != 1) return {};
        o += (char)((unsigned char)v ^ (unsigned char)key[k % key.size()] ^ (unsigned char)(0x5A + k * 7));
    }
    return o;
}

bool checkOnce(Platform &pf, const std::string &login, const std::string &pass, const std::string &device,
               int &httpStatus, bool &netOk, Verdict &verdict);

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

    // Validade / motivo do ultimo servidor v2 (so na memoria).
    std::string motivo;                    // protegido por mu
    std::string device;                    // id deste aparelho (salvo em "appdevice")
    std::atomic<int64_t> restamS{-1};
    std::atomic<int64_t> restamAtMs{0};
    std::string currentMotivo() { std::lock_guard<std::mutex> lk(mu); return motivo; }
    std::string currentDevice() { std::lock_guard<std::mutex> lk(mu); return device; }
    // segundos restantes agora (desconta o tempo desde a ultima resposta); -1 = sem validade
    int64_t restamNow() const {
        const int64_t r = restamS.load();
        if (r < 0) return -1;
        using clock = std::chrono::steady_clock;
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now().time_since_epoch()).count();
        const int64_t el = (now - restamAtMs.load()) / 1000;
        return r > el ? r - el : 0;
    }
    std::string validityNow() const { return validityText(restamNow()); }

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
