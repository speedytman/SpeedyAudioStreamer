#include "client.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace {
constexpr int64_t kOfflineAfterMs = 3000;

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::vector<uint8_t> header(uint8_t kind) { return {'S', 'A', 'S', '1', kind}; }

void put32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; i++) v.push_back(uint8_t(x >> (8 * i)));
}

struct Reader {
    const uint8_t* p;
    size_t left;
    bool ok = true;
    uint64_t number(size_t bytes) {
        if (left < bytes) { ok = false; return 0; }
        uint64_t x = 0;
        for (size_t i = 0; i < bytes; i++) x |= uint64_t(p[i]) << (8 * i);
        p += bytes;
        left -= bytes;
        return x;
    }
    // Control characters would break the line format of snapshot().
    std::string name() {
        size_t n = number(1);
        if (left < n) { ok = false; return ""; }
        std::string s(reinterpret_cast<const char*>(p), n);
        s.erase(std::remove_if(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; }), s.end());
        return s;
    }
};

std::string ipOf(const sockaddr_in& a) {
    char s[INET_ADDRSTRLEN] = "";
    if (a.sin_addr.s_addr) inet_ntop(AF_INET, &a.sin_addr, s, sizeof s);
    return s;
}

bool same(const sockaddr_in& a, const sockaddr_in& b) {
    return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}
}  // namespace

Client::Client(std::array<uint8_t, 16> token, std::string name, std::function<void(bool)> output)
    : token_(token), name_(name.substr(0, 255)), output_(std::move(output)), thread_([this] { run(); }) {}

Client::~Client() {
    stop_ = true;
    thread_.join();
    for (Peer& p : peers_)
        if (p.used) send(bye(), p.addr);
    if (socket_ >= 0) close(socket_);
}

int Client::addPeer(uint64_t serverId, const std::string& ip, uint16_t port) {
    std::lock_guard<std::mutex> g(lock_);
    for (int i = 0; i < kMaxPeers; i++) {
        Peer& p = peers_[i];
        if (p.used) continue;
        p.used = true;
        p.id = serverId;
        p.addr = {};
        p.addr.sin_family = AF_INET;
        p.addr.sin_port = htons(port);
        if (inet_pton(AF_INET, ip.c_str(), &p.addr.sin_addr) != 1) p.addr.sin_addr.s_addr = 0;
        p.name.clear();
        p.state = 0;
        p.lastHeard = 0;
        p.stream.restart();
        p.stream.dropouts = p.stream.recovered = 0;
        p.stream.volume = 1;
        nextHello_ = 0;
        return i;
    }
    return -1;
}

void Client::removePeer(int slot) {
    if (slot < 0 || slot >= kMaxPeers) return;
    std::lock_guard<std::mutex> g(lock_);
    Peer& p = peers_[slot];
    if (!p.used) return;
    p.used = false;
    p.stream.active = false;
    send(bye(), p.addr);
}

void Client::setVolume(int slot, float v) {
    if (slot >= 0 && slot < kMaxPeers) peers_[slot].stream.volume = std::clamp(v, 0.f, 1.f);
}

std::string Client::snapshot() {
    std::lock_guard<std::mutex> g(lock_);
    std::string s;
    for (int i = 0; i < kMaxPeers; i++) {
        const Peer& p = peers_[i];
        if (!p.used) continue;
        s += "P\t" + std::to_string(i) + "\t" + std::to_string(p.id) + "\t" + ipOf(p.addr) + "\t" +
             std::to_string(p.state) + "\t" + p.name + "\t" + std::to_string(p.stream.bufferMs) + "\t" +
             std::to_string(p.stream.dropouts) + "\t" + std::to_string(p.stream.recovered) + "\n";
    }
    for (const auto& [id, f] : found_)
        s += "F\t" + std::to_string(id) + "\t" + ipOf(f.addr) + "\t" + f.name + "\n";
    return s;
}

std::vector<uint8_t> Client::hello() const {
    auto v = header(3);
    v.insert(v.end(), token_.begin(), token_.end());
    v.push_back(uint8_t(name_.size()));
    v.insert(v.end(), name_.begin(), name_.end());
    return v;
}

std::vector<uint8_t> Client::bye() const {
    auto v = header(7);
    v.insert(v.end(), token_.begin(), token_.end());
    return v;
}

void Client::openSocket() {
    if (socket_ >= 0) close(socket_);
    socket_ = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    int on = 1, size = 1 << 20;
    setsockopt(socket_, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
    setsockopt(socket_, SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
}

void Client::send(const std::vector<uint8_t>& packet, const sockaddr_in& to) {
    if (!to.sin_addr.s_addr) return;
    if (sendto(socket_, packet.data(), packet.size(), MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&to), sizeof to) < 0)
        sendFailed_ = true;
}

void Client::broadcast() {
    // Each interface's own broadcast address also covers hotspot and USB tethering.
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return;
    for (ifaddrs* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr) continue;
        sockaddr_in to = *reinterpret_cast<sockaddr_in*>(i->ifa_broadaddr);
        to.sin_port = htons(kDefaultPort);
        send(header(1), to);
    }
    freeifaddrs(list);
}

void Client::maintain(int64_t now) {
    bool searching = scanning_;
    for (Peer& p : peers_) {
        if (!p.used) continue;
        if (now - p.lastHeard > kOfflineAfterMs || !p.lastHeard) {
            p.state = 0;
            p.stream.active = false;
            searching = true;
        }
        if (auto seqs = p.stream.dueNacks(now); !seqs.empty()) {
            auto v = header(6);
            put32(v, p.stream.streamId());
            v.push_back(uint8_t(seqs.size()));
            for (uint32_t s : seqs) put32(v, s);
            send(v, p.addr);
        }
        if (now >= nextHello_) send(hello(), p.addr);
    }
    if (now >= nextHello_) nextHello_ = now + 1000;
    if (searching && now >= nextScan_) {
        nextScan_ = now + 2000;
        broadcast();
    }
    for (auto it = found_.begin(); it != found_.end();)
        it = now - it->second.at > 7000 ? found_.erase(it) : std::next(it);
    // Changing networks can leave a socket permanently unusable.
    if (sendFailed_ && now >= nextReopen_) {
        nextReopen_ = now + 2000;
        openSocket();
    }
    sendFailed_ = false;
}

void Client::receive(const uint8_t* b, size_t n, const sockaddr_in& from, int64_t now) {
    if (n < 5 || memcmp(b, "SAS1", 4) != 0) return;
    Reader r{b + 5, n - 5};
    if (b[4] == 2) {
        uint64_t id = r.number(8);
        std::string name = r.name();
        if (!r.ok || (found_.size() >= 32 && !found_.count(id))) return;
        found_[id] = {from, name, now};
        for (Peer& p : peers_)
            if (p.used && p.id == id && !p.state && !same(p.addr, from)) {
                p.addr = from;  // the router gave this PC a new address
                nextHello_ = 0;
            }
        return;
    }
    for (Peer& p : peers_) {
        if (!p.used || !same(p.addr, from)) continue;
        if (b[4] == 4) {
            uint64_t id = r.number(8);
            uint8_t access = uint8_t(r.number(1));
            r.number(4);
            std::string name = r.name();
            if (!r.ok || access > 3) return;
            if (p.id && p.id != id) {
                p.addr.sin_addr.s_addr = 0;  // another PC lives here now; wait for discovery
                return;
            }
            p.id = id;
            p.name = name;
            p.state = access + 1;
            p.lastHeard = now;
            p.stream.active = p.state == 3;
        } else if (b[4] == 5 && p.state == 3) {
            uint32_t stream = uint32_t(r.number(4)), seq = uint32_t(r.number(4));
            if (!r.ok) return;
            p.lastHeard = now;
            p.stream.onAudio(stream, seq, r.p, r.left, now);
        }
        return;
    }
}

void Client::run() {
    setpriority(PRIO_PROCESS, 0, -16);
    {
        std::lock_guard<std::mutex> g(lock_);
        openSocket();
    }
    uint8_t buf[1500];
    while (!stop_) {
        bool streaming = false, missing = false;
        {
            std::lock_guard<std::mutex> g(lock_);
            maintain(nowMs());
            for (Peer& p : peers_)
                if (p.used && p.state == 3) {
                    streaming = true;
                    missing |= p.stream.hasMissing();
                }
        }
        output_(streaming);
        pollfd pfd{socket_, POLLIN, 0};
        if (poll(&pfd, 1, missing ? 4 : 50) <= 0) continue;
        std::lock_guard<std::mutex> g(lock_);
        sockaddr_in from{};
        socklen_t len = sizeof from;
        ssize_t n;
        while ((n = recvfrom(socket_, buf, sizeof buf, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&from), &len)) >= 0) {
            receive(buf, size_t(n), from, nowMs());
            len = sizeof from;
        }
    }
    output_(false);
}

void Client::render(float* out, int frames) {
    std::fill(out, out + 2 * frames, 0.f);
    int audible = 0;
    for (Peer& p : peers_) audible += p.stream.mixInto(out, frames, mode_);
    const float target = muted_ ? 0.f : 1.f;
    for (int i = 0; i < 2 * frames; i++) {
        muteGain_ += (target - muteGain_) * 0.003f;
        float x = out[i] * muteGain_;
        // Several PCs together can exceed full scale; bend instead of clipping.
        if (audible > 1 && std::fabs(x) > 0.8f)
            x = std::copysign(0.8f + 0.2f * std::tanh((std::fabs(x) - 0.8f) / 0.2f), x);
        out[i] = x;
    }
}
