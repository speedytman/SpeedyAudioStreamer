package com.speedytman.speedyaudio

/** The C++ engine; see app/src/main/cpp/client.h. */
object Native {
    init {
        System.loadLibrary("speedyaudio")
    }

    external fun create(token: ByteArray, name: ByteArray): Long
    external fun destroy(handle: Long)
    external fun addPeer(handle: Long, serverId: Long, ip: ByteArray): Int
    external fun removePeer(handle: Long, slot: Int)
    external fun setVolume(handle: Long, slot: Int, volume: Float)
    external fun setScanning(handle: Long, on: Boolean)
    external fun setMuted(handle: Long, on: Boolean)
    external fun setMode(handle: Long, mode: Int)
    external fun snapshot(handle: Long): ByteArray
}
