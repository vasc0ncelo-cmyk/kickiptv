// Prioridade baixa para threads de segundo plano (rede, capas, catalogo): assim elas nunca tiram CPU da thread que desenha a tela e le o controle.
// No PS4 a prioridade vai de 256 (maior) a 767 (menor); o padrao e 700. As funcoes sao "fracas": se o sistema nao as exportar, nada acontece.
#pragma once
#include <atomic>
#include <chrono>
#include <thread>
#if defined(__FreeBSD__)
extern "C" {
// nomes proprios + "asm label": nao conflitam com <orbis/libkernel.h> (toolchain pacbrew/GMCA)
__attribute__((weak)) void *kk_PthreadSelf(void) __asm__("scePthreadSelf");
__attribute__((weak)) int kk_PthreadSetprio(void *thread, int prio) __asm__("scePthreadSetprio");
}
#endif
// Prioridade de REDE: o que o usuario pede (abrir categoria, abrir video, ler o video) passa na frente do que roda em segundo plano
// (catalogo todo, capas). Antes tudo disputava a mesma fila (httpMx): a categoria escolhida esperava varios downloads do catalogo
// e o video abria com o painel ja saturado (503 / varios segundos).
inline bool &isBgThread() { static thread_local bool b = false; return b; }
inline std::atomic<int> &fgBusy() { static std::atomic<int> n{0}; return n; }      // pedidos do usuario esperando/rodando agora
inline std::atomic<int> &fgHold() { static std::atomic<int> n{0}; return n; }      // video aberto: o segundo plano fica parado
inline std::atomic<long long> &fgLastMs() { static std::atomic<long long> t{0}; return t; }
inline long long fgNowMs() { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct FgScope {                      // pedido do usuario (threads que nao sao de segundo plano)
    bool on;
    FgScope() : on(!isBgThread()) { if (on) fgBusy()++; }
    ~FgScope() { if (on) { fgLastMs() = fgNowMs(); fgBusy()--; } }
    FgScope(const FgScope &) = delete; FgScope &operator=(const FgScope &) = delete;
};
struct FgHold {                       // enquanto existir, o segundo plano nao inicia downloads (video aberto)
    FgHold() { fgHold()++; }
    ~FgHold() { fgHold()--; }
    FgHold(const FgHold &) = delete; FgHold &operator=(const FgHold &) = delete;
};
// Thread de segundo plano: espera o usuario terminar (ate ~20 s por vez; nunca fica parada para sempre).
inline std::atomic<long long> &bgWaitedMs() { static std::atomic<long long> t{0}; return t; }      // diagnostico: quanto o segundo plano esperou o usuario
inline void bgYield() {
    if (!isBgThread()) return;
    for (int i = 0; i < 1000; i++) {
        if (fgBusy().load() == 0 && fgHold().load() == 0 && fgNowMs() - fgLastMs().load() > 1200) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        bgWaitedMs() += 20;
    }
}
inline void bgPrio() {
    isBgThread() = true;
#if defined(__FreeBSD__)
    if (kk_PthreadSelf && kk_PthreadSetprio) kk_PthreadSetprio(kk_PthreadSelf(), 767);
#endif
}
