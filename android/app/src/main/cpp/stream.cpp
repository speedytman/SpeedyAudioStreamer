#include "stream.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr int ms(int n) { return n * kRate / 1000; }

struct Limits { int base, max; };
constexpr Limits limits(Mode m) {
    switch (m) {
        case Mode::Low: return {ms(8), ms(60)};
        case Mode::Smooth: return {ms(100), ms(250)};
        default: return {ms(25), ms(120)};
    }
}

float cubic(float a, float b, float c, float d, float t) {
    float c1 = 0.5f * (c - a);
    float c2 = a - 2.5f * b + 2 * c - 0.5f * d;
    float c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * t + c2) * t + c1) * t + b;
}
}  // namespace

// ---- Network thread ----

void Stream::beginEpoch(uint32_t seq) {
    epoch_++;
    next_ = seq;
    missing_.clear();
    started_ = true;
    first_.store(seq, std::memory_order_relaxed);
}

void Stream::store(uint32_t seq, const uint8_t* pcm, size_t bytes) {
    Slot& s = slots_[seq % kSlots];
    s.tag.store(~0ull, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    if (bytes == sizeof(s.pcm)) {
        for (size_t i = 0; i < s.pcm.size(); i++)
            s.pcm[i] = int16_t(pcm[2 * i] | pcm[2 * i + 1] << 8);
    } else {
        s.pcm.fill(0);
    }
    s.tag.store(uint64_t(epoch_) << 32 | seq, std::memory_order_release);
}

void Stream::onAudio(uint32_t streamId, uint32_t seq, const uint8_t* pcm, size_t bytes, int64_t nowMs) {
    int32_t ahead = int32_t(seq - next_);
    if (!started_ || streamId != streamId_ || ahead > kSlots / 2 || ahead < -kSlots) {
        streamId_ = streamId;
        beginEpoch(seq);
        ahead = 0;
    }
    if (ahead < 0) {
        if (missing_.erase(seq)) {
            recovered.fetch_add(1, std::memory_order_relaxed);
            store(seq, pcm, bytes);
        }
        return;
    }
    for (uint32_t s = next_; s != seq; s++) missing_[s] = {nowMs, nowMs, 0};
    store(seq, pcm, bytes);
    next_ = seq + 1;
    head_.store(uint64_t(epoch_) << 32 | next_, std::memory_order_release);
}

std::vector<uint32_t> Stream::dueNacks(int64_t nowMs) {
    std::vector<uint32_t> due;
    for (auto it = missing_.begin(); it != missing_.end();) {
        Missing& m = it->second;
        if (nowMs - m.since > 300) {
            it = missing_.erase(it);
            continue;
        }
        if (m.nextTry <= nowMs && m.tries < 10 && due.size() < 60) {
            m.nextTry = nowMs + (++m.tries < 5 ? 10 : 25);
            due.push_back(it->first);
        }
        ++it;
    }
    return due;
}

// ---- Audio thread ----

int Stream::startLevel(int callbackFrames) const {
    // PC audio arrives in 10 ms bursts, on top of our own callback size.
    return int(margin_) + callbackFrames + ms(10);
}

bool Stream::loadPacket() {
    const Slot& s = slots_[pos_ % kSlots];
    const uint64_t want = uint64_t(readEpoch_) << 32 | pos_;
    if (s.tag.load(std::memory_order_acquire) != want) return false;
    packet_ = s.pcm;
    std::atomic_thread_fence(std::memory_order_acquire);
    return s.tag.load(std::memory_order_relaxed) == want;
}

// Shifts one source frame into the interpolation history. When there is none,
// the last value is held while fade_ takes it to silence.
void Stream::pull() {
    if (playing_ && offset_ == kPacketFrames) {
        if (int32_t(end_ - pos_) <= 0) {
            playing_ = false;
            silentFrames_ = 0;
            dropouts.fetch_add(1, std::memory_order_relaxed);
        } else {
            packetOk_ = loadPacket();
            if (!packetOk_) dropouts.fetch_add(1, std::memory_order_relaxed);
            pos_++;
            offset_ = 0;
        }
    }
    hist_ = {hist_[1], hist_[2], hist_[3], hist_[3]};
    if (!playing_) return;
    if (packetOk_) hist_[3] = {packet_[2 * offset_] / 32768.f, packet_[2 * offset_ + 1] / 32768.f};
    offset_++;
}

// Playing up to 0.4% fast or slow, which is inaudible, does two jobs: it follows
// the difference between the PC's and phone's clocks, and it moves the buffer
// towards the smallest size this network has recently been able to live with.
void Stream::adjustSpeed(int frames) {
    windowPlayed_ += frames;
    if (windowPlayed_ < kWindowFrames) return;
    const Limits lim = limits(mode_);
    mins_[windowsSeen_++ % kWindows] = float(windowMin_);
    const int n = std::min(windowsSeen_, kWindows);
    const float worst = *std::min_element(mins_.begin(), mins_.begin() + n);
    margin_ = std::clamp(margin_ - ms(1) / 10.f, float(lim.base), float(lim.max));
    const double error = worst - margin_;
    speed_ = 1 + std::clamp(error / kWindowFrames * 0.25, -0.004, 0.004);
    // Older measurements were taken before this correction; account for it.
    for (float& m : mins_) m -= float((speed_ - 1) * kWindowFrames);
    windowMin_ = 1 << 30;
    windowPlayed_ = 0;
    if (error > ms(80)) playing_ = false;  // far behind: skip ahead instead
}

bool Stream::mixInto(float* out, int frames, Mode mode) {
    const uint64_t head = head_.load(std::memory_order_acquire);
    const uint32_t epoch = uint32_t(head >> 32);
    const bool on = active.load(std::memory_order_relaxed) && epoch != 0;
    end_ = uint32_t(head);
    if (mode != mode_ || margin_ == 0) {
        mode_ = mode;
        margin_ = float(limits(mode).base);
        windowsSeen_ = 0;
    }
    if (epoch != readEpoch_) {
        readEpoch_ = epoch;
        pos_ = first_.load(std::memory_order_relaxed);
        playing_ = false;
        silentFrames_ = kRate;
        margin_ = float(limits(mode).base);
    }
    if (!on) {
        playing_ = false;
    } else if (!playing_) {
        const int packets = startLevel(frames) / kPacketFrames + 1;
        if (int32_t(end_ - pos_) >= packets) {
            // A short stall means the buffer was too small. A long one is an outage.
            if (silentFrames_ < kRate / 2) margin_ = std::min(margin_ + ms(10), float(limits(mode).max));
            pos_ = end_ - packets;
            offset_ = kPacketFrames;
            playing_ = true;
            speed_ = 1;
            windowsSeen_ = windowPlayed_ = 0;
            windowMin_ = 1 << 30;
        } else {
            silentFrames_ = std::min(silentFrames_ + frames, kRate);
        }
    }
    if (!playing_ && fade_ == 0) {
        bufferMs.store(0, std::memory_order_relaxed);
        return false;
    }

    const float volumeNow = volume.load(std::memory_order_relaxed);
    for (int i = 0; i < frames; i++) {
        phase_ += speed_;
        while (phase_ >= 1) {
            phase_ -= 1;
            pull();
        }
        fade_ = std::clamp(fade_ + (playing_ && packetOk_ ? 1.f : -1.f) / kFade, 0.f, 1.f);
        gain_ += (volumeNow - gain_) * 0.005f;
        for (int c = 0; c < 2; c++)
            out[2 * i + c] += fade_ * gain_ * cubic(hist_[0][c], hist_[1][c], hist_[2][c], hist_[3][c], float(phase_));
    }
    if (playing_) {
        const int level = int32_t(end_ - pos_) * kPacketFrames + kPacketFrames - offset_;
        windowMin_ = std::min(windowMin_, level);
        bufferMs.store((level + frames) * 1000 / kRate, std::memory_order_relaxed);
        adjustSpeed(frames);
    }
    return true;
}
