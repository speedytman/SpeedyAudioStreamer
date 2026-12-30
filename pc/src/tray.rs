//! The whole Windows UI: a tray icon, its menu, and the "allow this phone?" prompt.

use crate::server::Server;
use crate::{capture, config, protocol};
use std::net::UdpSocket;
use std::sync::Arc;
use tray_icon::menu::{CheckMenuItem, Menu, MenuEvent, MenuItem, PredefinedMenuItem};
use tray_icon::{Icon, TrayIconBuilder};
use windows::core::{w, HSTRING, PCWSTR};
use windows::Win32::System::Registry::*;
use windows::Win32::UI::WindowsAndMessaging::*;

const RUN_KEY: PCWSTR = w!("Software\\Microsoft\\Windows\\CurrentVersion\\Run");
const RUN_NAME: PCWSTR = w!("SpeedyAudio");

fn message(text: &str, style: MESSAGEBOX_STYLE) -> MESSAGEBOX_RESULT {
    unsafe { MessageBoxW(None, &HSTRING::from(text), w!("Speedy Audio"), style | MB_SETFOREGROUND | MB_TOPMOST) }
}

fn save(server: &Server, id: u64) {
    if let Err(e) = config::save(&config::Config { id, approved: server.approved() }) {
        message(&format!("Could not save settings: {e}"), MB_ICONWARNING);
    }
}

fn starts_with_windows() -> bool {
    unsafe { RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME, RRF_RT_REG_SZ, None, None, None) }.is_ok()
}

fn set_start_with_windows(on: bool) {
    let result = if on {
        let exe = std::env::current_exe().unwrap_or_default();
        let value: Vec<u16> = format!("\"{}\"\0", exe.display()).encode_utf16().collect();
        unsafe {
            RegSetKeyValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME, REG_SZ.0, Some(value.as_ptr() as _), value.len() as u32 * 2)
        }
    } else {
        unsafe { RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME) }
    };
    if result.is_err() {
        message("Could not change the startup setting.", MB_ICONWARNING);
    }
}

/// Address to type into the phone if discovery fails. Sends nothing.
fn local_ip() -> String {
    UdpSocket::bind("0.0.0.0:0")
        .and_then(|s| s.connect("192.0.2.1:9").and_then(|_| s.local_addr()))
        .map_or("unknown".into(), |a| a.ip().to_string())
}

/// A green disc with three white level bars.
fn icon() -> Icon {
    let size = 32i32;
    let mut rgba = Vec::new();
    for y in 0..size {
        for x in 0..size {
            let (dx, dy) = (2 * x - size + 1, 2 * y - size + 1);
            let bar = [(8, 5), (14, 9), (20, 6)]
                .iter()
                .any(|&(left, half)| (left..left + 4).contains(&x) && (y - 16).abs() < half);
            rgba.extend(match (bar, dx * dx + dy * dy < size * size) {
                (true, _) => [255, 255, 255, 255],
                (_, true) => [22, 140, 90, 255],
                _ => [0; 4],
            });
        }
    }
    Icon::from_rgba(rgba, size as u32, size as u32).expect("valid icon")
}

pub fn run() {
    let settings = config::load();
    let id = settings.id;
    let name = std::env::var("COMPUTERNAME").unwrap_or("Windows PC".into());
    let ask = Box::new(move |server: &Arc<Server>, token, name: &str, from: std::net::SocketAddr| {
        let (server, name) = (server.clone(), name.to_string());
        std::thread::spawn(move || {
            let text = format!("Let \"{name}\" ({}) listen to this PC's audio?\n\nYou will only be asked once for this phone.", from.ip());
            let allow = message(&text, MB_YESNO | MB_ICONQUESTION) == IDYES;
            server.decide(token, &name, allow);
            if allow {
                save(&server, id);
            }
        });
    });
    let server = match Server::new(protocol::PORT, id, name, settings.approved, ask) {
        Ok(s) => s,
        Err(e) => {
            message(&format!("Could not open UDP port {}. Speedy Audio may already be running.\n\n{e}", protocol::PORT), MB_ICONERROR);
            return;
        }
    };
    let s = server.clone();
    std::thread::spawn(move || s.run());
    let s = server.clone();
    std::thread::spawn(move || capture::run(&s));

    let status = MenuItem::new("", false, None);
    let address = MenuItem::new("", false, None);
    let startup = CheckMenuItem::new("Start with Windows", true, starts_with_windows(), None);
    let forget = MenuItem::new("Forget all phones", true, None);
    let quit = MenuItem::new("Quit", true, None);
    let menu = Menu::new();
    menu.append_items(&[
        &status,
        &address,
        &PredefinedMenuItem::separator(),
        &startup,
        &forget,
        &PredefinedMenuItem::separator(),
        &quit,
    ])
    .expect("menu");
    let tray = TrayIconBuilder::new()
        .with_menu(Box::new(menu))
        .with_icon(icon())
        .build()
        .expect("tray icon");

    unsafe { SetTimer(None, 0, 1000, None) };
    let mut shown = None;
    let mut msg = MSG::default();
    loop {
        let current = (server.client_names(), local_ip());
        if shown.as_ref() != Some(&current) {
            let text = match current.0.as_slice() {
                [] => "Waiting for a phone".to_string(),
                names => format!("Streaming to {}", names.join(", ")),
            };
            status.set_text(&text);
            address.set_text(format!("This PC: {}", current.1));
            // Windows cuts tooltips at 127 characters.
            let tip: String = format!("Speedy Audio: {text}").chars().take(120).collect();
            let _ = tray.set_tooltip(Some(tip));
            shown = Some(current);
        }
        if !unsafe { GetMessageW(&mut msg, None, 0, 0) }.as_bool() {
            return;
        }
        unsafe {
            let _ = TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        while let Ok(event) = MenuEvent::receiver().try_recv() {
            if event.id == quit.id() {
                return;
            } else if event.id == startup.id() {
                set_start_with_windows(startup.is_checked());
                startup.set_checked(starts_with_windows());
            } else if event.id == forget.id() {
                server.forget_phones();
                save(&server, id);
            }
        }
    }
}
