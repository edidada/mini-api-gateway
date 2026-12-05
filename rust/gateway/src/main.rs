mod config;
mod crypto;
mod http;
mod plugin;
mod server;
mod util;

use std::process::exit;

fn usage() {
    println!("usage: minigw -c <config> [-t]");
    println!("  -c <path>  configuration file (INI)");
    println!("  -t         validate the configuration and exit");
    println!("  -h         show this help");
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let mut conf = String::from("conf/gateway.conf");
    let mut check_only = false;
    let mut i = 1;
    while i < args.len() {
        match args[i].as_str() {
            "-c" | "--config" => {
                i += 1;
                if i >= args.len() {
                    eprintln!("-c requires a path");
                    exit(2);
                }
                conf = args[i].clone();
            }
            "-t" | "--test" => check_only = true,
            "-h" | "--help" => {
                usage();
                return;
            }
            other => {
                eprintln!("unknown argument: {}", other);
                usage();
                exit(2);
            }
        }
        i += 1;
    }

    let cfg = match config::Config::load(&conf) {
        Ok(c) => c,
        Err(e) => {
            eprintln!("config error: {}", e);
            exit(1);
        }
    };
    if check_only {
        println!(
            "configuration {} is valid ({} routes, {} upstreams)",
            conf,
            cfg.routes.len(),
            cfg.upstreams.len()
        );
        return;
    }

    let app = match server::App::new(cfg, conf) {
        Ok(a) => a,
        Err(e) => {
            eprintln!("startup failed: {}", e);
            exit(1);
        }
    };
    if let Err(e) = server::run(app.clone()) {
        eprintln!("runtime error: {}", e);
        server::shutdown(&app);
        exit(1);
    }
    server::shutdown(&app);
}
