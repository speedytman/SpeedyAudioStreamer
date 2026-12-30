// The phone's audio device. Opened and closed only by the client's network thread.
#pragma once
#include <aaudio/AAudio.h>
#include <android/log.h>

#include <atomic>
#include <chrono>

#include "client.h"

class Output {
public:
    void attach(Client* c) { client_ = c; }

    void want(bool on) {
        Client* client = client_;
        if (!client) return;
        const Mode mode = client->mode();
        if (stream_ && (!on || broken_ || mode != openMode_)) close();
        if (on && !stream_ && std::chrono::steady_clock::now() >= retryAt_) {
            open(mode);
            if (!stream_) retryAt_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        }
    }

private:
    void open(Mode mode) {
        AAudioStreamBuilder* b = nullptr;
        if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return;
        // Shared mode, and no audio focus request, lets other apps play alongside.
        AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
        AAudioStreamBuilder_setChannelCount(b, 2);
        AAudioStreamBuilder_setSampleRate(b, kRate);
        // Bluetooth LE Audio picks a shorter transport delay for game audio.
        AAudioStreamBuilder_setUsage(b, mode == Mode::Low ? AAUDIO_USAGE_GAME : AAUDIO_USAGE_MEDIA);
        AAudioStreamBuilder_setDataCallback(b, onData, this);
        AAudioStreamBuilder_setErrorCallback(b, onError, this);
        broken_ = false;
        lastXruns_ = 0;
        aaudio_result_t r = AAudioStreamBuilder_openStream(b, &stream_);
        AAudioStreamBuilder_delete(b);
        if (r == AAUDIO_OK) {
            AAudioStream_setBufferSizeInFrames(stream_, 2 * AAudioStream_getFramesPerBurst(stream_));
            r = AAudioStream_requestStart(stream_);
            if (r != AAUDIO_OK) close();
        } else {
            stream_ = nullptr;
        }
        if (r != AAUDIO_OK) __android_log_print(ANDROID_LOG_WARN, "SpeedyAudio", "open: %s", AAudio_convertResultToText(r));
        openMode_ = mode;
    }

    void close() {
        AAudioStream_requestStop(stream_);
        AAudioStream_close(stream_);
        stream_ = nullptr;
    }

    static aaudio_data_callback_result_t onData(AAudioStream* s, void* self, void* data, int32_t frames) {
        auto* o = static_cast<Output*>(self);
        o->client_.load()->render(static_cast<float*>(data), frames);
        // Grow the device buffer only on phones that turn out to need it.
        const int32_t xruns = AAudioStream_getXRunCount(s);
        if (xruns > o->lastXruns_) {
            o->lastXruns_ = xruns;
            AAudioStream_setBufferSizeInFrames(s, AAudioStream_getBufferSizeInFrames(s) + AAudioStream_getFramesPerBurst(s));
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    // Headphones connected or removed: reopen on the new device.
    static void onError(AAudioStream*, void* self, aaudio_result_t) { static_cast<Output*>(self)->broken_ = true; }

    std::atomic<Client*> client_{nullptr};
    AAudioStream* stream_ = nullptr;
    std::atomic<bool> broken_{false};
    Mode openMode_ = Mode::Balanced;
    int32_t lastXruns_ = 0;
    std::chrono::steady_clock::time_point retryAt_{};
};
