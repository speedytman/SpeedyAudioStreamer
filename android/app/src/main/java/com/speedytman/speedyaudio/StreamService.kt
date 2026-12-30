package com.speedytman.speedyaudio

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.net.wifi.WifiManager
import android.os.IBinder
import android.os.PowerManager
import android.os.SystemClock
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat
import androidx.core.content.getSystemService
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch

/** Keeps audio playing with the app closed, and owns the notification. */
class StreamService : Service() {
    private val scope = MainScope()
    private val notifications by lazy { getSystemService<NotificationManager>()!! }
    private var shown: Pair<String, Boolean>? = null
    private var lastStreaming = SystemClock.elapsedRealtime()

    private val wakeLock by lazy {
        getSystemService<PowerManager>()!!.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "SpeedyAudio:stream")
    }

    // Wi-Fi power saving delays packets by 100 ms or more. The low-latency lock works
    // while the app is on screen; the older one covers the rest before Android 14.
    @Suppress("DEPRECATION")
    private val wifiLocks by lazy {
        val wifi = applicationContext.getSystemService<WifiManager>()!!
        listOf(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, WifiManager.WIFI_MODE_FULL_HIGH_PERF)
            .map { wifi.createWifiLock(it, "SpeedyAudio:$it") }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        Hub.init(this)
        notifications.createNotificationChannel(
            NotificationChannel(CHANNEL, "Streaming", NotificationManager.IMPORTANCE_LOW)
        )
        startForeground(NOTIFICATION, build(describe(Hub.state.value), Hub.state.value.muted), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
        Hub.setRunning(true)
        scope.launch { Hub.state.collect(::update) }
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            MUTE -> Hub.setMuted(!Hub.state.value.muted)
            STOP -> stopSelf()
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        scope.cancel()
        Hub.setRunning(false)
        holdLocks(false)
        super.onDestroy()
    }

    private fun update(state: State) {
        val now = SystemClock.elapsedRealtime()
        if (state.pcs.any { it.link == Link.Streaming }) lastStreaming = now
        // With no PC for 10 minutes, let the phone sleep; reconnecting resumes when it wakes.
        holdLocks(now - lastStreaming < 10 * 60_000)
        val content = describe(state) to state.muted
        if (content != shown) {
            shown = content
            notifications.notify(NOTIFICATION, build(content.first, content.second))
        }
    }

    private fun holdLocks(on: Boolean) {
        if (on == wakeLock.isHeld) return
        if (on) {
            wakeLock.acquire()
            wifiLocks.forEach { it.acquire() }
        } else {
            wakeLock.release()
            wifiLocks.forEach { it.release() }
        }
    }

    private fun describe(state: State): String {
        val pcs = state.pcs.filter { it.enabled }
        val playing = pcs.filter { it.link == Link.Streaming }
        return when {
            playing.isNotEmpty() -> (if (state.muted) "Muted: " else "Playing ") + playing.joinToString { it.name }
            pcs.any { it.link == Link.NeedsApproval } -> "Click Yes on the PC to allow this phone"
            else -> "Looking for ${pcs.joinToString { it.name }.ifEmpty { "PCs" }}"
        }
    }

    private fun action(name: String): PendingIntent = PendingIntent.getService(
        this, 0, Intent(this, StreamService::class.java).setAction(name), PendingIntent.FLAG_IMMUTABLE
    )

    private fun build(text: String, muted: Boolean): Notification {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        return NotificationCompat.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_bars)
            .setContentTitle(getString(R.string.app_name))
            .setContentText(text)
            .setContentIntent(open)
            .setOngoing(true)
            .setSilent(true)
            .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
            .setForegroundServiceBehavior(NotificationCompat.FOREGROUND_SERVICE_IMMEDIATE)
            .addAction(0, if (muted) "Unmute" else "Mute", action(MUTE))
            .addAction(0, "Stop", action(STOP))
            .build()
    }

    companion object {
        private const val CHANNEL = "stream"
        private const val NOTIFICATION = 1
        private const val MUTE = "mute"
        private const val STOP = "stop"

        fun start(context: Context) = ContextCompat.startForegroundService(context, Intent(context, StreamService::class.java))

        fun stop(context: Context) = context.stopService(Intent(context, StreamService::class.java))
    }
}
