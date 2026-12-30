// Prevents additional console window on Windows in release, DO NOT REMOVE!!
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::OnceLock;
use std::time::Duration;
use tauri::Manager;

const DAEMON_ADDR: SocketAddr =
    SocketAddr::new(std::net::IpAddr::V4(std::net::Ipv4Addr::LOCALHOST), 6930);
const SUPERVISOR_POLL: Duration = Duration::from_secs(2);
const SUPERVISOR_FAILURE_LIMIT: u8 = 3;
const SUPERVISOR_RESTART_LIMIT: u8 = 5;
const SUPERVISOR_STABLE_TICKS: u8 = 30;

static SUPERVISOR_RUNNING: OnceLock<AtomicBool> = OnceLock::new();
static SUPERVISOR_STOP: AtomicBool = AtomicBool::new(false);

fn supervisor_running() -> &'static AtomicBool {
    SUPERVISOR_RUNNING.get_or_init(|| AtomicBool::new(false))
}

fn daemon_port_is_open() -> bool {
    TcpStream::connect_timeout(&DAEMON_ADDR, Duration::from_millis(500)).is_ok()
}

/// How a TLS client begins: TLS 1.2, five common ciphers and curves, and no secrets.
const TLS_HELLO: &[u8] = &[
    0x16, 3, 1, 0, 79, // A record of 79 bytes
    1, 0, 0, 75, 3, 3, // ClientHello of 75 bytes
    b'S', b'n', b'a', b'p', b'L', b'L', b'M', b' ', b'l', b'o', b'o', b'k', b's', b' ', b'f', b'o',
    b'r', b' ', b'i', b't', b's', b' ', b's', b'e', b'r', b'v', b'e', b'r', b' ', b':', b'-', b')',
    0, // No session
    0, 10, 0xc0, 0x2b, 0xc0, 0x2f, 0xc0, 0x09, 0xc0, 0x13, 0, 0x2f, // Ciphers
    1, 0, // No compression
    0, 24, // Extensions
    0, 0x0a, 0, 6, 0, 4, 0, 0x17, 0, 0x1d, // Curves
    0, 0x0d, 0, 10, 0, 8, 4, 3, 8, 4, 4, 1, 8, 7, // Signatures
];

/// The first bytes of what answers, or nothing.
fn first_bytes(address: &SocketAddr, message: &[u8]) -> Vec<u8> {
    let ask = || -> std::io::Result<Vec<u8>> {
        let mut connection = TcpStream::connect_timeout(address, Duration::from_millis(500))?;
        connection.set_read_timeout(Some(Duration::from_secs(2)))?;
        connection.set_write_timeout(Some(Duration::from_secs(2)))?;
        connection.write_all(message)?;
        let mut answer = Vec::new();
        connection.take(5).read_to_end(&mut answer)?;
        Ok(answer)
    };
    ask().unwrap_or_default()
}

/// "http", "https", "none" if nothing listens, or "unknown" if it does not answer.
fn protocol_at(address: &SocketAddr) -> &'static str {
    if TcpStream::connect_timeout(address, Duration::from_millis(500)).is_err() {
        return "none";
    }
    let request = b"GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    if first_bytes(address, request) == b"HTTP/" {
        return "http";
    }
    // A handshake (22) or an alert (21), version 3
    match first_bytes(address, TLS_HELLO)[..] {
        [21 | 22, 3, ..] => "https",
        _ => "unknown",
    }
}

/// The page cannot tell a server with a certificate it refuses from one that does not run.
#[tauri::command(async)]
fn daemon_protocol() -> &'static str {
    protocol_at(&DAEMON_ADDR)
}

fn daemon_executable(app: &tauri::AppHandle) -> Option<std::path::PathBuf> {
    if let Ok(path) = std::env::var("SNAPLLM_CLI_PATH") {
        let candidate = std::path::PathBuf::from(path);
        if candidate.is_file() {
            return Some(candidate);
        }
    }
    let binary = if cfg!(windows) {
        "snapllm.exe"
    } else {
        "snapllm"
    };
    let mut candidates = Vec::new();
    if let Ok(current) = std::env::current_exe() {
        if let Some(parent) = current.parent() {
            candidates.push(parent.join(binary));
            candidates.push(parent.join("resources").join(binary));
        }
    }
    if let Ok(resource) = app.path().resource_dir() {
        candidates.push(resource.join(binary));
    }
    candidates.into_iter().find(|candidate| candidate.is_file())
}

fn cli_command(app: &tauri::AppHandle) -> Command {
    if let Some(path) = daemon_executable(app) {
        return Command::new(path);
    }
    Command::new(if cfg!(windows) {
        "snapllm.exe"
    } else {
        "snapllm"
    })
}

#[tauri::command]
fn daemon_status(app: tauri::AppHandle) -> Result<String, String> {
    let output = cli_command(&app)
        .arg("--daemon-status")
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .output()
        .map_err(|error| format!("SnapLLM CLI is unavailable: {error}"))?;
    if !output.status.success() {
        return Err(String::from_utf8_lossy(&output.stderr).trim().to_string());
    }
    Ok(String::from_utf8_lossy(&output.stdout).trim().to_string())
}

#[tauri::command]
fn daemon_start(app: tauri::AppHandle) -> Result<String, String> {
    // Attach the supervisor even when the daemon was started by the CLI or a
    // login task before Desktop opened. Do not ask the CLI to start a second
    // instance in that case.
    if daemon_port_is_open() {
        if protocol_at(&DAEMON_ADDR) == "https" {
            return Ok("SnapLLM daemon already running with https://".to_string());
        }
        start_daemon_supervisor(app);
        return Ok("SnapLLM daemon already running; supervisor attached".to_string());
    }
    let status = cli_command(&app)
        .args(["--daemon", "--host", "127.0.0.1", "--port", "6930"])
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .map_err(|error| format!("SnapLLM CLI is unavailable: {error}"))?;
    if !status.success() {
        return Err(format!("SnapLLM daemon start failed ({status})"));
    }
    start_daemon_supervisor(app);
    Ok("SnapLLM daemon start requested".to_string())
}

/// Keep the desktop-launched daemon available if it exits unexpectedly.
///
/// The browser build cannot own a local process, but the Tauri shell can. A
/// bounded supervisor closes the gap between a successful `--daemon` spawn and
/// a later child crash without creating an unbounded restart loop. Explicit
/// Stop sets `SUPERVISOR_STOP`, so user shutdown is never undone. A server with a
/// certificate is left alone: this app does not know its options and would start one
/// without encryption.
fn start_daemon_supervisor(app: tauri::AppHandle) {
    SUPERVISOR_STOP.store(false, Ordering::Release);
    if supervisor_running().swap(true, Ordering::AcqRel) {
        return;
    }
    std::thread::spawn(move || {
        let executable = daemon_executable(&app).unwrap_or_else(|| {
            std::path::PathBuf::from(if cfg!(windows) {
                "snapllm.exe"
            } else {
                "snapllm"
            })
        });
        let mut failures = 0u8;
        let mut restarts = 0u8;
        let mut stable_ticks = 0u8;
        loop {
            if SUPERVISOR_STOP.load(Ordering::Acquire) {
                break;
            }
            std::thread::sleep(SUPERVISOR_POLL);
            if daemon_port_is_open() {
                if (failures > 0 || stable_ticks == 0) && protocol_at(&DAEMON_ADDR) == "https" {
                    break;
                }
                failures = 0;
                stable_ticks = stable_ticks.saturating_add(1);
                if stable_ticks >= SUPERVISOR_STABLE_TICKS {
                    // A stable minute earns a fresh bounded restart budget.
                    restarts = 0;
                    stable_ticks = 0;
                }
                continue;
            }
            stable_ticks = 0;
            failures = failures.saturating_add(1);
            if failures < SUPERVISOR_FAILURE_LIMIT || restarts >= SUPERVISOR_RESTART_LIMIT {
                continue;
            }
            failures = 0;
            let _ = Command::new(&executable)
                .args(["--daemon", "--host", "127.0.0.1", "--port", "6930"])
                .stdout(Stdio::null())
                .stderr(Stdio::null())
                .status();
            restarts = restarts.saturating_add(1);
        }
        supervisor_running().store(false, Ordering::Release);
    });
}

#[tauri::command]
fn daemon_stop(app: tauri::AppHandle) -> Result<String, String> {
    SUPERVISOR_STOP.store(true, Ordering::Release);
    let status = cli_command(&app)
        .arg("--daemon-stop")
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .map_err(|error| format!("SnapLLM CLI is unavailable: {error}"))?;
    if !status.success() {
        return Err(format!("SnapLLM daemon stop failed ({status})"));
    }
    Ok("SnapLLM daemon stop requested".to_string())
}

fn main() {
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_fs::init())
        .invoke_handler(tauri::generate_handler![
            daemon_protocol,
            daemon_status,
            daemon_start,
            daemon_stop
        ])
        .run(tauri::generate_context!())
        .expect("error while running SnapLLM Desktop");
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::TcpListener;

    /// Answers each connection like a server would, and closes it.
    fn server(answer: fn(&[u8]) -> &'static [u8]) -> SocketAddr {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let address = listener.local_addr().unwrap();
        std::thread::spawn(move || {
            for connection in listener.incoming() {
                let mut connection = connection.unwrap();
                let mut request = [0; 200];
                let length = connection.read(&mut request).unwrap_or(0);
                let _ = connection.write_all(answer(&request[..length]));
            }
        });
        address
    }

    #[test]
    fn tells_what_the_server_speaks() {
        assert_eq!(protocol_at(&server(|_| b"HTTP/1.1 200 OK\r\n\r\n")), "http");
        let secure = server(|request| match request.first() {
            Some(0x16) => b"\x16\x03\x03\x00\x50",
            _ => b"",
        });
        assert_eq!(protocol_at(&secure), "https");
        let refusing = server(|request| match request.first() {
            Some(0x16) => b"\x15\x03\x03\x00\x02\x02\x28",
            _ => b"\x15\x03\x01\x00\x02\x02\x46",
        });
        assert_eq!(protocol_at(&refusing), "https");
        assert_eq!(protocol_at(&server(|_| b"")), "unknown");
        assert_eq!(protocol_at(&server(|_| b"SSH-2.0")), "unknown");
        let nobody = TcpListener::bind("127.0.0.1:0")
            .unwrap()
            .local_addr()
            .unwrap();
        assert_eq!(protocol_at(&nobody), "none");
    }

    #[test]
    fn the_greeting_has_the_lengths_it_names() {
        assert_eq!(TLS_HELLO.len(), 5 + usize::from(TLS_HELLO[4]));
        assert_eq!(TLS_HELLO.len(), 9 + usize::from(TLS_HELLO[8]));
        let rest = 9 + 2 + 32 + 1 + 12 + 2;
        assert_eq!(TLS_HELLO.len(), rest + 2 + usize::from(TLS_HELLO[rest + 1]));
    }
}
