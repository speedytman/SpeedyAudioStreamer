#![cfg_attr(windows, windows_subsystem = "windows")]

#[cfg(windows)]
mod capture;
#[cfg(windows)]
mod config;
mod protocol;
#[cfg(windows)]
mod qos;
mod server;
#[cfg(windows)]
mod tray;

use server::Server;
use std::time::{Duration, Instant};

/// Development mode: `speedy-audio --test tone|capture [port]` runs without UI and
/// allows every phone that asks, so it must never be the default.
fn test_mode(source: &str, port: u16) {
    let ask = Box::new(|s: &std::sync::Arc<Server>, token, name: &str, _| s.decide(token, name, true));
    let server = Server::new(port, port as u64, format!("test-{port}"), Default::default(), ask).expect("bind");
    let s = server.clone();
    std::thread::spawn(move || s.run());
    #[cfg(windows)]
    if source == "capture" {
        capture::run(&server);
    }
    assert_eq!(source, "tone");
    // 10 ms bursts of 440 Hz, the same rhythm as WASAPI.
    let start = Instant::now();
    for block in 0u64.. {
        let samples: Vec<i16> = (0..480)
            .map(|i| (block * 480 + i) as f64 * 440.0 / 48_000.0 * std::f64::consts::TAU)
            .flat_map(|phase| [(phase.sin() * 12_000.0) as i16; 2])
            .collect();
        server.push(&samples);
        let due = Duration::from_millis((block + 1) * 10);
        std::thread::sleep(due.saturating_sub(start.elapsed()));
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.get(1).is_some_and(|a| a == "--test") {
        let port = args.get(3).and_then(|p| p.parse().ok()).unwrap_or(protocol::PORT);
        return test_mode(args.get(2).map_or("tone", |s| s), port);
    }
    #[cfg(windows)]
    tray::run();
    #[cfg(not(windows))]
    eprintln!("Speedy Audio streams from Windows. For development: --test tone [port]");
}
