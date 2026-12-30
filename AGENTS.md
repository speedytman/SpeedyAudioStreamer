# Guide for AI agents and new contributors

Speedy Audio streams Windows PC audio to Android over UDP. Read `README.md` for the architecture, a
"where to change things" table, and the build and test commands. This file holds what the code
alone does not make obvious.

Priorities, in order: no dropouts, low delay, connecting without effort, small and simple code.

## Rules

- **Protocol changes touch three places:** `pc/src/protocol.rs`, `android/app/src/main/cpp/client.cpp`
  and `docs/PROTOCOL.md`. Old and new versions meet in the wild; for an incompatible change, change
  the `SAS1` magic.
- **Never block the audio thread.** `Client::render`, `Stream::mixInto` and everything they call must not
  lock, allocate, log or do I/O. They share data with the network thread only through atomics and
  tagged slots. `stream.h` marks which thread owns each field.
- **Keep packets under 1472 bytes**, so they are never fragmented.
- **Never send audio to an unapproved phone.** `--test` mode approves everyone and must stay opt-in.
- **Treat network input as hostile:** bounds-check it and clean names before showing or storing them.
- **`Hub.kt` runs on the main thread only.** `snapshot()` returns bytes, not a Java string, because JNI
  strings abort on emoji.
- **Do not request audio focus or add a media session.** Playing alongside other apps depends on it.
- **Keep `stream.cpp` and `client.cpp` free of Android headers**, so the simulator can run on a desktop.
  Android-only code belongs in `output.h` and `jni.cpp`.
- **`Mode` is defined in both** `stream.h` and `Hub.kt`; the order must match.
- **Never commit or print signing keys.** The official key exists only in repository secrets and the owner's
  backup. Replacing it forces every user to uninstall before updating.

## Before you finish

- PC change: `cargo test` and a Windows build. `capture.rs`, `tray.rs`, `qos.rs` and `config.rs` are
  compiled only for Windows, so a Linux `cargo build` does not check them.
- Engine change: run the simulator in `README.md` on a clean network (`0 0 0 0 30`) and a bad one
  (`1 2 5 100 30`). Also run it built with `-fsanitize=address,undefined`.
- Android change: `./gradlew assembleRelease lintRelease`.
- Say plainly what you could not test. Real loopback capture needs Windows (Wine 9 lacks it), and
  Bluetooth delay needs a real phone.
