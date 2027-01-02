//! The empty trainer that memps is built with goes into the app, so that it works before it has ever been online.
use std::{env, fs, path::Path};

fn main() {
    println!("cargo:rerun-if-env-changed=TRAINER_ELF");
    println!("cargo:rerun-if-changed=../VERSION");
    println!("cargo:rerun-if-changed=../payload/cheats.js");
    println!("cargo:rerun-if-changed=icon.ico");
    let version = fs::read_to_string("../VERSION").expect("VERSION").trim().to_string();
    println!("cargo:rustc-env=APP_VERSION={version}");
    let from = env::var("TRAINER_ELF").unwrap_or("../payload/trainer.elf".into());
    println!("cargo:rerun-if-changed={from}");
    let to = Path::new(&env::var("OUT_DIR").unwrap()).join("trainer.elf");
    match fs::read(&from) {
        Ok(b) => fs::write(to, b).unwrap(),
        Err(_) if env::var("PROFILE").unwrap() == "release" && env::var("CI").is_ok() => panic!("{from} is missing: build payload/ first"),
        Err(_) => {
            println!("cargo:warning={from} is missing: this build has to fetch it from GitHub first");
            fs::write(to, []).unwrap();
        }
    }
    #[cfg(windows)]
    {
        let plain = version.split('-').next().unwrap();
        let mut r = winresource::WindowsResource::new();
        r.set_icon("icon.ico").set("ProductName", "PS Cheat Menu Generator").set("FileDescription", "PS Cheat Menu Generator").set("ProductVersion", &version).set("FileVersion", plain);
        r.compile().expect("resources");
    }
}
