#pragma once
// Stub do cliente BitTorrent embutido (namespace bt).
// Suficiente para ps4_platform.cpp e o restante do app compilarem/linkarem.
// O teste completo (tests/test_bt.cpp) exige a implementacao real; o CI deve pular esse teste
// enquanto este stub estiver no lugar.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bt {

struct NetOps {
    std::function<int()> socketTcp;
    std::function<bool(int fd, const std::string &ip, uint16_t port)> connectFd;
    std::function<void(int fd)> shutdownFd;
    std::function<int(int fd, const void *b, size_t n)> send;
    std::function<int(int fd, void *b, size_t n, int ms)> recv;
    std::function<void(int fd)> close;
    std::function<bool(const std::string &host, uint16_t port, const std::string &req,
                       std::string &resp, int ms)>
        udp;
    std::function<bool(const std::string &url, std::string &body)> httpGet;   // GET HTTP curto (usado pelo cliente real de torrent)
};

inline std::string sha1(const void * /*data*/, size_t /*n*/) { return std::string(20, '\0'); }
inline std::string hexOf(const std::string &bin) {
    static const char *h = "0123456789abcdef";
    std::string o;
    o.reserve(bin.size() * 2);
    for (unsigned char c : bin) {
        o += h[c >> 4];
        o += h[c & 15];
    }
    return o;
}
inline std::string be32(uint32_t v) {
    char b[4] = {(char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v};
    return std::string(b, 4);
}
inline uint32_t rd32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

struct BVal {};
inline bool bparse(const std::string & /*s*/, BVal & /*out*/) { return false; }
inline bool parseHttpAnnounce(const std::string & /*body*/, std::vector<std::string> & /*peers*/,
                              int & /*interval*/) {
    return false;
}
inline bool splitTrackerUrl(const std::string & /*url*/, std::string & /*scheme*/,
                            std::string & /*host*/, uint16_t & /*port*/, std::string & /*path*/) {
    return false;
}

struct Torrent {
    Torrent(const std::string & /*hashHex*/, const std::vector<std::string> & /*trackers*/,
            const NetOps & /*ops*/) {}
    void start() {}
    void stop() {}
    bool waitMetadata(int /*ms*/, const std::function<bool()> & /*cancel*/) { return false; }
    bool selectFile(int /*idx*/, uint64_t &size, std::string &name) {
        size = 0;
        name.clear();
        return false;
    }
    int64_t read(uint64_t /*off*/, void * /*buf*/, size_t /*n*/,
                 const std::function<bool()> & /*cancel*/, int /*timeoutMs*/) {
        return -1;
    }
};

inline std::shared_ptr<Torrent> acquire(const std::string &hash,
                                        const std::vector<std::string> &trackers,
                                        const NetOps &ops) {
    return std::make_shared<Torrent>(hash, trackers, ops);
}
inline void releaseAll() {}
inline std::string currentStatus() { return "torrent desabilitado"; }

}  // namespace bt
