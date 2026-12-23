#include "../src/keyboard.hpp"
#include "../src/defaultlist.hpp"
#include "../src/clock.hpp"
#include <cassert>
#include <iostream>
#include <map>
#include <thread>
#include <chrono>

struct Fake : Platform {
    std::string played, asked;
    std::map<std::string, std::string> store;
    std::string lastUrl;
    std::map<std::string, std::string> files;   // arquivos "locais" (listas por FTP)
    std::string readLocalFile(const std::string &p, size_t) override { auto it = files.find(p); return it == files.end() ? "" : it->second; }
    bool localFileExists(const std::string &p) override { return files.count(p) > 0; }
    bool httpGet(const std::string &url, std::string &b) override {
        lastUrl = url;
        if (url.find("kick.com") != std::string::npos) { b = "{\"playback_url\":\"https:\\/\\/k\\/a.m3u8\",\"livestream\":{\"id\":1}}"; return true; }
        b = "#EXTM3U\n#EXTINF:-1 group-title=\"A\",Canal 1\nhttp://h/1\n"
            "#EXTINF:-1 group-title=\"Filmes\",Filme 1\nhttp://h/movie/2\n"
            "#EXTINF:-1 group-title=\"Series\",Dark S02E01\nhttp://h/series/3\n"
            "#EXTINF:-1 group-title=\"Series\",Dark S01E02\nhttp://h/series/4\n"
            "#EXTINF:-1 group-title=\"Series\",Dark S01E01\nhttp://h/series/5\n";
        return true;
    }
    int apiPosts = 0;
    bool httpApi(const char *m, const std::string &url, const std::string &auth, const std::string &, std::string &out, int &st) override {
        st = 200;
        if (std::string(m) == "POST") { apiPosts++; out = "{\"access_token\":\"T\",\"expires_in\":3600}"; return true; }
        assert(auth == "Bearer T" && url.find("livestreams") != std::string::npos);
        out = "{\"data\":[{\"slug\":\"pequeno\",\"stream_title\":\"t1\",\"viewer_count\":5,\"category\":{\"name\":\"Just Chatting\"}},{\"slug\":\"grande\",\"thumbnail\":\"https:\\/\\/i\\/g.webp\",\"viewer_count\":900,\"category\":{\"name\":\"GTA V\"}}]}";
        return true;
    }
    void play(const std::string &u, const std::string &) override { played = u; }
    void requestText(const std::string &p) override { asked = p; }
    std::string lastPost;
    std::string v2Out;        // vazio = servidor antigo (v2 responde 404)
    std::string lastPostV2;
    bool httpJsonPost(const std::string &url, const std::string &, const std::string &body,
                      std::string &out, int &st, int) override {
        if (url.find("status_login_v2") != std::string::npos) {
            lastPostV2 = body;
            if (v2Out.empty()) { st = 404; out = "{}"; return true; }
            st = 200; out = v2Out; return true;
        }
        lastPost = body; st = 200; out = "true"; return true;
    }

    std::string loadSetting(const std::string &k) override { return store[k]; }
    void saveSetting(const std::string &k, const std::string &v) override { store[k] = v; }
};
struct Rec : Renderer {
    std::vector<std::string> texts;
    int width() const override { return 1920; }
    int height() const override { return 1080; }
    void fillRect(int, int, int, int, unsigned) override {}
    void drawText(int, int, const std::string &t, unsigned, int) override { texts.push_back(t); }
    bool has(const std::string &s) { for (auto &t : texts) if (t == s) return true; return false; }
};

int main() {
    {   // versao nova: listas antigas somem 1 vez e fica so a lista do app
        Fake f; f.store["m3u"] = "http://velha.com/a.m3u"; f.store["m3ulists"] = "http://velha.com/a.m3u\nhttp://velha2.com/b.m3u\n"; f.store["m3useed"] = "1";
        App a(f); UI u(a); u.loadSaved();
        const auto d = defaultListUrls();
        assert(u.m3uLists.size() == 1 && u.m3uLists[0] == d.front() && u.m3uUrl == d.front() && f.store["listmig"] == "2");
        u.addSavedList("http://nova.com/c.m3u");                       // depois da migracao o usuario pode adicionar de novo e nao e apagado
        UI u2(a); u2.loadSaved(); assert(u2.m3uLists.size() == 2);
    }

    {   // login v2: motivo, validade, ofuscacao da senha
        using namespace loginguard;
        Verdict v;
        assert(parseVerdict("{\"ok\":true,\"motivo\":\"ok\",\"restam_s\":90000,\"expira_em\":\"x\"}", v) && v.ok && v.motivo == "ok" && v.restamS == 90000);
        assert(parseVerdict("{\"ok\":false,\"motivo\":\"expirado\",\"restam_s\":null}", v) && !v.ok && v.motivo == "expirado" && v.restamS == -1);
        assert(!parseVerdict("true", v));
        assert(validityText(90000) == "Acesso: 1 dia e 1h" && validityText(5 * 86400) == "Acesso: 5 dias" && validityText(3000) == "Acesso: 50 min" && validityText(-1).empty());
        const std::string o = obfuscatePass("segredo", "abcdef0123456789");
        assert(o.compare(0, 3, "o1:") == 0 && o.find("segredo") == std::string::npos && deobfuscatePass(o, "abcdef0123456789") == "segredo");
        assert(deobfuscatePass("textoPuro", "k") == "textoPuro");
        Fake f; f.store["applogin"] = "ana"; f.v2Out = "{\"ok\":false,\"motivo\":\"limite\",\"restam_s\":null}";
        App a(f); a.loginG.loadFromDisk(f);
        assert(a.loginG.currentDevice().size() == 20 && f.store["appdevice"] == a.loginG.currentDevice());
        a.loginG.setPass("pw");
        a.loginG.startCheck(f, false, {});
        for (int i = 0; i < 300 && (a.loginG.isChecking() || a.loginG.lastCheckMs.load() == 0); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(!a.loginG.isOpen() && a.loginG.currentMotivo() == "limite" && a.loginG.blockedVerdict());
        assert(f.lastPostV2.find("\"d\":\"" + a.loginG.currentDevice() + "\"") != std::string::npos);
        f.v2Out = "{\"ok\":true,\"motivo\":\"ok\",\"restam_s\":7200}";
        a.loginG.startCheck(f, false, {});
        for (int i = 0; i < 300 && (a.loginG.isChecking() || !a.loginG.isOpen()); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(a.loginG.isOpen() && a.loginG.restamNow() > 7000 && a.loginG.validityNow().compare(0, 10, "Acesso: 1h") * a.loginG.validityNow().compare(0, 10, "Acesso: 2h") == 0);
        a.loginG.savePassToDisk(f);
        assert(f.store["appsenha"].compare(0, 3, "o1:") == 0 && f.store["appsenha"].find("pw") == std::string::npos);
        App b(f); b.loginG.loadFromDisk(f); assert(b.loginG.currentPass() == "pw");
    }

    {   // tela de login: usuario salvo, senha so na memoria, Entrar verifica
        Fake f; App a(f); UI ui(a);
        assert(!ui.loginUnlocked());
        ui.handle(Input::Confirm); assert(ui.textKind == 4 && ui.screen == Screen::Login);
        ui.onText("joao");
        assert(f.store["applogin"] == "joao" && !a.loginG.isOpen() && !a.loginG.isChecking() && ui.loginFocus == 1);
        ui.handle(Input::Confirm); assert(ui.textKind == 5);
        ui.onText("segredo");
        assert(ui.loginPass == "segredo" && ui.loginFocus == 3);
        for (auto &kv : f.store) assert(kv.second.find("segredo") == std::string::npos);      // a senha nunca vai para o disco
        ui.handle(Input::Up); assert(ui.loginFocus == 1);
        ui.handle(Input::Right); assert(ui.loginFocus == 2);
        ui.handle(Input::Confirm); assert(ui.loginShow);                                       // olho
        ui.handle(Input::Extra); assert(!ui.loginShow);
        ui.handle(Input::Down); assert(ui.loginFocus == 3);
        ui.handle(Input::Confirm);
        for (int i = 0; i < 300 && (a.loginG.isChecking() || !a.loginG.isOpen()); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(a.loginG.isOpen());
        assert(f.lastPost == "{\"p\":\"joao\",\"s\":\"segredo\"}");              // usuario e senha no POST
        for (auto &kv : f.store) assert(kv.second.find("segredo") == std::string::npos && kv.first != "liberado");
        a.loginG.savePassToDisk(f); assert(f.store["appsenha"] == "segredo" && a.loginG.passPersisted);   // login liberado: lembra
        { Fake fl; fl.store["applogin"] = "joao"; fl.store["appsenha"] = "segredo"; App al(fl); al.loginG.loadFromDisk(fl);
          assert(al.loginG.currentPass() == "segredo" && al.loginG.passPersisted); }
        a.loginG.clearPassOnDisk(f); assert(f.store["appsenha"].empty() && a.loginG.currentPass().empty() && !a.loginG.passPersisted);   // bloqueado: esquece
        Fake f2; App a2(f2); UI u2(a2);
        a2.loginG.setLogin("joao");
        u2.loginFocus = 3; u2.handle(Input::Confirm);                                          // sem senha: nao verifica
        assert(!a2.loginG.isChecking() && u2.loginFocus == 1 && a2.lastStatus == "Digite a senha");
        Rec rr; u2.screen = Screen::Login; u2.render(rr);
    }

    auto unlockLogin = [](App &a) { a.loginG.setLogin("teste"); a.loginG.liberado.store(true); };
    Fake f; App a(f); unlockLogin(a); UI ui(a);
    unlockLogin(a);
    // --- relogio: 11 Out 2026 23:47 (UTC-3) ---
    { std::string t, d; clockStrings(1791773220LL, t, d); assert(t == "23:47" && d == "11 Out 2026"); }
    // --- Home: abre direto nos atalhos, FILMES selecionado (o 1o atalho e APOIAR; a Kick abre pelo banner) ---
    assert(ui.screen == Screen::Home && ui.homeRow == 1 && ui.homeCol == 1);
    { Rec r; ui.render(r); assert(ui.hero.empty() && !ui.listLocked()); }       // o texto do Inicio e proporcional (sem drawText): checa o estado
    // --- Lista M3U: pede o teclado, baixa e guarda ---
    ui.handle(Input::Down); assert(ui.homeRow == 2);
    ui.handle(Input::Confirm); assert(ui.screen == Screen::Source);                      // o botao abre a tela Fontes
    { Rec r; ui.render(r); }                                                             // desenha sem quebrar
    ui.handle(Input::Down); ui.handle(Input::Confirm);                                   // "+ Adicionar lista IPTV"
    assert(f.asked == "Endereço da lista M3U" && ui.textKind == 2 && ui.addingList && ui.textInitial().empty());
    ui.onText("servidor.com/lista.m3u");
    assert(f.lastUrl == "http://servidor.com/lista.m3u" && f.store["m3u"] == "http://servidor.com/lista.m3u");
    assert(f.store["m3ulists"] == "http://servidor.com/lista.m3u\n" && ui.m3uLists.size() == 1);
    assert(a.list.channels.size() == 1 && a.list.movies.size() == 1);
    ui.handle(Input::Up); ui.handle(Input::Up);                                          // de volta a "Fonte"
    ui.handle(Input::Right); assert(ui.screen == Screen::Source);   // esquerda/direita nao trocam a fonte
    ui.handle(Input::Left); assert(ui.screen == Screen::Source);
    { Rec r; ui.render(r); }
    ui.handle(Input::Back); assert(ui.screen == Screen::Home);
    // reabrir o app: carrega a lista guardada
    { Fake f2; f2.store = f.store; App a2(f2); unlockLogin(a2); UI u2(a2); u2.loadSaved(); u2.loadSaved(); assert(u2.hasSavedList()); }          // (loadSavedList agora so usa cache do painel Xtream e atualiza em segundo plano: sem thread solta no teste)
    // --- Canais ---
    ui.handle(Input::Up); ui.handle(Input::Right); ui.handle(Input::Right); ui.handle(Input::Right);   // CANAIS
    ui.handle(Input::Confirm); assert(ui.screen == Screen::List && ui.tab == Tab::Channels && !ui.inItems);
    { Rec r; ui.render(r); assert(r.has("CANAIS") && r.has("A")); }                      // barra de categorias mostra o grupo "A"
    ui.handle(Input::Confirm); assert(ui.inItems && f.played.empty());                   // 1o X abre a categoria
    ui.handle(Input::Confirm); assert(f.played == "http://h/1");                         // 2o X toca
    ui.handle(Input::Back); assert(ui.screen == Screen::List && !ui.inItems);            // O volta para as categorias
    ui.handle(Input::Back); assert(ui.screen == Screen::Home);
    // --- Filmes ---
    ui.handle(Input::Left); ui.handle(Input::Left); ui.handle(Input::Confirm); assert(ui.tab == Tab::Movies);
    ui.handle(Input::Right); assert(ui.inItems);                                         // seta direita tambem entra na categoria
    ui.handle(Input::Left); assert(!ui.inItems); ui.handle(Input::Right);
    f.played.clear(); ui.handle(Input::Confirm); assert(ui.screen == Screen::Detail && f.played.empty());   // abre a pagina de detalhes
    ui.handle(Input::Confirm); assert(f.played == "http://h/movie/2");                     // X na pagina toca
    ui.handle(Input::Back); assert(ui.screen == Screen::List);
    // --- Series: serie -> temporada 1 -> ep 1 (ordenado) ---
    ui.handle(Input::NextTab); assert(ui.tab == Tab::Series && !ui.inItems);
    ui.handle(Input::Confirm);          // abre a categoria "Series"
    ui.handle(Input::Confirm);          // Dark
    assert(ui.screen == Screen::Detail && ui.detailSeasons.size() == 2);                  // pagina de detalhes da serie
    ui.handle(Input::Confirm); assert(f.played == "http://h/series/5");                  // foco no 1o episodio (ordenado)
    ui.handle(Input::Back); assert(ui.screen == Screen::List && ui.inItems);
    ui.handle(Input::Back); assert(!ui.inItems && ui.screen == Screen::List);              // series -> categorias
    // --- Kick TV ---
    ui.handle(Input::NextTab); assert(ui.tab == Tab::Channels);
    ui.handle(Input::NextTab); assert(ui.tab == Tab::Movies);                          // L1/R1 nao passa mais pela Kick
    ui.handle(Input::PrevTab); assert(ui.tab == Tab::Channels);
    ui.handle(Input::Back); assert(ui.screen == Screen::Home);                      // a Kick TV abre pelo atalho KICK TV
    a.kickClient.setCredentials("", "");                  // o app real ja leva chaves: aqui simula sem elas
    ui.homeRow = 1; ui.homeCol = 0;
    ui.handle(Input::Confirm); assert(ui.tab == Tab::Kick && ui.screen == Screen::Kick);
    // --- Tela Kick em grade: sem chave da API abre em "Seguindo" (vazio) e avisa; digitar @ continua funcionando ---
    {
        a.kickClient.setCredentials("", "");
        ui.handle(Input::Back); ui.homeRow = 1; ui.homeCol = 0; ui.handle(Input::Confirm);
        assert(ui.screen == Screen::Kick && ui.kickView == 2 && ui.kickList.empty() && ui.kickInChips);
        { Rec r; ui.render(r); assert(r.has("Você ainda não segue ninguém") && r.has("Ao vivo") && r.has("@ Digitar canal")); }
        ui.handle(Input::Right); ui.handle(Input::Right); assert(ui.kickChip == 3);
        ui.handle(Input::Confirm); assert(f.asked == "@ do streamer" && ui.textKind == 1);
        ui.onText("@Streamer"); assert(f.played == "https://k/a.m3u8" && a.lastStatus == "Assistindo @streamer" && f.store["kick"] == "streamer");
        assert(f.store["kickhist"] == "streamer\n");
        // sem favoritos, abre no historico (so o canal digitado) e a grade mostra o cartao
        ui.handle(Input::Back); assert(ui.screen == Screen::Home);
        ui.homeRow = 1; ui.homeCol = 0; ui.handle(Input::Confirm);
        assert(ui.kickView == 3 && ui.kickList.size() == 1 && !ui.kickInChips);
        { Rec r; ui.render(r); assert(r.has("@streamer") && r.has("OFFLINE") == false); }      // o fake responde "ao vivo"
        f.played.clear(); ui.handle(Input::Confirm); assert(f.played == "https://k/a.m3u8");
        // com a chave: "Ao vivo" baixa a lista oficial (maior audiencia primeiro) e pede as miniaturas 16:9
        std::vector<std::string> wantFront;
        ui.coverBatch = [&](const std::vector<std::string> &fr, const std::vector<std::string> &) { wantFront = fr; };
        a.kickClient.setCredentials("id", "sec");
        ui.handle(Input::Up); assert(ui.kickInChips);
        ui.handle(Input::Left); ui.handle(Input::Left); assert(ui.kickChip == 0);
        ui.handle(Input::Confirm);
        assert(ui.kickView == 1 && ui.kickList.size() == 2 && ui.kickList[0].slug == "grande" && f.apiPosts == 1 && !ui.kickInChips);
        { Rec r; ui.render(r); assert(r.has("@grande") && r.has("900") && r.has("Just Chatting") && r.has("GTA V")); }
        assert(wantFront.size() == 2 && wantFront[0] == "https://i/g.webp#336x189" && wantFront[1].empty());
        ui.handle(Input::Fav); assert(ui.kickFavs.size() == 1 && ui.kickFavs[0] == "grande" && f.store["kickfav"] == "grande\n");
        { Rec r; ui.render(r); assert(r.has("FAV")); }
        ui.handle(Input::Fav); assert(ui.kickFavs.empty());
        ui.handle(Input::Fav);
        ui.handle(Input::Right); assert(ui.kickSel == 1);
        ui.handle(Input::Right); assert(ui.kickSel == 1);                                       // acabou a linha
        ui.handle(Input::Left); ui.handle(Input::Left); assert(ui.kickSel == 0);
        ui.handle(Input::Right); f.played.clear(); ui.handle(Input::Confirm);
        assert(f.played == "https://k/a.m3u8" && ui.kickLast == "pequeno" && ui.kickHist[0] == "pequeno" && ui.kickHist[1] == "streamer");
        // voltar e abrir de novo reaproveita a lista recem baixada (sem novo pedido a Kick)
        ui.handle(Input::Back); assert(ui.screen == Screen::Home);
        ui.homeRow = 1; ui.homeCol = 0; ui.handle(Input::Confirm);
        assert(ui.kickView == 1 && f.apiPosts == 1 && !ui.kickInChips);
        // favoritos guardados voltam depois de reabrir o app; "Seguindo" consulta quem esta ao vivo
        UI ui2(a); ui2.loadSaved(); assert(ui2.kickFavs.size() == 1 && ui2.kickFavs[0] == "grande" && ui2.kickHist.size() == 2);
        ui.handle(Input::Up); ui.handle(Input::Right); ui.handle(Input::Confirm);
        assert(ui.kickView == 2 && ui.kickList.size() == 1 && ui.kickList[0].live);
        // grade maior que a tela: rolagem por linhas
        ui.kickList.clear();
        for (int i = 0; i < 23; i++) { kickapi::Live l; l.slug = "c" + std::to_string(i); l.viewers = 100 - i; ui.kickList.push_back(l); }
        ui.kickInChips = false; ui.kickSel = 0; ui.kickRowScroll = 0;
        ui.handle(Input::Down); ui.handle(Input::Down); assert(ui.kickSel == 10 && ui.kickRowScroll == 1);
        ui.handle(Input::Down); ui.handle(Input::Down); assert(ui.kickSel == 20 && ui.kickRowScroll == 3);
        ui.handle(Input::Down); assert(ui.kickSel == 20);
        ui.handle(Input::Right); ui.handle(Input::Right); assert(ui.kickSel == 22);               // ultima linha tem 3 cartoes
        ui.handle(Input::Right); assert(ui.kickSel == 22);
        { Rec r; ui.render(r); assert(r.has("@c22") && r.has("@c15") && !r.has("@c0")); }
        ui.handle(Input::Back); assert(ui.screen == Screen::Home);
    }
    // --- Remover lista: campo vazio ---
    ui.handle(Input::Back); ui.homeRow = 2; ui.handle(Input::Confirm); assert(ui.screen == Screen::Source);
    ui.handle(Input::Fav);                                                               // □ na lista ativa (1a linha) remove
    assert(a.list.channels.empty() && f.store["m3u"].empty() && ui.m3uLists.empty() && f.store["m3ulists"].empty());
    ui.handle(Input::Back);
    // --- Lista FIXA (padrao do app): sem "adicionar lista", so o botao ATUALIZAR ---
    {
        Fake fl; fl.store["m3u"] = "http://outra-lista.com/x.m3u";            // lista que uma versao antiga deixou guardada
        App al(fl); unlockLogin(al); UI ul(al);
        ul.defaultUrl = "http://painel.com/lista.m3u?x=1";
        ul.loadSaved();
        assert(ul.listLocked() && ul.hasSavedList() && ul.m3uUrl == "http://painel.com/lista.m3u?x=1");     // vale a padrao, nao a guardada
        { Rec r; ul.render(r); assert(ul.listLocked()); }
        ul.handle(Input::Down); assert(ul.homeRow == 2);
        ul.handle(Input::Confirm); assert(ul.screen == Screen::Source);
        ul.handle(Input::Down); ul.handle(Input::Confirm);                                               // "Lista do app (fixa)": atualizar
        assert(fl.asked.empty() && ul.textKind == 0 && ul.reloadRequested);                              // NAO abre teclado: ninguem digita outra lista
        // a plataforma atende o pedido (mesmo caminho do download manual): baixa a lista de novo
        ul.reloadRequested = false; ul.textKind = 2; ul.onText(ul.m3uUrl);
        assert(fl.lastUrl == "http://painel.com/lista.m3u?x=1" && al.list.channels.size() == 1 && al.list.movies.size() == 1);
        assert(fl.store["m3u"] == "http://painel.com/lista.m3u?x=1");
        // reabrir o app: continua na lista padrao
        { Fake f2; f2.store = fl.store; f2.store["m3u"] = "http://outra-lista.com/y.m3u"; App a2(f2); unlockLogin(a2); UI u2(a2); u2.loadSaved(); u2.defaultUrl = ul.defaultUrl; u2.loadSaved(); assert(u2.m3uUrl == ul.defaultUrl); }
        // lista ainda nao carregou (sem rede): as telas avisam e mandam usar ATUALIZAR
        { Fake f3; App a3(f3); unlockLogin(a3); UI u3(a3); u3.defaultUrl = "http://painel.com/x"; u3.loadSaved();
          u3.screen = Screen::List; u3.tab = Tab::Movies; Rec r; u3.render(r);
          assert(r.has("A lista ainda não carregou")); }
        // sem nenhuma lista configurada: nao pede atualizacao
        { Fake f4; App a4(f4); unlockLogin(a4); UI u4(a4); u4.defaultUrl = ""; u4.homeRow = 2; u4.handle(Input::Confirm); u4.handle(Input::Down); u4.handle(Input::Confirm); assert(!u4.reloadRequested && u4.textKind == 2 && u4.screen == Screen::Source); }   // (so builds de teste, sem lista padrao)
        { Fake f5; App a5(f5); unlockLogin(a5); UI u5(a5); u5.defaultUrl = "x"; u5.m3uUrl.clear(); u5.homeRow = 2; u5.handle(Input::Confirm); u5.handle(Input::Down); u5.handle(Input::Confirm); assert(!u5.reloadRequested && a5.lastStatus.find("Nenhuma lista") == 0); }
    }
    // --- a lista padrao do app existe e e um endereco http(s) ---
    { std::string u = defaultListUrl(); assert(u.compare(0, 7, "http://") == 0 || u.compare(0, 8, "https://") == 0); }
    // --- Teclado ---
    { Keyboard k; k.open("", true); assert(k.keyAt(0, 1) == "q");
      k.cx = 0; k.cy = 4; k.press(); assert(k.shift && k.keyAt(0, 1) == "Q");
      k.cx = 0; k.cy = 1; k.press(); assert(k.text == "Q");
      k.insert("https://"); assert(k.text == "Qhttps://"); k.backspace(); k.clear(); assert(k.text.empty());
      k.open("", false); assert(k.maxLen >= 40); }
    // --- itemCount/itemLabel (sem copiar a lista toda) == labels() em todas as abas e niveis ---
    {
        Fake f3; App a3(f3); unlockLogin(a3); UI u3(a3); u3.setM3U("http://x/l.m3u");
        for (Tab t : {Tab::Kick, Tab::Channels, Tab::Movies, Tab::Series}) {
            u3.tab = t; u3.level = 0;
            auto v = u3.labels(); assert((int)v.size() == u3.itemCount());
            for (int i = 0; i < u3.itemCount(); i++) assert(u3.itemLabel(i) == v[i]);
        }
        u3.tab = Tab::Series; u3.level = 1; u3.curSeries = "Dark"; assert(u3.itemCount() == 2 && u3.itemLabel(0) == "Temporada 1");
        u3.level = 2; u3.curSeason = 1; assert(u3.itemCount() == 2 && u3.itemLabel(0) == "Ep 1 - Dark S01E01");
        assert(u3.itemLabel(99).empty() && u3.itemLabel(-1).empty());
    }
    // --- varias categorias por aba: cada uma mostra so os seus itens; trocar de categoria zera o cursor ---
    {
        struct F5 : Fake { bool httpGet(const std::string &, std::string &b) override {
            b = "#EXTM3U\n#EXTINF:-1 group-title=\"FILMES | Comédia\",Gente Grande\nhttp://h/movie/1.mp4\n"
                "#EXTINF:-1 group-title=\"FILMES | Ação\",Duro de Matar\nhttp://h/movie/2.mp4\n"
                "#EXTINF:-1 group-title=\"FILMES | Comédia\",Superbad\nhttp://h/movie/3.mp4\n"
                "#EXTINF:-1 group-title=\"CANAIS | Esportes\",ESPN\nhttp://h/live/4.ts\n"
                "#EXTINF:-1 group-title=\"CANAIS | Abertos\",Globo\nhttp://h/live/5.ts\n"
                "#EXTINF:-1 group-title=\"SÉRIES | Netflix\",Dark S01E01\nhttp://h/series/6.mp4\n"
                "#EXTINF:-1 group-title=\"SÉRIES | Netflix\",Dark S01E02\nhttp://h/series/7.mp4\n"
                "#EXTINF:-1 group-title=\"SÉRIES | Disney\",Andor S01E01\nhttp://h/series/8.mp4\n"
                "#EXTINF:-1 group-title=\"Todos\",Sem Url Pista\nhttp://h/movie/9.mp4\n";
            return true; } };
        F5 f5; App a5(f5); unlockLogin(a5); UI u5(a5); u5.setM3U("http://x/l.m3u");
        u5.screen = Screen::List; u5.tab = Tab::Movies;
        assert(u5.catCount() == 4 && u5.catLabel(0) == "Todos");  // Todos + categorias A-Z
        assert(u5.catLabel(0) == "Todos" && u5.catSize(0) >= 2 && u5.itemCount() == (int)u5.catSize(0));
        u5.handle(Input::Right); u5.handle(Input::Right); assert(u5.cursor[2] == 1);   // grade: direita anda 1 poster
        u5.handle(Input::Left); u5.handle(Input::Left); u5.handle(Input::Down);       // 1a coluna: esquerda volta as categorias                                   // categoria "Ação"
        assert(u5.catCur[2] >= 1 && u5.cursor[2] == 0);
        u5.handle(Input::Confirm); f5.played.clear(); u5.handle(Input::Confirm); u5.handle(Input::Confirm); assert(f5.played == "http://h/movie/2.mp4");
        u5.handle(Input::Back);
        { Rec r; u5.render(r); assert(r.has("FILMES") && r.has("Ação") && r.has("Comédia") && r.has("Duro de Matar") && !r.has("Superbad")); }
        u5.tab = Tab::Channels; u5.inItems = false;
        assert(u5.catCount() >= 2 && u5.catLabel(0) == "Todos");
        u5.handle(Input::Down); assert(u5.itemCount() >= 1);
        u5.tab = Tab::Series; u5.inItems = false; u5.level = 0;
        assert(u5.catCount() >= 2 && u5.catLabel(0) == "Todos");
        assert(u5.itemCount() >= 1);
        u5.handle(Input::Down); assert(u5.itemCount() >= 1);
        for (Tab t : {Tab::Channels, Tab::Movies, Tab::Series}) { u5.tab = t; Rec r; u5.render(r); }   // renderiza sem quebrar
    }
    // --- lista grande: navegar nao pode depender do tamanho da lista ---
    {
        Fake f4; App a4(f4); unlockLogin(a4); UI u4(a4);
        { std::string m = "#EXTM3U\n"; for (int i = 0; i < 50000; i++) m += "#EXTINF:-1 group-title=\"Canais | Todos\",Canal " + std::to_string(i) + "\nhttp://h/live/" + std::to_string(i) + ".ts\n";
          a4.list = buildPlaylist(m); }
        u4.tab = Tab::Channels; u4.screen = Screen::List; u4.inItems = true;
        u4.handle(Input::PageDown); assert(u4.cursor[1] == UI::kCols * UI::kGridRows);
        for (int i = 0; i < 5000; i++) u4.handle(Input::Down);                       // grade: cada Down pula uma linha de 8 posters
        assert(u4.cursor[1] == UI::kCols * UI::kGridRows + 5000 * UI::kCols);
        assert(u4.scroll[1] == u4.cursor[1] / UI::kCols - UI::kGridRows + 1);
        Rec r; u4.render(r); assert(r.texts.size() > 5);  // renderiza lista grande sem quebrar
        // grade: Esquerda/Direita/Cima nas bordas nao saem da lista
        u4.cursor[1] = 0; u4.scroll[1] = 0;
        u4.handle(Input::Up); assert(u4.cursor[1] == 0);
        u4.handle(Input::Right); assert(u4.cursor[1] == 1);
        for (int i = 0; i < 20; i++) u4.handle(Input::Right);
        assert(u4.cursor[1] == UI::kCols - 1);                                       // para no fim da linha
    }
    // --- capas: a tela pede as da pagina visivel primeiro e as proximas depois ---
    {
        Fake fc; App ac(fc); unlockLogin(ac); UI uc(ac);
        std::string m = "#EXTM3U\n";
        for (int i = 0; i < 100; i++) m += "#EXTINF:-1 tvg-logo=\"http://img/" + std::to_string(i) + ".jpg\" group-title=\"FILMES | Todos\",Filme " + std::to_string(i) + "\nhttp://h/m/" + std::to_string(i) + ".mp4\n";
        ac.list = buildPlaylist(m);
        std::vector<std::string> front, back; int calls = 0;
        uc.coverBatch = [&](const std::vector<std::string> &f, const std::vector<std::string> &b) { front = f; back = b; calls++; };
        std::vector<std::string> bgAll; int bgCalls = 0;
        uc.coverBackground = [&](std::vector<std::string> v) { bgAll = std::move(v); bgCalls++; };
        uc.screen = Screen::List; uc.tab = Tab::Movies;
        { Rec r; uc.render(r); }
        assert(bgCalls >= 1 && !bgAll.empty());
        { Rec r; uc.render(r); } assert(bgCalls == 1);                                                                     // so manda de novo se a lista mudar
        assert(calls >= 1 && !front.empty());
        assert(!back.empty() || !front.empty());
        { Rec r; uc.render(r); } assert(calls == 1);                                  // nada mudou: nao repete o pedido
        uc.inItems = true; uc.handle(Input::PageDown); uc.handle(Input::PageDown); { Rec r; uc.render(r); }
        assert(calls >= 2 && !front[0].empty());
    }
    // --- lista enorme: o baixador de capas em segundo plano recebe so as primeiras (nao copia centenas de milhares de enderecos) ---
    {
        Fake fb; App ab(fb); unlockLogin(ab); UI ub(ab);
        std::string m = "#EXTM3U\n";
        for (int i = 0; i < 30000; i++) m += "#EXTINF:-1 tvg-logo=\"http://img/m" + std::to_string(i) + ".jpg\" group-title=\"FILMES | Todos\",Filme " + std::to_string(i) + "\nhttp://h/m/" + std::to_string(i) + ".mp4\n";
        for (int i = 0; i < 30000; i++) m += "#EXTINF:-1 tvg-logo=\"http://img/c" + std::to_string(i) + ".jpg\" group-title=\"Abertos\",Canal " + std::to_string(i) + "\nhttp://h/live/" + std::to_string(i) + ".ts\n";
        ab.list = buildPlaylist(m);
        std::vector<std::string> bg; int bgCalls = 0;
        ub.coverBackground = [&](std::vector<std::string> v) { bg = std::move(v); bgCalls++; };
        ub.screen = Screen::List; ub.tab = Tab::Movies;
        { Rec r; ub.render(r); }
        assert(bgCalls == 1 && bg.size() <= 3 * 14 * UI::kCols * UI::kGridRows && bg.size() >= 2 * UI::kCols * UI::kGridRows);   // so a 1a tela de cada categoria, nunca a lista toda
        assert(!bg.empty() && !bg[0].empty());
    }
    // --- TRIANGULO: lupa — busca ---
    {
        Fake fb2; App ab2(fb2); unlockLogin(ab2); UI ub2(ab2);
        std::string m = "#EXTM3U\n";
        for (int i = 0; i < 10; i++) m += "#EXTINF:-1 tvg-logo=\"http://img/f" + std::to_string(i) + ".jpg\" group-title=\"FILMES\",Filme " + std::to_string(i) + "\nhttp://h/m/" + std::to_string(i) + ".mp4\n";
        m += "#EXTINF:-1 tvg-logo=\"http://img/fx.jpg\" group-title=\"FILMES\",Matrix Reloaded\nhttp://h/m/matrix.mp4\n";
        ab2.list = buildPlaylist(m);
        ub2.screen = Screen::List; ub2.tab = Tab::Movies;
        ub2.handle(Input::Extra);
        assert(ub2.textKind == 3 && fb2.asked.find("Buscar") == 0);
        ub2.onText("Matrix");
        assert(ub2.searching() && ub2.itemCount() == 1);
        ub2.handle(Input::Confirm); assert(ub2.screen == Screen::Detail);      // abre os detalhes
        ub2.handle(Input::Confirm);
        assert(fb2.played == "http://h/m/matrix.mp4");
        ub2.handle(Input::Back); assert(ub2.screen == Screen::List);
        ub2.handle(Input::Back);
        assert(!ub2.searching());
    }
    // --- busca a partir do Inicio (lupa), troca de aba e resultado que continua ao voltar de um detalhe ---
    {
        Fake fb3; App ab3(fb3); unlockLogin(ab3); UI ub3(ab3);
        std::string m = "#EXTM3U\n#EXTINF:-1 group-title=\"A\",Canal Dark TV\nhttp://h/live/1.ts\n"
                        "#EXTINF:-1 group-title=\"F\",Dark Filme\nhttp://h/movie/2.mp4\n"
                        "#EXTINF:-1 group-title=\"S\",Dark S01E01\nhttp://h/series/3.mp4\n"
                        "#EXTINF:-1 group-title=\"S\",Dark S01E02\nhttp://h/series/4.mp4\n"
                        "#EXTINF:-1 group-title=\"S\",Dark Matter S01E01\nhttp://h/series/5.mp4\n";
        ab3.list = buildPlaylist(m);
        ub3.screen = Screen::Home;
        ub3.handle(Input::Extra); assert(ub3.textKind == 3);                  // a busca abre do Inicio
        ub3.onText("dark");
        assert(ub3.screen == Screen::List && ub3.searching());
        assert(ab3.lastStatus.find("Filmes 1") != std::string::npos && ab3.lastStatus.find("Séries 2") != std::string::npos && ab3.lastStatus.find("Canais 1") != std::string::npos);
        assert(ub3.tab == Tab::Series && ub3.itemCount() == 2);               // foi para a aba com mais resultados
        ub3.handle(Input::Confirm); assert(ub3.screen == Screen::Detail);     // abre a serie
        ub3.handle(Input::Back);
        assert(ub3.screen == Screen::List && ub3.searching() && ub3.itemCount() == 2);   // o resultado continua ali
        ub3.handle(Input::NextTab); assert(ub3.tab == Tab::Channels && ub3.searching() && ub3.itemCount() == 1);   // L1/R1 troca de aba mantendo a busca
        ub3.handle(Input::PrevTab); ub3.handle(Input::PrevTab); assert(ub3.tab == Tab::Movies && ub3.itemCount() == 1);
        ub3.handle(Input::Back); assert(!ub3.searching());                    // O limpa a busca
    }
    // --- animacao (sem sons) ---
    {
        Fake f2; App a2(f2); unlockLogin(a2); UI u2(a2); u2.loadSaved();
        assert(u2.tick(10.0) && u2.fadeAt == 10.0);
        u2.tick(10.1); assert(u2.fadeAt == 10.0);                    // mesma tela: nao reinicia
        u2.handle(Input::Right); u2.screen = Screen::List; u2.tick(11.0); assert(u2.fadeAt == 11.0);   // tela mudou: reinicia a transicao
        for (double t = 0; t < 3; t += 0.05) { u2.tick(t); float p = u2.pulse(); assert(p >= 0.55f && p <= 1.01f); }
        u2.screen = Screen::Help; assert(!u2.wantsFrames());          // tela de texto fica parada
        // valores suavizados chegam ao alvo
        Fake f3; App a3(f3); unlockLogin(a3); UI u3(a3);
        u3.tick(1.0); assert(u3.sm(1, 0.f) == 0.f);
        for (double t = 1.03; t < 2.0; t += 0.033) { u3.tick(t); u3.sm(1, 1.f); }
        assert(u3.sm(1, 1.f) > 0.99f);
    }
    // --- uiFit: corta com "..." sem estourar a largura e sem quebrar UTF-8 ---
    {
        Rec r; std::string longo(200, 'a');
        std::string o = uiFit(r, longo, 28, 500); assert(r.textWidth(o, 28) <= 500 && o.size() > 10 && o.compare(o.size() - 3, 3, "...") == 0);
        std::string u = uiFit(r, "çãõéíú çãõéíú çãõéíú çãõéíú çãõéíú", 28, 200);
        assert(r.textWidth(u, 28) <= 200);
        for (size_t i = 0; i < u.size();) { unsigned char c = u[i]; size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4; assert(i + n <= u.size()); i += n; }
        assert(uiFit(r, "curto", 28, 500) == "curto");
    }
    // --- Apoiar o app: cartao ao lado de COMANDOS E AJUDA (linha de baixo); KICK TV e sempre o 1o atalho ---
    {
        Fake fd; App ad(fd); unlockLogin(ad); UI ud(ad);
        ud.donateUrl = "";                                                        // sem link configurado: so COMANDOS E AJUDA
        { Rec r; ud.render(r); }
        ud.handle(Input::Left); assert(ud.homeCol == 0);
        ud.handle(Input::Confirm); assert(ud.screen == Screen::Kick); ud.handle(Input::Back); assert(ud.screen == Screen::Home);
        ud.handle(Input::Down); ud.handle(Input::Down); assert(ud.homeRow == 3);
        ud.handle(Input::Right); assert(ud.homeCol3 == 0);                        // sem link: nao ha o cartao APOIAR
        ud.donateUrl = "https://livepix.gg/exemplo"; ud.donatePix = "chave@exemplo.com";
        { Rec r; ud.render(r); }
        ud.handle(Input::Right); assert(ud.homeRow == 3 && ud.homeCol3 == 1);
        ud.handle(Input::Confirm); assert(ud.screen == Screen::Donate);
        { Rec r; ud.render(r); assert(r.has("APOIE O KICK IPTV") && r.has("https://livepix.gg/exemplo") && r.has("chave@exemplo.com")); }
        ud.handle(Input::Extra); assert(ud.screen == Screen::Donate);              // triangulo (busca) nao sai da tela de apoio
        ud.handle(Input::Back); assert(ud.screen == Screen::Home && ud.homeRow == 3 && ud.homeCol3 == 1);
        ud.handle(Input::Left); ud.handle(Input::Confirm); assert(ud.screen == Screen::Help); ud.handle(Input::Back);
        ud.handle(Input::Up); ud.handle(Input::Up); assert(ud.homeRow == 1);        // sai da linha de baixo normalmente
    }
    // --- listas por FTP: lista1.txt (link / "servidor usuario senha") e lista2.m3u (arquivo) viram "Lista IPTV N" sem mostrar o endereco ---
    {
        Fake f2; f2.store["m3useed"] = "1"; f2.store["listmig"] = "2"; f2.files["/data/kickiptv_listas/lista1.txt"] = "\n  srv.exemplo.com usuario senha \n";
        f2.files["/data/kickiptv_listas/lista2.m3u"] = "#EXTM3U\n";
        App a2(f2); unlockLogin(a2); UI u2(a2); u2.loadSaved();
        assert(u2.m3uLists.size() == 2);
        assert(u2.m3uLists[0] == "http://srv.exemplo.com/get.php?username=usuario&password=senha&type=m3u_plus&output=ts");
        assert(u2.m3uLists[1] == "file:///data/kickiptv_listas/lista2.m3u");
        assert(u2.m3uUrl == u2.m3uLists[0]);                                  // sem lista escolhida: a 1a encontrada vira a ativa
        // (os rotulos "Lista IPTV N" sao montados em srcRows, privado: aqui basta conferir que as URLs ficaram guardadas)
        f2.files["/data/lista3.txt"] = "http://outro.com/x.m3u";                 // aparece sem reabrir o app
        assert(u2.scanFtpLists(false) && u2.m3uLists.size() == 3 && !u2.scanFtpLists(false));
        f2.files["/data/kickiptv_listas"] = "http://arquivo.com/get.php?username=a&password=b&type=m3u_plus";   // arquivo (nao pasta) com o link
        assert(u2.scanFtpLists(false) && u2.m3uLists.size() == 4);
    }
    std::cout << "OK\n";
}
