//! Asks Windows to tag our traffic as voice, so Wi-Fi access points that honour
//! the tag send it ahead of downloads. Best effort: failure changes nothing.

use std::net::{SocketAddr, UdpSocket};
use std::os::windows::io::AsRawSocket;
use std::sync::OnceLock;
use windows::Win32::Foundation::HANDLE;
use windows::Win32::NetworkManagement::QoS::*;
use windows::Win32::Networking::WinSock::{SOCKADDR, SOCKADDR_IN, SOCKET};

pub fn prioritize(socket: &UdpSocket, to: SocketAddr) {
    static QOS: OnceLock<Option<usize>> = OnceLock::new();
    let handle = QOS.get_or_init(|| unsafe {
        let version = QOS_VERSION { MajorVersion: 1, MinorVersion: 0 };
        let mut handle = HANDLE::default();
        QOSCreateHandle(&version, &mut handle).as_bool().then_some(handle.0 as usize)
    });
    let (Some(handle), SocketAddr::V4(v4)) = (handle, to) else { return };
    let addr = SOCKADDR_IN::from(v4);
    let mut flow = 0;
    unsafe {
        let _ = QOSAddSocketToFlow(
            HANDLE(*handle as _),
            SOCKET(socket.as_raw_socket() as usize),
            Some(&addr as *const _ as *const SOCKADDR),
            QOSTrafficTypeVoice,
            Some(QOS_NON_ADAPTIVE_FLOW),
            &mut flow,
        );
    }
}
