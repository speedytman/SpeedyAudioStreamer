package com.speedytman.speedyaudio

import android.content.Context
import android.content.SharedPreferences
import android.os.Build
import androidx.core.content.edit
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import org.json.JSONArray
import org.json.JSONObject
import java.security.SecureRandom

enum class Link { Offline, NeedsApproval, Denied, Streaming, PcFull }

/** Order matches `Mode` in stream.h. */
enum class Mode(val label: String, val hint: String) {
    Low("Low delay", "For games. Needs a strong Wi-Fi signal."),
    Balanced("Balanced", "For video and everyday use."),
    Smooth("Smooth", "For weak Wi-Fi. About 0.1 s extra delay."),
}

/** A PC the user has added. [id] is 0 until a PC added by address first answers. */
data class Pc(
    val id: Long,
    val name: String,
    val ip: String,
    val enabled: Boolean = true,
    val volume: Float = 1f,
    val link: Link = Link.Offline,
    val bufferMs: Int = 0,
    val dropouts: Int = 0,
    val recovered: Int = 0,
) {
    fun isSame(other: Pc) = if (id != 0L && other.id != 0L) id == other.id else ip == other.ip
}

data class FoundPc(val id: Long, val ip: String, val name: String)

data class State(
    val pcs: List<Pc> = emptyList(),
    val found: List<FoundPc> = emptyList(),
    val running: Boolean = false,
    val muted: Boolean = false,
    val mode: Mode = Mode.Balanced,
)

/** App state, shared by the screen and the service. Main thread only. */
object Hub {
    const val MAX_PCS = 8

    private val _state = MutableStateFlow(State())
    val state: StateFlow<State> = _state

    private lateinit var prefs: SharedPreferences
    private val scope: CoroutineScope = MainScope()
    private var engine = 0L
    private var visible = false
    private var poll: Job? = null

    /** Native slot of each connected PC. */
    private val slots = mutableListOf<Pair<Pc, Int>>()

    fun init(context: Context) {
        if (::prefs.isInitialized) return
        prefs = context.applicationContext.getSharedPreferences("speedy", Context.MODE_PRIVATE)
        val saved = JSONArray(prefs.getString("pcs", "[]"))
        val pcs = (0 until saved.length()).map(saved::getJSONObject).map {
            Pc(
                id = it.getString("id").toLong(),
                name = it.getString("name"),
                ip = it.getString("ip"),
                enabled = it.getBoolean("enabled"),
                volume = it.getDouble("volume").toFloat(),
            )
        }
        val mode = Mode.entries.getOrElse(prefs.getInt("mode", 1)) { Mode.Balanced }
        _state.value = State(pcs = pcs, mode = mode)
    }

    private fun save() {
        val json = JSONArray()
        for (pc in state.value.pcs) {
            json.put(
                JSONObject().put("id", pc.id.toString()).put("name", pc.name).put("ip", pc.ip)
                    .put("enabled", pc.enabled).put("volume", pc.volume.toDouble())
            )
        }
        prefs.edit { putString("pcs", json.toString()).putInt("mode", state.value.mode.ordinal) }
    }

    private fun token(): ByteArray {
        prefs.getString("token", null)?.let { hex -> return hex.chunked(2).map { it.toInt(16).toByte() }.toByteArray() }
        val token = ByteArray(16).also(SecureRandom()::nextBytes)
        prefs.edit { putString("token", token.joinToString("") { "%02x".format(it) }) }
        return token
    }

    // ---- Engine lifetime: needed while the screen is visible or the service runs ----

    fun setVisible(on: Boolean) {
        visible = on
        updateEngine()
    }

    fun setRunning(on: Boolean) {
        _state.update { it.copy(running = on) }
        updateEngine()
    }

    private fun updateEngine() {
        val needed = visible || state.value.running
        if (needed && engine == 0L) {
            engine = Native.create(token(), Build.MODEL.take(40).toByteArray())
            Native.setMode(engine, state.value.mode.ordinal)
            Native.setMuted(engine, state.value.muted)
            poll = scope.launch {
                while (true) {
                    refresh()
                    delay(500)
                }
            }
        }
        if (engine != 0L) {
            Native.setScanning(engine, visible)
            syncPeers()
        }
        if (!needed && engine != 0L) {
            poll?.cancel()
            Native.destroy(engine)
            engine = 0L
            slots.clear()
        }
    }

    private fun syncPeers() {
        val wanted = state.value.pcs.filter { it.enabled && state.value.running }
        // Also drops the second connection when a PC added by address was already saved.
        slots.filterIndexed { i, (pc, _) ->
            wanted.none(pc::isSame) || slots.indexOfFirst { it.first.isSame(pc) } != i
        }.forEach { entry ->
            Native.removePeer(engine, entry.second)
            slots.remove(entry)
        }
        for (pc in wanted) {
            if (slots.any { it.first.isSame(pc) }) continue
            val slot = Native.addPeer(engine, pc.id, pc.ip.toByteArray())
            if (slot < 0) continue
            Native.setVolume(engine, slot, pc.volume)
            slots += pc to slot
        }
    }

    private fun refresh() {
        val lines = String(Native.snapshot(engine), Charsets.UTF_8).lines().map { it.split('\t') }
        val live = lines.filter { it[0] == "P" }.associateBy { it[1].toInt() }
        var changed = false
        val pcs = mutableListOf<Pc>()
        for (pc in state.value.pcs) {
            val index = slots.indexOfFirst { it.first.isSame(pc) }
            val f = if (index >= 0) live[slots[index].second] else null
            if (f == null) {
                pcs += pc.copy(link = Link.Offline, bufferMs = 0)
                continue
            }
            val updated = pc.copy(
                id = f[2].toULong().toLong(),
                ip = f[3].ifEmpty { pc.ip },
                link = Link.entries[f[4].toInt()],
                name = f[5].ifEmpty { pc.name },
                bufferMs = f[6].toInt(),
                dropouts = f[7].toInt(),
                recovered = f[8].toInt(),
            )
            if (updated.id != pc.id || updated.ip != pc.ip || updated.name != pc.name) changed = true
            slots[index] = updated to slots[index].second
            // A PC added by address may turn out to be one we already had.
            if (updated.id == 0L || pcs.none { it.id == updated.id }) pcs += updated
        }
        val found = lines.filter { it[0] == "F" }.map { FoundPc(it[1].toULong().toLong(), it[2], it[3]) }
        _state.update { it.copy(pcs = pcs, found = found) }
        if (changed) {
            save()
            syncPeers()
        }
    }

    // ---- User actions ----

    private fun edit(change: (List<Pc>) -> List<Pc>) {
        _state.update { it.copy(pcs = change(it.pcs)) }
        save()
        if (engine != 0L) syncPeers()
    }

    fun add(pc: Pc) = edit { list ->
        if (list.size >= MAX_PCS || list.any(pc::isSame)) list else list + pc
    }

    fun remove(pc: Pc) = edit { list -> list.filterNot(pc::isSame) }

    fun setEnabled(pc: Pc, on: Boolean) = edit { list -> list.map { if (it.isSame(pc)) it.copy(enabled = on) else it } }

    fun setVolume(pc: Pc, volume: Float) {
        slots.find { it.first.isSame(pc) }?.let { Native.setVolume(engine, it.second, volume) }
        edit { list -> list.map { if (it.isSame(pc)) it.copy(volume = volume) else it } }
    }

    fun setMuted(on: Boolean) {
        _state.update { it.copy(muted = on) }
        if (engine != 0L) Native.setMuted(engine, on)
    }

    fun setMode(mode: Mode) {
        _state.update { it.copy(mode = mode) }
        save()
        if (engine != 0L) Native.setMode(engine, mode.ordinal)
    }
}
