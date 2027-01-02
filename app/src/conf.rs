//! Settings, in the user's own profile.
use serde::{Deserialize, Serialize, de::DeserializeOwned};
use std::path::{Path, PathBuf};

/// As memps itself begins with.
pub const USUAL: [&str; 3] = ["TeeKay87/HEN-Cheats-Collection", "etaHEN/PS5_Cheats", "GoldHEN/GoldHEN_Cheat_Repository"];

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Conf {
    /// Collections on GitHub: owner/name, or owner/name@branch.
    pub sources: Vec<String>,
    /// The PS5's address, for Send.
    pub ps5: String,
    pub port: u16,
}

impl Default for Conf {
    fn default() -> Self {
        Conf { sources: USUAL.map(String::from).to_vec(), ps5: String::new(), port: 9021 }
    }
}

pub fn data_dir() -> PathBuf {
    match std::env::var_os("PSCMG_DATA") {
        Some(d) => d.into(),
        None => dirs::config_dir().unwrap_or_default().join("PS Cheat Menu Generator"),
    }
}

pub fn load<T: DeserializeOwned>(name: &str) -> Option<T> {
    serde_json::from_slice(&std::fs::read(data_dir().join(name)).ok()?).ok()
}

pub fn save<T: Serialize>(name: &str, v: &T) -> anyhow::Result<()> {
    write(&data_dir().join(name), &serde_json::to_vec(v)?)
}

/// Whole or not at all.
pub fn write(path: &Path, b: &[u8]) -> anyhow::Result<()> {
    if let Some(d) = path.parent() {
        std::fs::create_dir_all(d)?;
    }
    let tmp = path.with_extension("tmp");
    std::fs::write(&tmp, b)?;
    std::fs::rename(&tmp, path)?;
    Ok(())
}
