#pragma once
// Stub: Real-Debrid / AllDebrid / servidor torrent -> HTTP.
// Em app.hpp loadTorrentCfg() ja limpa token e servidor (recursos desabilitados).

#include "addons.hpp"
#include <functional>
#include <string>

namespace t2h {

// post=true -> POST; body so faz sentido no POST. st = HTTP status de saida.
using Api = std::function<bool(bool post, const std::string &url, const std::string &body,
                               std::string &out, int &st)>;

inline bool rdResolve(Api /*api*/, const addons::StreamOpt & /*c*/,
                      const std::function<bool()> & /*tick*/,
                      std::string & /*url*/, std::string &err) {
    err = "Real-Debrid desabilitado";
    return false;
}

inline bool adResolve(Api /*api*/, const addons::StreamOpt & /*c*/,
                      const std::function<bool()> & /*tick*/,
                      std::string & /*url*/, std::string &err) {
    err = "AllDebrid desabilitado";
    return false;
}

inline std::string serverUrl(const std::string &server, const addons::StreamOpt &c) {
    if (server.empty() || c.infoHash.empty()) return {};
    std::string u = server;
    if (!u.empty() && u.back() == '/') u.pop_back();
    return u + "/torrent/" + c.infoHash + "/" + std::to_string(c.fileIdx);
}

}  // namespace t2h
