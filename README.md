# Speedy Audio

Streams everything a Windows PC plays to an Android phone over your own network, with low delay.

- **Several PCs at once**, mixed together, each with its own volume.
- **Plays alongside other phone apps**: it never pauses your music, videos or games.
- **Mute and Stop in the notification.**
- **Connects by itself.** PCs are found automatically, and the phone reconnects after the PC
  restarts, changes address, or drops off the network.
- **Built against dropouts.** Lost packets are requested again before they are due to play, and
  the buffer continuously resizes to suit your Wi-Fi.
- Uncompressed 48 kHz 16-bit stereo (about 1.7 Mbit/s). No ads, accounts or internet use.

## Install

Every push builds both apps. On GitHub open **Actions**, pick the latest **Build** run, and
download the files under *Artifacts*.

1. **PC** (Windows 10 or 11): run `speedy-audio.exe`. It has no window, only a green icon in the
   notification area. Windows may warn about an unknown publisher (*More info → Run anyway*), and
   its firewall will ask for access: allow **private networks**.
2. **Phone** (Android 10 or newer): open `app-release.apk` and allow installing it.
3. Open the phone app, tap **Connect** next to your PC, and click **Yes** on the PC. That is only
   needed once.

## Tips

- **Delay with Bluetooth.** Bluetooth headphones add their own delay, often 100–250 ms, after the
  audio leaves this app. For games, choose *Low delay*, turn on the headphones' game or
  low-latency mode, and enable LE Audio if both devices have it. Wired headphones are fastest.
- **Dropouts.** Use 5 GHz or 6 GHz Wi-Fi: 2.4 GHz shares its band with Bluetooth. Otherwise choose
  *Balanced* or *Smooth*.
- **Audio stops with the screen off.** Set the app's battery usage to *Unrestricted*.
- **PC not found.** Check that Windows treats your network as *Private* and allows the app through
  its firewall, or use *Add by IP address*; the address is in the tray icon's menu.
- **Silencing the PC's speakers.** Mute the PC as usual; on most sound devices the phone keeps playing.
- The PC may not go to sleep by itself while a phone is connected.
- Audio is not encrypted, so use it on networks you trust.

## Code

- `pc/`: Rust. `cargo build --release`; `cargo test`.
- `android/`: Kotlin and Compose, with a C++ engine in `app/src/main/cpp`.
  `./gradlew assembleRelease`.
- `docs/PROTOCOL.md`: what is sent over the network.
- `android/app/src/main/cpp/test/e2e.cpp` plays the real PC server through a simulated bad network
  into the real phone engine and counts glitches. On Linux:

  ```bash
  cd android/app/src/main/cpp
  g++ -std=c++17 -O2 stream.cpp client.cpp test/e2e.cpp -pthread -o /tmp/e2e
  (cd ../../../../../pc && cargo run -- --test tone 21001) &
  /tmp/e2e 1 2 30 100 30 21001   # balanced, 2% loss, 30 ms jitter, 100 ppm clock skew, 30 s
  ```
