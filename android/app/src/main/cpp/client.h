// Finds PCs, keeps connections to several of them alive, and mixes their audio.
#pragma once
#include <netinet/in.h>

#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "stream.h"

constexpr uint16_t kDefaultPort = 45990;

class Client {
public:
    static constexpr int kMaxPeers = 8;

    // `output(wanted)` is called often on the network thread, so that the audio
    // device is only open while a PC is connected.
    Client(std::array<uint8_t, 16> token, std::string name, std::function<void(bool)> output);
    ~Client();

    // serverId 0 means unknown (added by address). Returns a slot, or -1.
    int addPeer(uint64_t serverId, const std::string& ip, uint16_t port = kDefaultPort);
    void removePeer(int slot);
    void setVolume(int slot, float v);
    void setScanning(bool on) { scanning_ = on; }
    void setMuted(bool on) { muted_ = on; }
    void setMode(Mode m) { mode_ = m; }
    Mode mode() const { return mode_; }

    // One line per peer:  P slot id ip state name bufferMs dropouts recovered
    // and per visible PC: F id ip name        (tab separated, UTF-8)
    // state: 0 offline, 1 waiting for approval, 2 denied, 3 streaming, 4 PC full
    std::string snapshot();

    // Audio thread.
    void render(float* out, int frames);

private:
    struct Peer {
        bool used = false;
        uint64_t id = 0;
        sockaddr_in addr{};
        std::string name;
        int state = 0;
        int64_t lastHeard = 0;
        Stream stream;
    };
    struct Found {
        sockaddr_in addr;
        std::string name;
        int64_t at;
    };

    void run();
    void openSocket();
    void send(const std::vector<uint8_t>& packet, const sockaddr_in& to);
    void broadcast();
    void maintain(int64_t now);
    void receive(const uint8_t* b, size_t n, const sockaddr_in& from, int64_t now);
    std::vector<uint8_t> hello() const;
    std::vector<uint8_t> bye() const;

    const std::array<uint8_t, 16> token_;
    const std::string name_;
    const std::function<void(bool)> output_;

    std::mutex lock_;  // guards peers_ (except stream audio), found_ and socket_
    std::array<Peer, kMaxPeers> peers_;
    std::map<uint64_t, Found> found_;
    int socket_ = -1;
    bool sendFailed_ = false;
    int64_t nextHello_ = 0, nextScan_ = 0, nextReopen_ = 0;

    std::atomic<bool> stop_{false}, scanning_{false}, muted_{false};
    std::atomic<Mode> mode_{Mode::Balanced};
    float muteGain_ = 1;
    std::thread thread_;
};
