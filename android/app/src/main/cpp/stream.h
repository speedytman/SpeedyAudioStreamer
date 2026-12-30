// Jitter buffer for one PC. The network thread writes, the audio thread reads,
// and neither ever waits for the other.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <vector>

constexpr int kRate = 48000;
constexpr int kPacketFrames = 240;  // 5 ms

enum class Mode { Low, Balanced, Smooth };

class Stream {
public:
    // Network thread.
    void onAudio(uint32_t streamId, uint32_t seq, const uint8_t* pcm, size_t bytes, int64_t nowMs);
    std::vector<uint32_t> dueNacks(int64_t nowMs);
    bool hasMissing() const { return !missing_.empty(); }
    void restart() { started_ = false; }
    uint32_t streamId() const { return streamId_; }

    // Audio thread. Adds this stream to interleaved stereo; true if it was audible.
    bool mixInto(float* out, int frames, Mode mode);

    // Any thread.
    std::atomic<bool> active{false};
    std::atomic<float> volume{1};
    std::atomic<int> bufferMs{0};
    std::atomic<int> dropouts{0};
    std::atomic<int> recovered{0};

private:
    static constexpr int kSlots = 256;
    static constexpr int kFade = 128;
    static constexpr int kWindows = 8;
    static constexpr int kWindowFrames = kRate / 2;

    // tag = epoch << 32 | seq, or ~0 while being written.
    struct Slot {
        std::atomic<uint64_t> tag{~0ull};
        std::array<int16_t, kPacketFrames * 2> pcm;
    };
    struct Missing {
        int64_t since, nextTry;
        int tries;
    };

    void beginEpoch(uint32_t seq);
    void store(uint32_t seq, const uint8_t* pcm, size_t bytes);
    bool loadPacket();
    void pull();
    void adjustSpeed(int frames);
    int startLevel(int callbackFrames) const;

    std::array<Slot, kSlots> slots_;
    std::atomic<uint64_t> head_{0};  // epoch << 32 | next seq to arrive
    std::atomic<uint32_t> first_{0};

    // Network thread only.
    bool started_ = false;
    uint32_t streamId_ = 0, epoch_ = 0, next_ = 0;
    std::map<uint32_t, Missing> missing_;

    // Audio thread only.
    bool playing_ = false;
    uint32_t readEpoch_ = 0, end_ = 0, pos_ = 0;
    std::array<int16_t, kPacketFrames * 2> packet_{};
    int offset_ = kPacketFrames;
    bool packetOk_ = false;
    std::array<std::array<float, 2>, 4> hist_{};
    double phase_ = 0, speed_ = 1;
    float fade_ = 0, gain_ = 1;
    float margin_ = 0;  // spare frames we want left at the worst moment
    int silentFrames_ = 0;
    int windowMin_ = 1 << 30, windowPlayed_ = 0;
    std::array<float, kWindows> mins_{};
    int windowsSeen_ = 0;
    Mode mode_ = Mode::Balanced;
};
