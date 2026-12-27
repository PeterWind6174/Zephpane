#![forbid(unsafe_code)]
mod auth;
mod connection_times;
mod crypto;
mod device;
mod error;
mod http;
mod oidc;
mod relay;
mod service;
mod session;
mod storage;

use crate::{
    error::*,
    service::Service,
    storage::{Store, secure_path},
};
use serde::Deserialize;
use std::{env, fs, net::SocketAddr, path::PathBuf};
use tokio::net::TcpListener;
use url::Url;

#[derive(Deserialize, Default)]
#[serde(deny_unknown_fields)]
struct Config {
    origin: Option<String>,
    oidc: Option<oidc::Settings>,
    #[serde(default)]
    nodes: Vec<relay::Node>,
}
fn origin(setting: Option<String>, listen: SocketAddr) -> Result<String> {
    if let Some(origin) = setting {
        let url = Url::parse(&origin).map_err(|_| CONFIG)?;
        if url.scheme() != "https" || url.origin().ascii_serialization() != origin {
            return Err(CONFIG);
        }
        Ok(origin)
    } else {
        Ok(format!("http://{listen}"))
    }
}

#[tokio::main(worker_threads = 2)]
async fn main() {
    if let Err(e) = run().await {
        eprintln!(
            "Zephpane server: {}. Check command, private state directory, instance lock, config and schema.",
            e.1
        );
        std::process::exit(1)
    }
}

async fn run() -> Result<()> {
    let args: Vec<_> = env::args().skip(1).collect();
    if args.is_empty() || args == ["--help"] {
        println!(
            "ZP_STATE=<private directory> [ZP_LISTEN=127.0.0.1:7474] zephpane-server init | serve | check | recover | backup | restore <snapshot> | upgrade"
        );
        return Ok(());
    }
    let dir = PathBuf::from(env::var_os("ZP_STATE").ok_or(CONFIG)?);
    match args[0].as_str() {
        "init" if args.len() == 1 => {
            Store::create(dir, None)?;
        }
        "restore" if args.len() == 2 => {
            Store::create(dir, Some(args[1].as_ref()))?;
        }
        "recover" if args.len() == 1 => {
            Store::open(dir, false)?.recover()?;
        }
        "backup" if args.len() == 1 => {
            println!("{}", Store::open(dir, false)?.backup()?);
            return Ok(());
        }
        "upgrade" if args.len() == 1 => {
            Store::open(dir, true)?;
            println!("Schema ready");
            return Ok(());
        }
        "serve" | "check" if args.len() == 1 => {
            let store = Store::open(dir, false)?;
            let path = store.dir.join("config.json");
            let config: Config = if path.try_exists()? {
                secure_path(&path, false)?;
                serde_json::from_slice(&zeroize::Zeroizing::new(fs::read(path)?))
                    .map_err(|_| CONFIG)?
            } else {
                Config::default()
            };
            let addr: SocketAddr = env::var("ZP_LISTEN")
                .unwrap_or_else(|_| "127.0.0.1:7474".to_owned())
                .parse()
                .map_err(|_| CONFIG)?;
            if !addr.ip().is_loopback() {
                return Err(CONFIG);
            }
            let provider = config
                .oidc
                .map(|p| oidc::Provider::new(p, &store.dir))
                .transpose()?;
            if args[0] == "check" {
                Service::new(
                    store,
                    origin(config.origin, addr)?,
                    provider.is_some(),
                    config.nodes,
                )?;
                println!("State and configuration valid");
                return Ok(());
            }
            let listener = TcpListener::bind(addr).await?;
            let service = Service::new(
                store,
                origin(config.origin, listener.local_addr()?)?,
                provider.is_some(),
                config.nodes,
            )?;
            return http::serve(listener, service, provider).await;
        }
        _ => return Err(BAD),
    }
    println!("Open the configured service and use the private setup.key within 30 minutes.");
    Ok(())
}

#[cfg(test)]
mod tests;
