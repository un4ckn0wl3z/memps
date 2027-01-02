//! trainer.elf without its contents, as memps is released with it: everything that runs on the console. A newer
//! one is taken from GitHub, so new ways to draw the menu only have to be written in memps.
use crate::{conf, net};
use anyhow::{Result, anyhow, bail};
use serde::Deserialize;
use sha2::{Digest, Sha256};
use std::{fs, path::PathBuf};

const REPO: &str = "un4ckn0wl3z/memps";
const FILE: &str = "trainer-blank.elf";
const MARK: &[u8] = b"MEMPS-TRAINER-DATA-1";
const ROOM: usize = 256 * 1024;
static OWN: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/trainer.elf"));

fn number(v: &str) -> Option<(u32, u32, u32, u32)> {
    let (v, beta) = match v.trim_start_matches('v').split_once("-beta.") { Some((v, b)) => (v, b.parse().ok()?), None => (v.trim_start_matches('v'), u32::MAX) };
    let mut p = v.split('.').map(|x| x.parse().ok());
    let n = (p.next()??, p.next()??, p.next()??, beta);
    p.next().is_none().then_some(n)
}

fn dir() -> PathBuf { conf::data_dir().join("engine") }

/// The newest there is here, and its version.
pub fn here() -> (String, Option<Vec<u8>>) {
    let own = env!("APP_VERSION").to_string();
    let mut l: Vec<_> = fs::read_dir(dir()).into_iter().flatten().flatten().filter_map(|e| { let v = e.file_name().to_str()?.strip_suffix(".elf")?.to_string(); Some((number(&v)?, v)) }).filter(|(n, _)| OWN.is_empty() || Some(*n) > number(&own)).collect();
    l.sort();
    while let Some((_, v)) = l.pop() {
        if let Ok(b) = fs::read(dir().join(format!("{v}.elf"))) && place(&b).is_ok() { return (v, Some(b)); }
    }
    (own, (!OWN.is_empty()).then(|| OWN.to_vec()))
}

#[derive(Deserialize)]
struct Release { tag_name: String, assets: Vec<Asset> }
#[derive(Deserialize)]
struct Asset { name: String }

/// Asks GitHub for a newer one. What it says is only for the user to know.
pub async fn update() -> Result<String> {
    let (have, b) = here();
    let Some(r) = net::get(&net::api(&format!("repos/{REPO}/releases/latest")), 4 << 20).await? else { bail!("memps has no release yet.") };
    let r: Release = serde_json::from_slice(&r)?;
    let v = r.tag_name.trim_start_matches('v').to_string();
    let new = number(&v).ok_or_else(|| anyhow!("unknown version {v}"))?;
    if b.is_some() && number(&have).is_some_and(|h| h >= new) || !r.assets.iter().any(|a| a.name == FILE) { return Ok(have); }
    let at = |f: &str| std::env::var("PSCMG_GITHUB").unwrap_or("https://github.com".into()) + &format!("/{REPO}/releases/download/{}/{f}", r.tag_name);
    let gone = || anyhow!("The release isn't complete. Try again later.");
    let sums = String::from_utf8(net::get(&at("SHA256SUMS"), 1 << 20).await?.ok_or_else(gone)?)?;
    let elf = net::get(&at(FILE), 64 << 20).await?.ok_or_else(gone)?;
    let is: String = Sha256::digest(&elf).iter().map(|x| format!("{x:02x}")).collect();
    if !sums.lines().any(|l| l.split_whitespace().eq([is.as_str(), FILE])) { bail!("The new menu engine came damaged and wasn't used."); }
    if place(&elf).is_err() { bail!("memps {v} needs a newer version of this app."); }
    conf::write(&dir().join(format!("{v}.elf")), &elf)?;
    Ok(v)
}

fn place(elf: &[u8]) -> Result<usize> {
    if !elf.starts_with(b"\x7fELF") { bail!("this isn't an ELF file"); }
    let at = elf.windows(MARK.len()).position(|w| w == MARK).ok_or_else(|| anyhow!("it has no place for cheats"))?;
    if elf.len() < at + 24 + ROOM || elf[at + 20..at + 24 + ROOM].iter().any(|b| *b != 0) { bail!("its place for cheats isn't empty"); }
    Ok(at)
}

pub fn fill(mut elf: Vec<u8>, text: &str) -> Result<Vec<u8>> {
    let at = place(&elf)?;
    if text.len() >= ROOM { bail!("That is too much for one menu. Untick something."); }
    elf[at + 20..at + 24].copy_from_slice(&(text.len() as u32).to_le_bytes());
    elf[at + 24..at + 24 + text.len()].copy_from_slice(text.as_bytes());
    Ok(elf)
}

#[cfg(test)]
mod tests {
    use super::*;
    fn blank() -> Vec<u8> { let mut b = b"\x7fELF....".to_vec(); b.extend(MARK); b.extend(vec![0; 4 + ROOM]); b.push(9); b }
    #[test]
    fn fills() {
        let b = fill(blank(), "info a=1\ncheat b").unwrap();
        assert_eq!((&b[28..32], &b[32..48], b.len()), (&[16, 0, 0, 0][..], &b"info a=1\ncheat b"[..], blank().len()));
        assert!(fill(b, "x").is_err() && fill(b"MZ".to_vec(), "x").is_err() && fill(blank(), &"x".repeat(ROOM)).is_err());
    }
    #[test]
    fn versions() {
        assert!(number("v0.15.0") > number("0.15.0-beta.12") && number("0.15.0-beta.12") > number("0.15.0-beta.2") && number("0.15.0-beta.1") > number("0.14.9"));
        assert!(number("1.2").is_none() && number("1.2.3.4").is_none() && number("../x").is_none());
    }
    #[test]
    fn own() { if !OWN.is_empty() { place(OWN).unwrap(); } }
}
