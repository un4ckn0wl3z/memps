//! The collections of cheat files on GitHub: what is in them, kept on this PC so that it can be searched at once.
use crate::{conf, net};
use anyhow::{Result, anyhow, bail};
use serde::{Deserialize, Serialize};
use std::{cmp::Ordering, collections::HashMap, time::{SystemTime, UNIX_EPOCH}};

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
pub struct List { pub at: u64, pub files: Vec<(String, String)> } // path, name of the game or nothing

#[derive(Clone, Debug, PartialEq)]
pub struct File { pub source: String, pub path: String, pub version: String, pub kind: String }
#[derive(Clone, Debug, PartialEq)]
pub struct Game { pub id: String, pub name: String, pub files: Vec<File> }

impl File { pub fn name(&self) -> &str { self.path.rsplit('/').next().unwrap_or(&self.path) } }
impl Game { pub fn console(&self) -> &'static str { if self.id.starts_with("PPSA") { "PS5" } else { "PS4" } } }

fn kept(source: &str) -> String { format!("lists/{}.json", source.replace(['/', '@'], "~")) }
pub fn here(source: &str) -> Option<List> { conf::load(&kept(source)) }
pub fn forget(source: &str) { let _ = std::fs::remove_file(conf::data_dir().join(kept(source))); }

/// owner/name or owner/name@branch, out of whatever was pasted.
pub fn source(text: &str) -> Option<String> {
    let t = text.trim().trim_start_matches("https://").trim_start_matches("http://").trim_start_matches("www.").trim_start_matches("github.com/").trim_end_matches('/');
    let (repo, branch) = t.split_once("/tree/").or_else(|| t.split_once('@')).unwrap_or((t, ""));
    let (owner, name) = repo.trim_end_matches(".git").split_once('/')?;
    let fine = |s: &str| !s.is_empty() && s != "." && s != ".." && s.chars().all(|c| c.is_ascii_alphanumeric() || "._-".contains(c));
    (fine(owner) && fine(name) && (branch.is_empty() || fine(branch))).then(|| if branch.is_empty() { format!("{owner}/{name}") } else { format!("{owner}/{name}@{branch}") })
}
fn at(source: &str) -> (&str, &str) { source.split_once('@').unwrap_or((source, "HEAD")) }

/// CUSA12345_01.02_rest.json: title ID, version and kind.
fn parts(path: &str) -> Option<(String, String, String)> {
    let (stem, kind) = path.rsplit('/').next()?.rsplit_once('.')?;
    let kind = kind.to_ascii_lowercase();
    if !matches!(kind.as_str(), "json" | "shn" | "mc4") || stem.len() < 11 || !stem.as_bytes()[..9].is_ascii() { return None; }
    let (id, rest) = stem.split_at(9);
    if !id[..4].chars().all(|c| c.is_ascii_alphabetic()) || !id[4..].chars().all(|c| c.is_ascii_digit()) { return None; }
    let v = rest.strip_prefix(['_', '-'])?.trim_start_matches(['v', 'V']).split('_').next()?;
    (v.starts_with(|c: char| c.is_ascii_digit()) && v.chars().all(|c| c.is_ascii_digit() || c == '.')).then(|| (id.to_ascii_uppercase(), v.to_string(), kind))
}

/// A collection's own list: file=name of the game.
fn lines(dir: &str, kind: &str, text: &str) -> Vec<(String, String)> {
    text.lines().filter_map(|l| {
        let (file, name) = l.split_once('=').unwrap_or((l, ""));
        let (file, name) = (file.trim(), name.trim());
        let file = if file.to_ascii_lowercase().ends_with(".mc4.xml") { &file[..file.len() - 4] } else { file }; // those only hold the names
        let path = format!("{dir}{kind}/{file}");
        parts(&path)?;
        Some((path, if file.starts_with(name) { String::new() } else { name.to_string() }))
    }).collect()
}

pub async fn load(source: &str) -> Result<List> {
    let (repo, branch) = at(source);
    let mut files = Vec::new();
    for dir in ["", "cheats/"] {
        for kind in ["json", "shn", "mc4"] {
            if let Some(b) = net::get(&net::raw(&format!("{repo}/{branch}/{dir}{kind}.txt")), 32 << 20).await? { files.extend(lines(dir, kind, &String::from_utf8_lossy(&b))); }
        }
        if !files.is_empty() { break; }
    }
    if files.is_empty() {
        #[derive(Deserialize)]
        struct Tree { #[serde(default)] tree: Vec<Leaf> }
        #[derive(Deserialize)]
        struct Leaf { path: String, r#type: String }
        let b = net::get(&net::api(&format!("repos/{repo}/git/trees/{branch}?recursive=1")), 64 << 20).await?.ok_or_else(|| anyhow!("GitHub has no public repository {source}."))?;
        files = serde_json::from_slice::<Tree>(&b)?.tree.into_iter().filter(|x| x.r#type == "blob" && parts(&x.path).is_some()).map(|x| (x.path, String::new())).collect();
    }
    if files.is_empty() { bail!("There are no cheat files in {source}."); }
    let l = List { at: SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0), files };
    conf::save(&kept(source), &l)?;
    Ok(l)
}

pub async fn file(f: &File) -> Result<Vec<u8>> {
    let (repo, branch) = at(&f.source);
    let path: String = f.path.bytes().map(|b| if b.is_ascii_alphanumeric() || b"/-._~".contains(&b) { (b as char).to_string() } else { format!("%{b:02X}") }).collect();
    net::get(&net::raw(&format!("{repo}/{branch}/{path}")), 8 << 20).await?.ok_or_else(|| anyhow!("This file isn't there any more. Update the lists under Settings."))
}

/// 1.10 is newer than 1.9.
fn newer(a: &str, b: &str) -> Ordering {
    let n = |v: &str| v.split('.').filter_map(|x| x.parse::<u64>().ok()).collect::<Vec<_>>();
    n(b).cmp(&n(a))
}

pub fn games(lists: &[(String, List)]) -> Vec<Game> {
    let mut by: HashMap<String, Game> = HashMap::new();
    for (source, l) in lists {
        for (path, name) in &l.files {
            let Some((id, version, kind)) = parts(path) else { continue };
            let g = by.entry(id.clone()).or_insert_with(|| Game { id, name: String::new(), files: vec![] });
            if g.name.is_empty() { g.name = name.clone(); }
            g.files.push(File { source: source.clone(), path: path.clone(), version, kind });
        }
    }
    let mut l: Vec<Game> = by.into_values().collect();
    for g in &mut l { g.files.sort_by(|a, b| newer(&a.version, &b.version)); }
    l.sort_by_cached_key(|g| (g.name.is_empty(), g.name.to_lowercase(), g.id.clone()));
    l
}

pub fn search<'a>(games: &'a [Game], text: &str, console: &str) -> Vec<&'a Game> {
    let text = text.to_lowercase();
    let words: Vec<&str> = text.split_whitespace().collect();
    games.iter().filter(|g| (console.is_empty() || g.console() == console) && { let t = format!("{} {}", g.name, g.id).to_lowercase(); words.iter().all(|w| t.contains(w)) }).collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn names() {
        assert_eq!(parts("cheats/json/cusa03173_01.09_0ac74fe8.json"), Some(("CUSA03173".into(), "01.09".into(), "json".into())));
        assert_eq!(parts("PPSA01547-v1.0.3_x_y.MC4"), Some(("PPSA01547".into(), "1.0.3".into(), "mc4".into())));
        for x in ["readme.json", "CUSA0317_01.00.json", "CUSA03173_x.json", "CUSA03173_01.00.xml", "กกกก_01.json", "CUSA03173.shn"] { assert_eq!(parts(x), None, "{x}"); }
        assert_eq!(lines("cheats/", "mc4", "CUSA00001_01.00.mc4.xml=Game: A = B\r\nCUSA00002_01.00.mc4=CUSA00002_01.00\nx"), [("cheats/mc4/CUSA00001_01.00.mc4".into(), "Game: A = B".into()), ("cheats/mc4/CUSA00002_01.00.mc4".into(), "".into())]);
    }
    #[test]
    fn sources() {
        assert_eq!(source(" https://github.com/me/own/tree/dev/ ").as_deref(), Some("me/own@dev"));
        assert_eq!(source("me/own.git").as_deref(), Some("me/own"));
        for x in ["", "me", "me/..", "a/b/c", "a b/c", "me/own@a/b"] { assert_eq!(source(x), None, "{x}"); }
    }
    #[test]
    fn finds() {
        let l = List { at: 0, files: ["json/CUSA00001_01.09.json", "json/CUSA00001_01.10.json", "json/PPSA00002_01.00.json"].iter().zip(["", "Blood Game", "Other Game"]).map(|(a, b)| (a.to_string(), b.to_string())).collect() };
        let g = games(&[("a/b".into(), l)]);
        assert_eq!((g.len(), g[0].name.as_str(), g[0].files[0].version.as_str()), (2, "Blood Game", "01.10"));
        assert_eq!((search(&g, "game", "").len(), search(&g, "game", "PS5")[0].id.as_str(), search(&g, "blood 00001", "").len(), search(&g, "blood", "PS5").len()), (2, "PPSA00002", 1, 0));
    }
}
