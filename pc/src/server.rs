//! Client bookkeeping and packet sending. Knows nothing about Windows audio.

use crate::protocol::{self as proto, Access, Request, Token, SAMPLES};
use std::collections::{HashMap, HashSet, VecDeque};
use std::io;
use std::net::{SocketAddr, UdpSocket};
use std::sync::{Arc, Condvar, Mutex, MutexGuard};
use std::time::{Duration, Instant};

/// Sent packets kept for retransmission: 1.28 s.
const HISTORY: usize = 256;
const CLIENT_TIMEOUT: Duration = Duration::from_secs(5);
const MAX_CLIENTS: usize = 8;

/// Called when an unknown phone wants to listen. Must not block.
pub type Ask = Box<dyn Fn(&Arc<Server>, Token, &str, SocketAddr) + Send + Sync>;

struct Client {
    token: Token,
    name: String,
    seen: Instant,
}

#[derive(Default)]
struct State {
    clients: HashMap<SocketAddr, Client>,
    approved: HashMap<Token, String>,
    denied: HashSet<Token>,
    /// The one phone the user is currently being asked about.
    asking: Option<Token>,
    history: VecDeque<(u32, Arc<Vec<u8>>)>,
    next_seq: u32,
    partial: Vec<i16>,
}

pub struct Server {
    socket: UdpSocket,
    id: u64,
    stream: u32,
    name: String,
    ask: Ask,
    state: Mutex<State>,
    clients_changed: Condvar,
}

impl Server {
    pub fn new(
        port: u16,
        id: u64,
        name: String,
        approved: HashMap<Token, String>,
        ask: Ask,
    ) -> io::Result<Arc<Self>> {
        let socket = UdpSocket::bind(("0.0.0.0", port))?;
        socket.set_read_timeout(Some(Duration::from_millis(500)))?;
        let mut stream = [0; 4];
        getrandom::fill(&mut stream).map_err(io::Error::other)?;
        Ok(Arc::new(Self {
            socket,
            id,
            stream: u32::from_le_bytes(stream),
            name,
            ask,
            state: Mutex::new(State { approved, ..Default::default() }),
            clients_changed: Condvar::new(),
        }))
    }

    fn state(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap()
    }

    /// Receive loop; runs for the life of the process.
    pub fn run(self: &Arc<Self>) {
        let mut buf = [0; 1500];
        loop {
            match self.socket.recv_from(&mut buf) {
                Ok((n, from)) => {
                    if let Some(request) = proto::parse(&buf[..n]) {
                        self.handle(request, from);
                    }
                }
                Err(e) if matches!(e.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut) => {}
                // Windows reports an unreachable phone as an error on the next receive.
                Err(_) => std::thread::sleep(Duration::from_millis(1)),
            }
            self.drop_clients(|c| c.seen.elapsed() > CLIENT_TIMEOUT);
        }
    }

    fn handle(self: &Arc<Self>, request: Request, from: SocketAddr) {
        match request {
            Request::Discover => self.send(&proto::announce(self.id, &self.name), from),
            Request::Hello { token, name } => {
                let access = self.hello(token, &name, from);
                self.send(&proto::status(self.id, access, self.stream, &self.name), from);
            }
            Request::Nack { stream, seqs } if stream == self.stream => {
                let found: Vec<_> = {
                    let st = self.state();
                    let first = st.history.front().map_or(0, |p| p.0);
                    if !st.clients.contains_key(&from) {
                        return;
                    }
                    seqs.iter()
                        .filter_map(|s| st.history.get(s.checked_sub(first)? as usize))
                        .map(|(_, packet)| packet.clone())
                        .collect()
                };
                for packet in found {
                    self.send(&packet, from);
                }
            }
            Request::Nack { .. } => {}
            Request::Bye { token } => self.drop_clients(|c| c.token == token),
        }
    }

    fn hello(self: &Arc<Self>, token: Token, name: &str, from: SocketAddr) -> Access {
        let mut st = self.state();
        if st.denied.contains(&token) {
            return Access::Denied;
        }
        if !st.approved.contains_key(&token) {
            if st.asking.is_none() {
                st.asking = Some(token);
                drop(st);
                (self.ask)(self, token, name, from);
            }
            return Access::Pending;
        }
        let is_new = !st.clients.contains_key(&from);
        if is_new {
            // The same phone on a new address replaces its old entry.
            st.clients.retain(|_, c| c.token != token);
            if st.clients.len() >= MAX_CLIENTS {
                return Access::Full;
            }
        }
        st.clients.insert(from, Client { token, name: name.into(), seen: Instant::now() });
        drop(st);
        if is_new {
            #[cfg(windows)]
            crate::qos::prioritize(&self.socket, from);
            self.clients_changed.notify_all();
        }
        Access::Streaming
    }

    /// The user's answer for the phone passed to `ask`.
    pub fn decide(&self, token: Token, name: &str, allow: bool) {
        let mut st = self.state();
        st.asking = None;
        if allow {
            st.approved.insert(token, name.into());
        } else {
            st.denied.insert(token);
        }
    }

    pub fn approved(&self) -> HashMap<Token, String> {
        self.state().approved.clone()
    }

    pub fn forget_phones(&self) {
        let mut st = self.state();
        st.approved.clear();
        st.denied.clear();
        st.clients.clear();
    }

    pub fn client_names(&self) -> Vec<String> {
        self.state().clients.values().map(|c| c.name.clone()).collect()
    }

    pub fn has_clients(&self) -> bool {
        !self.state().clients.is_empty()
    }

    pub fn wait_for_clients(&self) {
        let st = self.state();
        drop(self.clients_changed.wait_while(st, |s| s.clients.is_empty()).unwrap());
    }

    /// Takes interleaved 48 kHz stereo and sends it in 5 ms packets.
    pub fn push(&self, samples: &[i16]) {
        let mut out = Vec::new();
        let targets: Vec<SocketAddr> = {
            let mut st = self.state();
            st.partial.extend_from_slice(samples);
            let mut partial = std::mem::take(&mut st.partial);
            let whole = partial.len() / SAMPLES * SAMPLES;
            for chunk in partial[..whole].chunks_exact(SAMPLES) {
                let seq = st.next_seq;
                st.next_seq = seq.wrapping_add(1);
                let packet = Arc::new(proto::audio(self.stream, seq, chunk));
                st.history.push_back((seq, packet.clone()));
                if st.history.len() > HISTORY {
                    st.history.pop_front();
                }
                out.push(packet);
            }
            partial.drain(..whole);
            st.partial = partial;
            st.clients.keys().copied().collect()
        };
        for packet in &out {
            for &to in &targets {
                self.send(packet, to);
            }
        }
    }

    fn drop_clients(&self, gone: impl Fn(&Client) -> bool) {
        self.state().clients.retain(|_, c| !gone(c));
    }

    fn send(&self, packet: &[u8], to: SocketAddr) {
        // A lost packet is recovered by the phone; an unreachable phone times out.
        let _ = self.socket.send_to(packet, to);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn server(approved: bool) -> (Arc<Server>, UdpSocket, SocketAddr) {
        let mut phones = HashMap::new();
        if approved {
            phones.insert([1; 16], "phone".into());
        }
        let s = Server::new(0, 9, "pc".into(), phones, Box::new(|_, _, _, _| {})).unwrap();
        let phone = UdpSocket::bind("127.0.0.1:0").unwrap();
        phone.set_read_timeout(Some(Duration::from_millis(200))).unwrap();
        let addr = phone.local_addr().unwrap();
        (s, phone, addr)
    }

    fn recv(phone: &UdpSocket) -> Option<Vec<u8>> {
        let mut b = [0; 1500];
        phone.recv(&mut b).ok().map(|n| b[..n].to_vec())
    }

    #[test]
    fn unknown_phone_gets_no_audio_until_approved() {
        let (s, phone, addr) = server(false);
        assert_eq!(s.hello([1; 16], "p", addr), Access::Pending);
        s.push(&[5; SAMPLES]);
        assert!(recv(&phone).is_none());
        s.decide([1; 16], "p", true);
        assert_eq!(s.hello([1; 16], "p", addr), Access::Streaming);
        s.push(&[5; SAMPLES]);
        assert_eq!(recv(&phone).unwrap()[4], 5);
    }

    #[test]
    fn denied_phone_stays_denied() {
        let (s, _phone, addr) = server(false);
        s.hello([1; 16], "p", addr);
        s.decide([1; 16], "p", false);
        assert_eq!(s.hello([1; 16], "p", addr), Access::Denied);
        assert!(!s.has_clients());
    }

    #[test]
    fn nack_resends_the_same_packet_only_to_clients() {
        let (s, phone, addr) = server(true);
        let nack = || Request::Nack { stream: s.stream, seqs: vec![1, 9999] };
        s.push(&[5; SAMPLES * 3]);
        s.handle(nack(), addr);
        assert!(recv(&phone).is_none());
        s.hello([1; 16], "p", addr);
        s.handle(nack(), addr);
        assert_eq!(recv(&phone).unwrap(), proto::audio(s.stream, 1, &[5; SAMPLES]));
        assert!(recv(&phone).is_none());
    }

    #[test]
    fn odd_sized_input_becomes_whole_packets() {
        let (s, phone, addr) = server(true);
        s.hello([1; 16], "p", addr);
        s.push(&[5; SAMPLES / 2]);
        assert!(recv(&phone).is_none());
        s.push(&[5; SAMPLES]);
        assert!(recv(&phone).is_some());
        assert_eq!(s.state().partial.len(), SAMPLES / 2);
    }
}
