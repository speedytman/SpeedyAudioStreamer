//! Wire format. See docs/PROTOCOL.md. Everything is little endian.

pub const PORT: u16 = 45990;
pub const RATE: u32 = 48_000;
/// 5 ms of audio per packet, which keeps a packet inside one Ethernet frame.
pub const FRAMES: usize = 240;
pub const SAMPLES: usize = FRAMES * 2;

const MAGIC: [u8; 4] = *b"SAS1";
pub const MAX_NAME: usize = 40;

pub type Token = [u8; 16];

#[derive(Debug, PartialEq)]
pub enum Request {
    Discover,
    Hello { token: Token, name: String },
    Nack { stream: u32, seqs: Vec<u32> },
    Bye { token: Token },
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Access {
    Pending = 0,
    Denied = 1,
    Streaming = 2,
    Full = 3,
}

fn take<'a>(b: &mut &'a [u8], n: usize) -> Option<&'a [u8]> {
    if b.len() < n {
        return None;
    }
    let (head, tail) = b.split_at(n);
    *b = tail;
    Some(head)
}

fn take_u32(b: &mut &[u8]) -> Option<u32> {
    Some(u32::from_le_bytes(take(b, 4)?.try_into().ok()?))
}

/// Names come from the network and are shown in dialogs and the config file.
pub fn clean_name(raw: &[u8]) -> String {
    let name: String = String::from_utf8_lossy(raw)
        .chars()
        .filter(|c| !c.is_control())
        .take(MAX_NAME)
        .collect();
    let name = name.trim();
    if name.is_empty() { "Unnamed".into() } else { name.into() }
}

pub fn parse(mut b: &[u8]) -> Option<Request> {
    let b = &mut b;
    if take(b, 4)? != MAGIC {
        return None;
    }
    match take(b, 1)?[0] {
        1 => Some(Request::Discover),
        3 => {
            let token = take(b, 16)?.try_into().ok()?;
            let len = take(b, 1)?[0] as usize;
            Some(Request::Hello { token, name: clean_name(take(b, len)?) })
        }
        6 => {
            let stream = take_u32(b)?;
            let count = take(b, 1)?[0] as usize;
            let seqs = (0..count).map(|_| take_u32(b)).collect::<Option<_>>()?;
            Some(Request::Nack { stream, seqs })
        }
        7 => Some(Request::Bye { token: take(b, 16)?.try_into().ok()? }),
        _ => None,
    }
}

fn header(kind: u8) -> Vec<u8> {
    let mut v = Vec::with_capacity(13 + SAMPLES * 2);
    v.extend(MAGIC);
    v.push(kind);
    v
}

fn put_name(v: &mut Vec<u8>, name: &str) {
    let mut end = name.len().min(255);
    while !name.is_char_boundary(end) {
        end -= 1;
    }
    v.push(end as u8);
    v.extend(&name.as_bytes()[..end]);
}

pub fn announce(server_id: u64, name: &str) -> Vec<u8> {
    let mut v = header(2);
    v.extend(server_id.to_le_bytes());
    put_name(&mut v, name);
    v
}

pub fn status(server_id: u64, access: Access, stream: u32, name: &str) -> Vec<u8> {
    let mut v = header(4);
    v.extend(server_id.to_le_bytes());
    v.push(access as u8);
    v.extend(stream.to_le_bytes());
    put_name(&mut v, name);
    v
}

/// A packet with no samples after the header stands for 5 ms of silence.
pub fn audio(stream: u32, seq: u32, samples: &[i16]) -> Vec<u8> {
    let mut v = header(5);
    v.extend(stream.to_le_bytes());
    v.extend(seq.to_le_bytes());
    if samples.iter().any(|&s| s != 0) {
        for s in samples {
            v.extend(s.to_le_bytes());
        }
    }
    v
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_hello_and_cleans_name() {
        let mut p = b"SAS1\x03".to_vec();
        p.extend([7u8; 16]);
        p.push(6);
        p.extend(b"My\nPix");
        assert_eq!(parse(&p), Some(Request::Hello { token: [7; 16], name: "MyPix".into() }));
    }

    #[test]
    fn truncated_packets_are_rejected() {
        let mut hello = b"SAS1\x03".to_vec();
        hello.extend([7u8; 16]);
        hello.extend([3, b'a', b'b', b'c']);
        let mut nack = b"SAS1\x06".to_vec();
        nack.extend([1, 0, 0, 0, 2, 5, 0, 0, 0, 6, 0, 0, 0]);
        for full in [hello, nack] {
            assert!(parse(&full).is_some());
            for n in 0..full.len() {
                assert_eq!(parse(&full[..n]), None, "length {n}");
            }
        }
    }

    #[test]
    fn silence_is_header_only_and_audio_fits_mtu() {
        assert_eq!(audio(1, 2, &[0; SAMPLES]).len(), 13);
        assert!(audio(1, 2, &[1; SAMPLES]).len() <= 1472);
    }
}
