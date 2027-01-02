#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]
mod catalog;
mod conf;
mod engine;
mod net;
mod ui;

fn main() {
    ui::run();
}
