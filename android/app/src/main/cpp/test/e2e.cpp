// Runs the phone engine against real servers through a deliberately bad network
// and measures what a listener would hear.
// Usage: e2e <mode 0-2> <loss %> <jitter ms> <clock skew ppm> <seconds> <port>...
#include <arpa/inet.h>
#include <poll.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>

#include "../client.h"

using Clock = std::chrono::steady_clock;

// Forwards both directions, dropping and delaying packets (in order, like Wi-Fi).
void badNetwork(uint16_t listen, uint16_t server, double loss, double jitterMs, std::atomic<bool>& stop) {
    auto local = [](uint16_t port) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        return a;
    };
    int front = socket(AF_INET, SOCK_DGRAM, 0), back = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in addr = local(listen), to = local(server), phone{};
    if (bind(front, (sockaddr*)&addr, sizeof addr)) { perror("bind"); exit(2); }
    struct Held { int fd; sockaddr_in to; std::vector<uint8_t> data; };
    std::multimap<Clock::time_point, Held> queue;
    std::mt19937 rng(listen);
    std::uniform_real_distribution<double> u(0, 1);
    Clock::time_point last{};
    while (!stop) {
        pollfd p[2] = {{front, POLLIN, 0}, {back, POLLIN, 0}};
        poll(p, 2, 1);
        auto now = Clock::now();
        for (int i = 0; i < 2; i++) {
            if (!(p[i].revents & POLLIN)) continue;
            std::vector<uint8_t> d(1500);
            sockaddr_in from{};
            socklen_t len = sizeof from;
            ssize_t n = recvfrom(p[i].fd, d.data(), d.size(), 0, (sockaddr*)&from, &len);
            if (n < 0) continue;
            d.resize(size_t(n));
            if (i == 0) phone = from;
            if (u(rng) * 100 < loss) continue;
            // Mostly small delays with occasional spikes up to the full jitter.
            double ms = 1 + jitterMs * std::pow(u(rng), 12);
            auto at = std::max(last, now + std::chrono::microseconds(int(ms * 1000)));
            last = at;
            queue.emplace(at, i == 0 ? Held{back, to, d} : Held{front, phone, d});
        }
        while (!queue.empty() && queue.begin()->first <= now) {
            Held& h = queue.begin()->second;
            sendto(h.fd, h.data.data(), h.data.size(), 0, (sockaddr*)&h.to, sizeof h.to);
            queue.erase(queue.begin());
        }
    }
    close(front);
    close(back);
}

int main(int argc, char** argv) {
    if (argc < 7) return 2;
    const Mode mode = Mode(atoi(argv[1]));
    const double loss = atof(argv[2]), jitter = atof(argv[3]), skew = atof(argv[4]) * 1e-6;
    const int seconds = atoi(argv[5]);
    std::atomic<bool> stop{false};
    std::vector<std::thread> networks;
    std::array<uint8_t, 16> token{1, 2, 3};
    Client client(token, "test phone", [](bool) {});
    client.setMode(mode);
    for (int i = 6; i < argc; i++) {
        uint16_t port = uint16_t(atoi(argv[i])), proxy = uint16_t(port + 1000);
        networks.emplace_back([=, &stop] { badNetwork(proxy, port, loss, jitter, stop); });
        client.addPeer(0, "127.0.0.1", proxy);
    }

    // Play like an audio device whose clock is slightly off.
    const int frames = 192;
    std::vector<float> out(frames * 2);
    std::vector<float> left;
    const auto start = Clock::now();
    const double period = frames / (kRate * (1 + skew));
    for (int64_t n = 1; n * period < seconds; n++) {
        client.render(out.data(), frames);
        for (int i = 0; i < frames; i++) left.push_back(out[2 * i]);
        std::this_thread::sleep_until(start + std::chrono::duration<double>(n * period));
    }
    printf("%s", client.snapshot().c_str());

    // A pure tone satisfies x[n-1] + x[n+1] = 2 cos(w) x[n]; anything else is a glitch.
    const double k = 2 * std::cos(2 * M_PI * 440 / kRate);
    int silent = 0, clicks = 0;
    double peak = 0;
    size_t from = 0;  // skip connecting, then allow a second to settle
    while (from < left.size() && std::fabs(left[from]) < 1e-4) from++;
    from += kRate;
    for (size_t i = from + 1; i + 1 < left.size(); i++) {
        peak = std::max(peak, std::fabs(double(left[i])));
        if (std::fabs(left[i - 1] + left[i + 1] - k * left[i]) > 0.02) clicks++;
    }
    for (size_t i = from; i + 48 < left.size(); i += 48) {
        double e = 0;
        for (int j = 0; j < 48; j++) e = std::max(e, std::fabs(double(left[i + j])));
        if (e < 1e-4) silent++;
    }
    printf("peak %.3f  silent %d ms of %.1f s  clicks %d\n", peak, silent, (double(left.size()) - double(from)) / kRate, clicks);
    stop = true;
    for (auto& t : networks) t.join();
}
