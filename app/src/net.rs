//! GitHub, and the console.
use anyhow::{Result, anyhow, bail};
use std::{io::{ErrorKind, Read, Write}, net::{Shutdown, TcpStream, ToSocketAddrs}, sync::LazyLock, time::Duration};

static HTTP: LazyLock<reqwest::Client> = LazyLock::new(|| {
    #[allow(deprecated)]
    let _ = rustls::crypto::ring::default_provider().install_default();
    reqwest::Client::builder().use_rustls_tls().user_agent(concat!("ps-cheat-menu-generator/", env!("APP_VERSION"))).connect_timeout(Duration::from_secs(15)).timeout(Duration::from_secs(90)).build().expect("http client")
});

/// Only the tests set PSCMG_GITHUB.
fn base(kind: &str, real: &str) -> String {
    std::env::var("PSCMG_GITHUB").map(|b| format!("{b}/{kind}/")).unwrap_or(real.into())
}
pub fn raw(path: &str) -> String { base("raw", "https://raw.githubusercontent.com/") + path }
pub fn api(path: &str) -> String { base("api", "https://api.github.com/") + path }

/// None: not there.
pub async fn get(url: &str, most: usize) -> Result<Option<Vec<u8>>> {
    let mut r = HTTP.get(url).send().await.map_err(|_| anyhow!("GitHub can't be reached. Is this PC on the internet?"))?;
    match r.status().as_u16() {
        200 => {}
        404 | 409 => return Ok(None),
        403 | 429 => bail!("GitHub wants a pause. Try again in an hour."),
        s => bail!("GitHub answered {s}."),
    }
    let mut b = Vec::new();
    while let Some(c) = r.chunk().await.map_err(|_| anyhow!("The connection to GitHub broke off. Try again."))? {
        if b.len() + c.len() > most { bail!("This file is too big."); }
        b.extend_from_slice(&c);
    }
    Ok(Some(b))
}

/// An ELF loader takes the file as it is, until the connection is closed.
pub fn send(host: &str, port: u16, elf: &[u8]) -> Result<()> {
    let wait = Duration::from_secs(5);
    let at = (host, port).to_socket_addrs().ok().and_then(|mut a| a.next()).ok_or_else(|| anyhow!("“{host}” isn't an address. Write it as your PS5 shows it, such as 192.168.1.50."))?;
    let mut s = TcpStream::connect_timeout(&at, wait).map_err(|e| match e.kind() {
        ErrorKind::ConnectionRefused => anyhow!("The PS5 is there, but nothing takes files on port {port}. Start the jailbreak with its ELF loader first."),
        _ => anyhow!("No answer from {host}. Is the PS5 on, and the address right?"),
    })?;
    s.set_write_timeout(Some(Duration::from_secs(20)))?;
    s.write_all(elf).and_then(|_| s.shutdown(Shutdown::Write)).map_err(|e| anyhow!("The connection to the PS5 broke off: {e}"))?;
    s.set_read_timeout(Some(Duration::from_millis(1500)))?; // it has to have it all before this end closes
    let _ = s.read(&mut [0; 256]);
    Ok(())
}
