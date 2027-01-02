//! The window. Cheat files are read by the same script as on memps' page, payload/cheats.js, in the window's own browser.
use crate::{catalog::{self, File, Game, List}, conf::{self, Conf}, engine, net};
use base64::Engine;
use dioxus::{core::spawn_forever, desktop::{Config, LogicalSize, WindowBuilder}, prelude::*};
use serde::{Deserialize, de::DeserializeOwned};
use serde_json::{Value, json};
use std::{future::Future, path::PathBuf, sync::LazyLock, time::{SystemTime, UNIX_EPOCH}};

const NAME: &str = "PS Cheat Menu Generator";
static RT: LazyLock<tokio::runtime::Runtime> = LazyLock::new(|| tokio::runtime::Runtime::new().expect("threads"));

/// Runs it beside the window, on the app's own threads.
async fn off<T: Send + 'static>(f: impl Future<Output = anyhow::Result<T>> + Send + 'static) -> Result<T, String> {
    match RT.spawn(f).await { Ok(r) => r.map_err(|e| e.to_string()), Err(e) => Err(e.to_string()) }
}

pub fn run() {
    let _in = RT.enter();
    let window = WindowBuilder::new().with_title(NAME).with_inner_size(LogicalSize::new(1120.0, 760.0)).with_min_inner_size(LogicalSize::new(720.0, 480.0));
    let head = format!("<style>{}</style><script>{}</script>", include_str!("ui.css"), include_str!("../../payload/cheats.js"));
    let mut cfg = Config::new().with_window(window).with_menu(None).with_data_directory(conf::data_dir().join("webview")).with_background_color((14, 17, 22, 255)).with_custom_head(head);
    if let Ok(i) = dioxus::desktop::tao::window::Icon::from_rgba(include_bytes!("../icon.rgba").to_vec(), 64, 64) { cfg = cfg.with_icon(i); }
    if !cfg!(debug_assertions) { cfg = cfg.with_disable_context_menu(true); }
    LaunchBuilder::desktop().with_cfg(cfg).launch(App);
}

/// Calls the shared script.
async fn script<T: DeserializeOwned>(body: String) -> Result<T, String> {
    #[derive(Deserialize)]
    struct Said<T> { ok: Option<T>, no: Option<String> }
    // Dioxus gives up the answer as soon as the browser has thrown away `dioxus`, even if nobody has read it yet. So a few are kept.
    let js = format!("(window.kept ||= []).push(dioxus); if (window.kept.length > 8) window.kept.shift(); try {{ return {{ ok: (() => {{ {body} }})() }}; }} catch (e) {{ return {{ no: '' + (e.message || e) }}; }}");
    let v = match document::eval(&js).await { Ok(v) => v, Err(_) => document::eval(&js).await.map_err(|e| format!("The file couldn't be worked on ({e:?}). Try again."))? };
    let s: Said<T> = serde_json::from_value(v).map_err(|e| e.to_string())?;
    s.ok.ok_or(s.no.unwrap_or_default())
}

#[derive(Clone, PartialEq, Deserialize)]
struct Cheat { name: String, note: String, needs: String, form: Value }
#[derive(Clone, PartialEq, Deserialize)]
struct Opened { title: String, version: String, game: String, by: String, bad: Vec<String>, cheats: Vec<Cheat>, #[serde(skip)] file: String }

async fn read(name: String, bytes: Vec<u8>, like: Option<(Game, File)>) -> Result<Opened, String> {
    let b = base64::engine::general_purpose::STANDARD.encode(bytes);
    let mut o: Opened = script(format!("const name = {}, f = readCheats(Uint8Array.from(atob('{b}'), c => c.charCodeAt(0))); return {{ title: f.title, version: f.version, game: f.game, by: f.by, bad: f.bad, cheats: f.cheats.map(c => ({{ name: c.name, note: c.note, needs: c.needs, form: cheatForm(f, name.slice(0, 120), c) }})) }};", json!(name))).await.map_err(|e| format!("{name}: {e}."))?;
    if let Some((g, f)) = like { // what the collection says, where the file itself says nothing
        if o.title.is_empty() { o.title = g.id; }
        if o.version.is_empty() { o.version = f.version; }
        if !g.name.is_empty() && (o.game.is_empty() || o.game == o.title) { o.game = g.name; }
    }
    if o.cheats.is_empty() { return Err(format!("{name}: there is no cheat in it that can be used.{}", o.bad.iter().take(4).map(|b| format!("\n{b}")).collect::<String>())); }
    o.file = name;
    Ok(o)
}

/// What is ticked, as the finished file.
async fn make(o: Opened, on: Vec<bool>, page: bool) -> Result<(String, Vec<u8>), String> {
    let forms: Vec<Value> = o.cheats.iter().zip(&on).filter(|(_, on)| **on).map(|(c, _)| c.form.clone()).collect();
    if forms.is_empty() { return Err("Tick at least one cheat.".into()); }
    if forms.len() > 500 { return Err("That is too much for one menu. Untick something.".into()); }
    if o.title.is_empty() { return Err("This file doesn't say which game it is for, so the menu couldn't find it.".into()); }
    let (text, name): (String, String) = script(format!("const o = {}; return [cheatLines(o.menu, o.title, o.version, o.game, o.by, o.forms).join('\\n'), cheatFile(o.menu, o.title, o.version)];", json!({ "menu": !page, "title": o.title, "version": o.version, "game": o.game, "by": o.by, "forms": forms }))).await?;
    off(async move {
        let elf = engine::here().1.ok_or_else(|| anyhow::anyhow!("The menu engine isn't here yet. It comes from GitHub: go online and start this app anew."))?;
        Ok((name, engine::fill(elf, &text)?))
    }).await
}

#[derive(Clone, PartialEq)]
struct Say { bad: bool, text: String, file: Option<PathBuf> }

#[derive(Clone, Copy)]
struct Ctx { conf: Signal<Conf>, lists: Signal<Vec<(String, List)>>, say: Signal<Option<Say>>, busy: Signal<String>, settings: Signal<bool>, engine: Signal<(String, bool)>, game: Signal<Option<Game>>, open: Signal<Option<Opened>>, on: Signal<Vec<bool>>, picked: Signal<usize>, page: Signal<bool> }

fn tell(mut c: Ctx, r: Result<String, String>) { c.say.set(Some(match r { Ok(text) => Say { bad: false, text, file: None }, Err(text) => Say { bad: true, text, file: None } })); }
fn change(mut c: Ctx, f: impl FnOnce(&mut Conf)) {
    f(&mut c.conf.write());
    if let Err(e) = conf::save("settings.json", &*c.conf.peek()) { tell(c, Err(format!("The settings couldn't be saved: {e}"))); }
}

/// Asks the collections: all, or those that were never asked.
fn refresh(mut c: Ctx, all: bool) {
    if !c.busy.peek().is_empty() { return; }
    spawn_forever(async move {
        let mut bad = vec![];
        for s in c.conf.peek().sources.clone() {
            if !all && c.lists.peek().iter().any(|(n, _)| *n == s) { continue; }
            c.busy.set(format!("Asking {s}…"));
            let n = s.clone();
            match off(async move { catalog::load(&n).await }).await {
                Ok(l) => { let mut w = c.lists.write(); w.retain(|(n, _)| *n != s); w.push((s, l)); }
                Err(e) => bad.push(format!("{s}: {e}")),
            }
        }
        let order = c.conf.peek().sources.clone();
        c.lists.write().sort_by_key(|(n, _)| order.iter().position(|x| x == n));
        c.busy.set(String::new());
        if !bad.is_empty() { tell(c, Err(bad.join("\n"))); } else if all { tell(c, Ok("The lists are up to date.".into())); }
    });
}

fn show(mut c: Ctx, o: Opened) { c.on.set(vec![true; o.cheats.len()]); c.open.set(Some(o)); }

fn pick(mut c: Ctx, g: Game, n: usize) {
    let f = g.files[n].clone();
    c.settings.set(false);
    c.say.set(None);
    c.open.set(None);
    c.picked.set(n);
    c.game.set(Some(g.clone()));
    spawn_forever(async move {
        let (f1, name) = (f.clone(), f.name().to_string());
        let r = match off(async move { catalog::file(&f1).await }).await { Ok(b) => read(name, b, Some((g.clone(), f.clone()))).await, Err(e) => Err(e) };
        if c.game.peek().as_ref() != Some(&g) || *c.picked.peek() != n { return; } // another one was chosen meanwhile
        match r { Ok(o) => show(c, o), Err(e) => tell(c, Err(e)) }
    });
}

fn from_disk(mut c: Ctx) {
    spawn_forever(async move {
        let Some(f) = rfd::AsyncFileDialog::new().add_filter("Cheat files", &["json", "shn", "mc4"]).pick_file().await else { return };
        let (name, path) = (f.file_name(), f.path().to_path_buf());
        let r = off(async move { anyhow::ensure!(std::fs::metadata(&path)?.len() < 8 << 20, "This file is too big."); Ok(std::fs::read(path)?) }).await;
        let r = match r { Ok(b) => read(name, b, None).await, Err(e) => Err(e) };
        c.settings.set(false);
        c.say.set(None);
        match r { Ok(o) => { c.game.set(None); show(c, o); } Err(e) => tell(c, Err(e)) }
    });
}

const HOW: &str = "Send it to the PS5 after the jailbreak, then start the game. L1 and the touchpad open the menu; everything in it is off at first.";
const HOW_PAGE: &str = "Send it to the PS5 after the jailbreak, start the game, and open port 9780 of the PS5 in a browser.";

fn create(mut c: Ctx, page: bool, send: bool) {
    let Some(o) = c.open.peek().clone() else { return };
    let (on, conf) = (c.on.peek().clone(), c.conf.peek().clone());
    if send && conf.ps5.is_empty() { c.settings.set(true); return tell(c, Err("Write down the address of your PS5 first.".into())); }
    c.say.set(None);
    spawn_forever(async move {
        c.busy.set(if send { format!("Sending to {}…", conf.ps5) } else { "Making the menu…".into() });
        let r = make(o, on, page).await;
        c.busy.set(String::new());
        let (name, elf) = match r { Ok(x) => x, Err(e) => return tell(c, Err(e)) };
        if send {
            c.busy.set(format!("Sending to {}…", conf.ps5));
            let r = off(async move { tokio::task::spawn_blocking(move || net::send(&conf.ps5, conf.port, &elf)).await? }).await;
            c.busy.set(String::new());
            return tell(c, r.map(|_| format!("Sent. The PS5's notices say how it goes on.{}", if page { " Its page is on port 9780." } else { " When the menu is ready, L1 and the touchpad open it." })));
        }
        let to = match std::env::var_os("PSCMG_SAVE") { // only the tests
            Some(d) => PathBuf::from(d).join(&name),
            None => match rfd::AsyncFileDialog::new().set_file_name(&name).add_filter("PS5 payload", &["elf"]).save_file().await { Some(f) => f.path().to_path_buf(), None => return },
        };
        match std::fs::write(&to, elf) {
            Ok(()) => c.say.set(Some(Say { bad: false, text: format!("Made {}.\n{}", to.file_name().unwrap_or_default().to_string_lossy(), if page { HOW_PAGE } else { HOW }), file: Some(to) })),
            Err(e) => tell(c, Err(format!("It couldn't be saved: {e}"))),
        }
    });
}

/// A cheat that needs a master code takes it along, and goes with it.
fn tick(mut c: Ctx, i: usize, v: bool) {
    let o = c.open.peek();
    let Some(o) = o.as_ref() else { return };
    let mut on = c.on.write();
    on[i] = v;
    for (k, x) in o.cheats.iter().enumerate() {
        if v && !o.cheats[i].needs.is_empty() && x.name == o.cheats[i].needs { on[k] = true; }
        if !v && x.needs == o.cheats[i].name { on[k] = false; }
    }
}

fn ago(at: u64) -> String {
    let s = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0).saturating_sub(at);
    match s { 0..3600 => "just now".into(), 3600..86400 => format!("{} h ago", s / 3600), _ => format!("{} days ago", s / 86400) }
}

#[component]
fn App() -> Element {
    let mut c = use_context_provider(|| {
        let conf: Conf = conf::load("settings.json").unwrap_or_default();
        let lists = conf.sources.iter().filter_map(|s| Some((s.clone(), catalog::here(s)?))).collect();
        Ctx { conf: Signal::new(conf), lists: Signal::new(lists), say: Signal::new(None), busy: Signal::new(String::new()), settings: Signal::new(false), engine: Signal::new((engine::here().0, false)), game: Signal::new(None), open: Signal::new(None), on: Signal::new(vec![]), picked: Signal::new(0), page: Signal::new(false) }
    });
    use_hook(|| {
        refresh(c, false);
        spawn_forever(async move { if let Ok(v) = off(engine::update()).await { c.engine.set((v, true)); } }); // offline, the one that is here will do
    });
    use_future(|| async { // only the tests: a script that clicks through the page
        let (Some(js), Some(to)) = (std::env::var_os("PSCMG_TEST"), std::env::var_os("PSCMG_TEST_OUT")) else { return };
        let r = document::eval(&std::fs::read_to_string(js).unwrap_or_default()).await.map(|v| v.to_string()).unwrap_or_else(|e| format!("eval: {e:?}"));
        let _ = std::fs::write(to, r);
    });
    let mut text = use_signal(String::new);
    let mut console = use_signal(|| "");
    let games = use_memo(move || catalog::games(&c.lists.read()));
    let found = use_memo(move || { let g = games.read(); let l = catalog::search(&g, &text.read(), &console.read()); (l.len(), l.into_iter().take(200).cloned().collect::<Vec<_>>()) });
    let f = found.read();
    let chosen = c.game.read().as_ref().map(|g| g.id.clone()).unwrap_or_default();
    let seg = |name: &'static str, v: &'static str| rsx! { button { class: if *console.read() == v { "on" }, onclick: move |_| console.set(v), "{name}" } };
    rsx! {
        div { class: "app",
            header {
                h1 { "{NAME}" }
                button { class: "s", onclick: move |_| from_disk(c), "Open a cheat file…" }
                button { class: "s", onclick: move |_| { let v = !*c.settings.peek(); c.settings.set(v); }, if *c.settings.read() { "Close settings" } else { "Settings" } }
            }
            div { class: "side",
                div { class: "find",
                    input { id: "q", autofocus: true, placeholder: "Name of the game, or CUSA / PPSA number", value: "{text}", oninput: move |e| text.set(e.value()) }
                    div { class: "seg", {seg("All", "")} {seg("PS4", "PS4")} {seg("PS5", "PS5")} span { class: "d sm", if f.0 == 1 { "1 game" } else { "{f.0} games" } } }
                }
                div { class: "games",
                    for g in f.1.iter().cloned() {
                        button { key: "{g.id}", class: if g.id == chosen { "game on" } else { "game" }, onclick: { let g = g.clone(); move |_| pick(c, g.clone(), 0) },
                            b { if g.name.is_empty() { "{g.id}" } else { "{g.name}" } }
                            span { class: "tag", "{g.console()}" }
                            span { class: "d", "{g.id} · {g.files[0].version}", if g.files.len() > 1 { " and {g.files.len() - 1} more" } }
                        }
                    }
                    if f.0 > 200 { p { class: "d sm", style: "padding:8px 10px", "Write more of the name to see the others." } }
                    if f.0 == 0 && !games.read().is_empty() { p { class: "d sm", style: "padding:8px 10px", "Nothing found. Files for another region of the same game sometimes fit." } }
                }
            }
            main {
                if let Some(s) = c.say.read().clone() {
                    div { class: if s.bad { "say bad" } else { "say" }, role: "status",
                        div { class: "grow sel", "{s.text}" }
                        if let Some(f) = s.file { button { class: "s", onclick: move |_| { let _ = opener::reveal(&f); }, "Show in folder" } }
                        button { class: "s", onclick: move |_| c.say.set(None), "Close" }
                    }
                }
                if *c.settings.read() { Settings {} } else if c.open.read().is_some() || c.game.read().is_some() { Cheats {} } else {
                    div { class: "empty",
                        h2 { "Choose a game" }
                        p { "Tick the cheats you want, and get one file for your PS5:" br {} "a menu that opens over the game." }
                        p { class: "sm", "For PS4 and PS5 games, played alone and offline, on a jailbroken PS5." }
                    }
                }
            }
            footer { span { "{c.busy}" } span { "Menu engine: memps {c.engine.read().0}", if c.engine.read().1 { ", up to date" } } }
        }
    }
}

#[component]
fn Cheats() -> Element {
    let c: Ctx = use_context();
    let mut page = c.page; // stays as it was for the next game
    let (game, open, on) = (c.game.read().clone(), c.open.read().clone(), c.on.read());
    let name = open.as_ref().map(|o| o.game.clone()).filter(|n| !n.is_empty()).or(game.as_ref().map(|g| if g.name.is_empty() { g.id.clone() } else { g.name.clone() })).unwrap_or("Cheats".into());
    let n = on.iter().filter(|x| **x).count();
    let busy = !c.busy.read().is_empty();
    rsx! {
        div { class: "top",
            h2 { "{name}" }
            if let Some(o) = &open { p { class: "d", style: "margin:3px 0 0", if o.title.is_empty() { "For an unknown game" } else { "{o.title}" } " · version {o.version}", if !o.by.is_empty() { " · cheats by {o.by}" } } }
            if let Some(g) = game {
                select { "aria-label": "Cheat file", onchange: { let g = g.clone(); move |e| if let Ok(i) = e.value().parse() { pick(c, g.clone(), i) } },
                    for (i, f) in g.files.iter().enumerate() { option { value: "{i}", selected: i == *c.picked.read(), "Version {f.version} · {f.kind} · {f.source}" } }
                }
            }
        }
        if let Some(o) = open {
            p { class: "d sm", "The version should be that of your game. Some copies say 01.00 and are a later one, so try another file if nothing fits. Save your game first: some cheats change what is saved." }
            div { class: "row", style: "margin:0 0 8px", h3 { class: "grow", style: "margin:0", "{n} of {o.cheats.len()} chosen" }
                button { class: "s", onclick: move |_| { let l = c.on.peek().len(); let mut on = c.on; on.set(vec![true; l]); }, "All" }
                button { class: "s", onclick: move |_| { let l = c.on.peek().len(); let mut on = c.on; on.set(vec![false; l]); }, "None" }
            }
            div { class: "cheats",
                for (i, x) in o.cheats.iter().enumerate() {
                    label { class: "che", key: "{o.file}{i}", input { r#type: "checkbox", checked: on.get(i).copied().unwrap_or(false), onchange: move |e| tick(c, i, e.checked()) }
                        div { "{x.name}", if !x.note.is_empty() { span { class: "d", "{x.note}" } } if !x.needs.is_empty() { span { class: "d", "Goes on together with “{x.needs}”." } } }
                    }
                }
            }
            if !o.bad.is_empty() { details { summary { "{o.bad.len()} that can't be used" } for b in &o.bad { p { class: "d sm sel", "{b}" } } } }
            div { class: "act",
                div { class: "kinds", role: "radiogroup", "aria-label": "What to make",
                    for (v, name, what) in [(false, "Menu over the game", "L1 and the touchpad open it"), (true, "Web page", "Switch from a phone or PC, on port 9780")] {
                        label { class: if *page.read() == v { "on" }, input { r#type: "radio", name: "kind", checked: *page.read() == v, onchange: move |_| page.set(v) } div { "{name}" span { class: "d", "{what}" } } }
                    }
                }
                button { class: "p", id: "make", disabled: n == 0 || busy, onclick: move |_| create(c, *page.peek(), false), if *page.read() { "Create web trainer" } else { "Create menu" } }
                button { id: "send", disabled: n == 0 || busy, onclick: move |_| create(c, *page.peek(), true), "Send to PS5" }
            }
        } else if c.say.read().is_none() { p { class: "d", "Reading the file…" } }
    }
}

#[component]
fn Settings() -> Element {
    let mut c: Ctx = use_context();
    let mut add = use_signal(String::new);
    let (conf, busy) = (c.conf.read().clone(), !c.busy.read().is_empty());
    let new = move || {
        let Some(s) = catalog::source(&add.peek()) else { return tell(c, Err("Write it as owner/name, as in the address on github.com.".into())) };
        if c.conf.peek().sources.iter().any(|x| x.eq_ignore_ascii_case(&s)) { return tell(c, Err("That one is in the list.".into())); }
        spawn_forever(async move {
            c.busy.set(format!("Asking {s}…"));
            let n = s.clone();
            let r = off(async move { catalog::load(&n).await }).await;
            c.busy.set(String::new());
            match r { Ok(l) => { let n = l.files.len(); change(c, |x| x.sources.push(s.clone())); c.lists.write().push((s.clone(), l)); add.set(String::new()); tell(c, Ok(format!("{s}: {n} files."))) } Err(e) => tell(c, Err(e)) }
        });
    };
    rsx! {
        div { class: "card",
            h3 { "Your PS5" }
            p { class: "d sm", "For “Send to PS5”. The address is under Settings, Network on the console. The port is that of the ELF loader, usually 9021." }
            div { class: "row", input { id: "ps5", "aria-label": "Address of the PS5", placeholder: "192.168.1.50", value: "{conf.ps5}", onchange: move |e| change(c, |x| x.ps5 = e.value().trim().to_string()) }
                input { "aria-label": "Port", style: "flex:0 0 90px", value: "{conf.port}", onchange: move |e| match e.value().trim().parse() { Ok(p) if p > 0 => change(c, |x| x.port = p), _ => tell(c, Err("A port is a number from 1 to 65535.".into())) } } }
        }
        div { class: "card",
            div { class: "row", h3 { class: "grow", style: "margin:0", "Where the cheats come from" } button { class: "s", id: "update", disabled: busy, onclick: move |_| refresh(c, true), "Update all" } }
            p { class: "d sm", style: "margin-top:8px", "Public collections on GitHub, made by others. The lists are kept on this PC; a cheat file is fetched when you choose it." }
            for s in conf.sources.clone() {
                div { class: "row src", key: "{s}", div { class: "grow", "{s}", span { class: "d sm", if let Some((_, l)) = c.lists.read().iter().find(|(n, _)| *n == s) { " · {l.files.len()} files, {ago(l.at)}" } else { " · not asked yet" } } }
                    button { class: "s", disabled: busy, onclick: { let s = s.clone(); move |_| { catalog::forget(&s); c.lists.write().retain(|(n, _)| *n != s); change(c, |x| x.sources.retain(|n| *n != s)); } }, "Remove" } }
            }
            div { class: "row", style: "margin-top:12px", input { id: "add", placeholder: "owner/name on GitHub", value: "{add}", oninput: move |e| add.set(e.value()), onkeydown: move |e| if e.key() == Key::Enter { new() } } button { disabled: busy, onclick: move |_| new(), "Add" } }
            div { class: "row", button { class: "s", disabled: busy, onclick: move |_| { change(c, |x| for s in conf::USUAL { if !x.sources.iter().any(|n| n == s) { x.sources.push(s.into()); } }); refresh(c, false); }, "Back to the usual ones" } }
        }
        div { class: "card",
            h3 { "About" }
            p { class: "sel", "{NAME} " {env!("APP_VERSION")} br {} "The menu is that of memps, from the same project. It is fetched anew when memps has a newer one." }
            button { class: "s", onclick: move |_| { let _ = opener::open("https://github.com/un4ckn0wl3z/memps"); }, "On GitHub" }
        }
    }
}
