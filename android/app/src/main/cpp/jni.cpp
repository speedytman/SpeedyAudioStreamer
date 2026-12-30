#include <jni.h>

#include <memory>

#include "output.h"

namespace {
struct Engine {
    Output output;
    std::unique_ptr<Client> client;
};

Engine* get(jlong h) { return reinterpret_cast<Engine*>(h); }

std::string bytes(JNIEnv* env, jbyteArray a) {
    std::string s(size_t(env->GetArrayLength(a)), 0);
    env->GetByteArrayRegion(a, 0, jsize(s.size()), reinterpret_cast<jbyte*>(s.data()));
    return s;
}
}  // namespace

#define NATIVE(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_speedytman_speedyaudio_Native_##name

NATIVE(jlong, create)(JNIEnv* env, jobject, jbyteArray token, jbyteArray name) {
    std::array<uint8_t, 16> t{};
    std::string raw = bytes(env, token);
    std::copy_n(raw.begin(), std::min(raw.size(), t.size()), t.begin());
    auto* e = new Engine;
    e->client = std::make_unique<Client>(t, bytes(env, name), [e](bool on) { e->output.want(on); });
    e->output.attach(e->client.get());
    return reinterpret_cast<jlong>(e);
}

NATIVE(void, destroy)(JNIEnv*, jobject, jlong h) { delete get(h); }

NATIVE(jint, addPeer)(JNIEnv* env, jobject, jlong h, jlong id, jbyteArray ip) {
    return get(h)->client->addPeer(uint64_t(id), bytes(env, ip));
}

NATIVE(void, removePeer)(JNIEnv*, jobject, jlong h, jint slot) { get(h)->client->removePeer(slot); }

NATIVE(void, setVolume)(JNIEnv*, jobject, jlong h, jint slot, jfloat v) { get(h)->client->setVolume(slot, v); }

NATIVE(void, setScanning)(JNIEnv*, jobject, jlong h, jboolean on) { get(h)->client->setScanning(on); }

NATIVE(void, setMuted)(JNIEnv*, jobject, jlong h, jboolean on) { get(h)->client->setMuted(on); }

NATIVE(void, setMode)(JNIEnv*, jobject, jlong h, jint mode) { get(h)->client->setMode(Mode(mode)); }

// Bytes rather than a string: JNI strings abort on emoji in PC names.
NATIVE(jbyteArray, snapshot)(JNIEnv* env, jobject, jlong h) {
    std::string s = get(h)->client->snapshot();
    jbyteArray a = env->NewByteArray(jsize(s.size()));
    env->SetByteArrayRegion(a, 0, jsize(s.size()), reinterpret_cast<const jbyte*>(s.data()));
    return a;
}
