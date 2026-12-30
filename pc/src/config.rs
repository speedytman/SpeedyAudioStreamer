//! Settings file: this PC's identity and the phones the user has allowed.

use crate::protocol::{clean_name, Token};
use std::collections::HashMap;
use std::path::PathBuf;
use std::{fs, io};

pub struct Config {
    pub id: u64,
    pub approved: HashMap<Token, String>,
}

fn path() -> PathBuf {
    let base = std::env::var_os("APPDATA").map_or_else(std::env::temp_dir, PathBuf::from);
    base.join("SpeedyAudio").join("config.txt")
}

fn parse(text: &str) -> Option<Config> {
    let mut id = None;
    let mut approved = HashMap::new();
    for line in text.lines() {
        if let Some(hex) = line.strip_prefix("id ") {
            id = u64::from_str_radix(hex.trim(), 16).ok();
        } else if let Some((hex, name)) = line.strip_prefix("phone ").and_then(|l| l.split_once(' ')) {
            if let Ok(token) = u128::from_str_radix(hex, 16) {
                approved.insert(token.to_be_bytes(), clean_name(name.as_bytes()));
            }
        }
    }
    Some(Config { id: id?, approved })
}

fn format(config: &Config) -> String {
    let mut text = format!("id {:016x}\n", config.id);
    for (token, name) in &config.approved {
        text += &format!("phone {:032x} {name}\n", u128::from_be_bytes(*token));
    }
    text
}

pub fn load() -> Config {
    fs::read_to_string(path()).ok().and_then(|t| parse(&t)).unwrap_or_else(|| {
        let mut id = [0; 8];
        getrandom::fill(&mut id).expect("no system randomness");
        let config = Config { id: u64::from_le_bytes(id), approved: HashMap::new() };
        let _ = save(&config);
        config
    })
}

pub fn save(config: &Config) -> io::Result<()> {
    let path = path();
    fs::create_dir_all(path.parent().unwrap())?;
    fs::write(path, format(config))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trips() {
        let approved = HashMap::from([([3; 16], "My phone".to_string())]);
        let back = parse(&format(&Config { id: 42, approved: approved.clone() })).unwrap();
        assert_eq!((back.id, back.approved), (42, approved));
    }
}
