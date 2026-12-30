# Speedy Audio: stream PC audio to your Android phone over Wi-Fi

**Listen to your Windows PC through your phone and its headphones, in real time.** Speedy Audio is
a lightweight, low-latency app that sends everything your PC plays to an Android phone over your
own network. It has no ads, accounts or paid features. If you are looking for an AudioRelay
alternative, or a wireless way to use your phone as a PC speaker, this is for you.

[**Download for Windows**](https://github.com/speedytman/SpeedyAudioStreamer/releases/latest/download/SpeedyAudio-Windows.zip) ·
[**Download for Android (APK)**](https://github.com/speedytman/SpeedyAudioStreamer/releases/latest/download/SpeedyAudio.apk) ·
[All releases](https://github.com/speedytman/SpeedyAudioStreamer/releases)

<img src="docs/notification.png" width="400" alt="Speedy Audio notification on Android with Mute and Stop buttons while streaming PC audio">

## Features

- **Several PCs at once.** Connect up to 8 and hear them mixed, each with its own volume.
- **Plays alongside your phone's apps.** It does not take over audio from your music, videos or games.
- **Mute and Stop in the notification**, without opening the app.
- **Connects by itself.** PCs on your network are found automatically, and the phone reconnects
  after the PC restarts, changes address or drops off the network.
- **Built against dropouts.** Lost packets are requested again before they are due to play, and
  the buffer keeps resizing to suit your Wi-Fi.
- **Three modes:** *Low delay* for games, *Balanced* for video, *Smooth* for weak Wi-Fi.
- **Uncompressed sound:** 48 kHz, 16-bit stereo, using about 1.6 Mbit/s.
- **You choose who listens.** A new phone must be allowed on the PC first.

## Install

You need Windows 10 or 11, and Android 10 or newer, on the same network.

### 1. On the PC

1. Download [SpeedyAudio-Windows.zip](https://github.com/speedytman/SpeedyAudioStreamer/releases/latest/download/SpeedyAudio-Windows.zip),
   right-click it and choose **Extract All**.
2. Run `speedy-audio.exe`. There is no window, only a green icon near the clock (it may be behind
   the **^** arrow).
3. If Windows warns about an unknown publisher, choose **More info → Run anyway**. The app is not
   code-signed.
4. When the firewall asks, allow **private networks**.

To launch it at sign-in, right-click the green icon and tick **Start with Windows**.

### 2. On the phone

1. Download [SpeedyAudio.apk](https://github.com/speedytman/SpeedyAudioStreamer/releases/latest/download/SpeedyAudio.apk)
   and open it. Allow your browser to install apps if asked.
2. Open **Speedy Audio** and allow notifications; that is where the mute button lives.
3. Tap **Connect** next to your PC, then click **Yes** on the PC. That is only needed once.

To update, install the newer version over the old one. (Coming from v0.1.0, uninstall the phone app first;
its signing key has changed.) To uninstall from the PC, untick **Start
with Windows**, quit from the icon's menu, and delete the exe and the `%APPDATA%\SpeedyAudio` folder.

## Troubleshooting

| Problem | Try this |
|---|---|
| PC does not appear | Set the network to *Private* in Windows and allow the app through the firewall. Or tap **Add by IP address**; the address is in the green icon's menu. Guest Wi-Fi often blocks devices from seeing each other. |
| Crackles or dropouts | Use 5 GHz or 6 GHz Wi-Fi (2.4 GHz shares its band with Bluetooth), wire the PC to the router, or pick *Balanced* or *Smooth*. |
| Delay in games | Pick *Low delay*. Bluetooth headphones often add 100–250 ms of their own: turn on their game or low-latency mode, use LE Audio if both devices support it, or use wired headphones. |
| Sound stops with the screen off | Set the app's battery usage to **Unrestricted** in Android settings. |
| No sound but it says connected | Check the volume slider and Mute in the app, and that the sound plays on Windows' *default* output device. |
| Phone was refused by mistake | Quit and restart the PC app to be asked again. |

## FAQ

**Can I mute the PC's speakers and keep listening on the phone?**
Yes, mute the PC as usual. On most sound devices the stream continues.

**Does it work without internet?** Yes. Audio goes directly from the PC to the phone.

**Is it private?** Only phones you allow can connect, but audio is not encrypted. Use it on
networks you trust.

**Can it send the phone's microphone to the PC, or stream just one app?** Not yet.

**Is there a Mac, Linux or iPhone version?** No.

**Does it keep my PC awake?** It may stop the PC from going to sleep by itself while a phone is connected.

---

## For developers

AI coding agents and new contributors: also read [AGENTS.md](AGENTS.md), which lists the rules that
are easy to break by accident.

### How it works

```
Windows PC (Rust)                                Android phone (C++ engine, Kotlin UI)

WASAPI loopback ─► 5 ms packets ─► UDP 45990 ─► jitter buffer per PC ─► mixer ─► AAudio
 capture.rs         server.rs          ▲           stream.cpp          client.cpp  output.h
                                       └── resend requests, keep-alives ──┘
```

1. `capture.rs` records the default output device in shared mode, converted to 48 kHz stereo. It also
   plays silence, because Windows delivers no loopback audio while nothing is playing.
2. `server.rs` cuts this into 5 ms packets, sends them to each allowed phone, and keeps the last
   1.28 s for resending.
3. `client.cpp` finds PCs, sends a hello to each every second, and asks for missing packets.
4. `stream.cpp` plays each PC up to 0.4% faster or slower. That follows the difference between the two
   devices' clocks and holds the buffer at the smallest size the network allows.
5. `output.h` plays the mix with AAudio, reopening it when headphones are connected or removed.

The packet format is in [docs/PROTOCOL.md](docs/PROTOCOL.md).

### Where to change things

| To change… | Look in |
|---|---|
| What is captured (device, per-app capture) | `pc/src/capture.rs` |
| Tray menu, permission prompt, start with Windows | `pc/src/tray.rs` |
| Who may connect, sending, resending | `pc/src/server.rs` |
| Saved PC settings | `pc/src/config.rs` |
| Packet format (**both** sides, plus the document) | `pc/src/protocol.rs`, `client.cpp`, `docs/PROTOCOL.md` |
| Buffer sizes per mode | `limits()` in `stream.cpp` |
| Adaptation to the network and clock drift | `adjustSpeed()` in `stream.cpp` |
| Discovery, reconnecting, mixing, mute | `client.cpp` |
| Android audio device settings | `output.h` |
| Phone screen | `MainActivity.kt` |
| Phone state, saved PCs, calls into C++ | `Hub.kt`, `Native.kt`, `jni.cpp` |
| Notification, background playback, Wi-Fi and wake locks | `StreamService.kt` |

C++ files are in `android/app/src/main/cpp/`, Kotlin files in
`android/app/src/main/java/com/speedytman/speedyaudio/`.

### Build

**PC**, with [Rust](https://rustup.rs):

```bash
cd pc
cargo test
cargo build --release
```

The result is `pc/target/release/speedy-audio.exe`. From Linux, install `gcc-mingw-w64-x86-64`, run
`rustup target add x86_64-pc-windows-gnu`, and add `--target x86_64-pc-windows-gnu` to the build.

**Android**, with JDK 17 and the Android SDK (or open `android/` in Android Studio):

```bash
cd android
./gradlew assembleRelease lintRelease
```

The result is `android/app/build/outputs/apk/release/app-release.apk`.

### Test the audio engine without a phone or Windows

`test/e2e.cpp` runs the real phone engine against the real server code, through a simulated network
that drops and delays packets, and counts silences and clicks in a test tone. On Linux, from the
repository root:

```bash
cargo build --manifest-path pc/Cargo.toml
cd android/app/src/main/cpp
g++ -std=c++17 -O2 stream.cpp client.cpp test/e2e.cpp -pthread -o /tmp/e2e
../../../../../pc/target/debug/speedy-audio --test tone 21001 &
/tmp/e2e 1 2 5 100 30 21001
kill $!
```

The numbers are mode (0 low, 1 balanced, 2 smooth), packet loss %, jitter in ms, clock difference in
ppm, seconds, and one or more server ports. This example should report 0 ms of silence and 0 or 1
clicks. The simulator cannot measure headphone delay, so try audio changes on a real phone too.

### Releases

Every push builds both apps (see **Actions**). When `main` gets a new `version` in `pc/Cargo.toml`,
GitHub publishes a release with both downloads. To release:

1. Raise `version` in `pc/Cargo.toml` and run `cargo build` to update `Cargo.lock`.
2. In `android/app/build.gradle.kts`, set `versionName` to match and add 1 to `versionCode`.
3. Merge to `main`.

Releases are signed with a private key stored in the repository secrets `SIGNING_KEYSTORE` (a PKCS12
file in base64, key alias `speedyaudio`) and `SIGNING_PASSWORD`. Without them nothing is released. Builds
made without the key, including yours, become a separate `.dev` app that installs next to the official one.

To check that an APK is official, run `apksigner verify --print-certs SpeedyAudio.apk`. From v0.1.1 on,
the certificate's SHA-256 digest is:

```
b9b2f5fc30c6d874dbf6464d63572646945ef7a08efe0a3e7bfab5ccf75516b7
```

### Contributing

Issues and pull requests are welcome. For audio problems, include the status line shown under the
PC's name (buffer, dropouts, recovered), the phone and headphone models, and how the PC is connected.

Good places to start: per-app capture, choosing the output device, phone microphone to PC,
encryption, and a Quick Settings tile.

## License

[MIT with the Commons Clause](LICENSE). You may use, change and share Speedy Audio for free, but you may
not sell it, or sell a product or service whose value comes mainly from it. Keep the license notice
in copies.

Speedy Audio is not affiliated with AudioRelay.
