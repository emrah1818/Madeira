// SPDX-License-Identifier: GPL-3.0-or-later
// Madeira Converter Exception: see LICENSE-EXCEPTION.md
//
// The built-in WireGuard loopback (docs/JIT.md, "WireGuard Loopback without
// LocalDevVPN").
//
// LocalDevVPN left the App Store in December 2026. The WireGuard app's
// "Loopback" profile (SideStore.conf's tunnel, shared by SideStore,
// SideInstaller and siboot) routes 10.7.0.1 into a WireGuard tunnel whose
// peer is 127.0.0.1:51820. WireGuard cannot hand packets back by itself, so
// some app on the device has to be that peer: this module is it, inside
// Madeira, while Madeira runs. Each IPv4 packet that arrives through the
// tunnel is sent straight back with its source and destination swapped, so
// a connection to 10.7.0.1:62078 reaches this device's own lockdownd, as it
// does through LocalDevVPN. Swapping the two addresses leaves the IPv4 and
// TCP/UDP checksums valid (both are sums over the pair).
//
// The keys are the published ones of that profile: the peer (this end) has
// the private key below, whose public key is the profile's
// `PublicKey = kHDoekeYhBvfW9a9UQ+UCmpbG423eejTjcjW+DT+JF0=`; the client is
// the profile's own key pair, public `ow01dGyrgRSrjln9bGb6fx0FwY5XKSVMTaoKQ2GDSkM=`.
// They protect nothing: the tunnel never leaves the device.

use std::ffi::CStr;
use std::net::{SocketAddr, SocketAddrV4, UdpSocket};
use std::os::raw::{c_char, c_int};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::Duration;

use base64::Engine;
use base64::engine::general_purpose::STANDARD;
use boringtun::noise::{Tunn, TunnResult};
use boringtun::x25519::{PublicKey, StaticSecret};

const PEER_PRIVATE: &str = "UI+sCDEketXDq6vOAidLe0mYiHogMh1TA2zg3CqlxEA=";
const CLIENT_PUBLIC: &str = "ow01dGyrgRSrjln9bGb6fx0FwY5XKSVMTaoKQ2GDSkM=";

struct Running {
    stop: Arc<AtomicBool>,
    /// Cleared when the thread ends by itself (its socket went bad).
    alive: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

static RUNNING: Mutex<Option<Running>> = Mutex::new(None);

/// The WireGuard app's socket, as the last packet came from it: Madeira hands it to its
/// JIT helper, whose own responder starts the next session there at once.
static LAST_PEER: Mutex<Option<SocketAddr>> = Mutex::new(None);

fn key32(text: &str) -> Option<[u8; 32]> {
    let bytes = STANDARD.decode(text).ok()?;
    <[u8; 32]>::try_from(bytes.as_slice()).ok()
}

fn send(socket: &UdpSocket, bytes: &[u8], to: SocketAddr) {
    if let Err(e) = socket.send_to(bytes, to) {
        eprintln!("[jit-wg] send failed: {e}");
    }
}

fn serve(socket: UdpSocket, stop: Arc<AtomicBool>, alive: Arc<AtomicBool>, mut tunnel: Tunn,
         initiate: Option<SocketAddr>) {
    let mut failures = 0u32;
    let mut inbound = [0u8; 2048];
    let mut plain = [0u8; 2176];
    let mut outbound = [0u8; 2176];
    let mut packets: u64 = 0;
    let mut peer: Option<SocketAddr> = initiate;
    // A new responder for a tunnel whose session is with an earlier one (Madeira before
    // its JIT helper took over): the WireGuard app would wait up to 15 s before it shakes
    // hands again, so this side starts the handshake itself.
    if let Some(to) = initiate {
        if let TunnResult::WriteToNetwork(b) = tunnel.format_handshake_initiation(&mut outbound, true) {
            send(&socket, b, to);
            eprintln!("[jit-wg] handshake sent to {to}");
        }
    }
    while !stop.load(Ordering::Relaxed) {
        let (size, from) = match socket.recv_from(&mut inbound) {
            Ok(got) => got,
            Err(e) if matches!(e.kind(), std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut) => {
                // Keep the session's timers going between packets.
                if let (Some(to), TunnResult::WriteToNetwork(b)) = (peer, tunnel.update_timers(&mut outbound)) {
                    send(&socket, b, to);
                }
                continue;
            }
            Err(e) => {
                failures += 1;
                eprintln!("[jit-wg] receive failed: {e}");
                if failures >= 20 {
                    break;
                }
                std::thread::sleep(Duration::from_millis(50));
                continue;
            }
        };
        failures = 0;
        if peer != Some(from) {
            *LAST_PEER.lock().unwrap_or_else(|e| e.into_inner()) = Some(from);
        }
        peer = Some(from);
        match tunnel.decapsulate(Some(from.ip()), &inbound[..size], &mut plain) {
            TunnResult::WriteToNetwork(b) => {
                // A handshake answer or a cookie; then flush anything queued.
                send(&socket, b, from);
                loop {
                    match tunnel.decapsulate(Some(from.ip()), &[], &mut plain) {
                        TunnResult::WriteToNetwork(b) => send(&socket, b, from),
                        _ => break,
                    }
                }
            }
            TunnResult::WriteToTunnelV4(packet, _) => {
                if packet.len() >= 20 {
                    for i in 0..4 {
                        packet.swap(12 + i, 16 + i);
                    }
                    if let TunnResult::WriteToNetwork(b) = tunnel.encapsulate(packet, &mut outbound) {
                        send(&socket, b, from);
                    }
                    packets += 1;
                    if packets == 1 {
                        eprintln!("[jit-wg] first packet reflected for {from}");
                    }
                }
            }
            TunnResult::WriteToTunnelV6(..) => {}
            TunnResult::Done => {}
            TunnResult::Err(e) => eprintln!("[jit-wg] decapsulate: {e:?}"),
        }
    }
    alive.store(false, Ordering::Relaxed);
    eprintln!("[jit-wg] stopped after {packets} packets");
}

/// Starts the loopback peer on `bind` ("127.0.0.1:51820"). 0: running (or was
/// already); -1: bad address; -2: bad key; -3: the port is taken (another app,
/// such as SideStore or siboot, already answers the tunnel: that works too);
/// -4: the thread could not start.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn madeira_wg_loopback_start(bind: *const c_char) -> c_int {
    unsafe { start(bind, None) }
}

/// As madeira_wg_loopback_start, then a handshake to `peer` ("127.0.0.1:port", the
/// WireGuard app's socket from madeira_wg_loopback_peer); NULL or "" = none.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn madeira_wg_loopback_start_to(bind: *const c_char, peer: *const c_char) -> c_int {
    let initiate = if peer.is_null() {
        None
    } else {
        (unsafe { CStr::from_ptr(peer) }).to_str().ok().and_then(|t| t.parse::<SocketAddr>().ok())
    };
    unsafe { start(bind, initiate) }
}

/// Writes the WireGuard app's last socket ("127.0.0.1:port", NUL-terminated) to `buf`;
/// its length, or -1 when none was seen or `len` is too small.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn madeira_wg_loopback_peer(buf: *mut c_char, len: usize) -> c_int {
    let Some(peer) = *LAST_PEER.lock().unwrap_or_else(|e| e.into_inner()) else { return -1 };
    let text = peer.to_string();
    if buf.is_null() || text.len() + 1 > len {
        return -1;
    }
    unsafe {
        std::ptr::copy_nonoverlapping(text.as_ptr(), buf as *mut u8, text.len());
        *buf.add(text.len()) = 0;
    }
    text.len() as c_int
}

unsafe fn start(bind: *const c_char, initiate: Option<SocketAddr>) -> c_int {
    let mut running = RUNNING.lock().unwrap_or_else(|e| e.into_inner());
    if running.is_some() {
        return 0;
    }
    if bind.is_null() {
        return -1;
    }
    let Ok(text) = (unsafe { CStr::from_ptr(bind) }).to_str() else { return -1 };
    let Ok(addr) = text.parse::<SocketAddrV4>() else { return -1 };
    let (Some(private), Some(client)) = (key32(PEER_PRIVATE), key32(CLIENT_PUBLIC)) else { return -2 };
    let socket = match UdpSocket::bind(addr) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("[jit-wg] bind {addr} failed: {e}");
            return -3;
        }
    };
    let _ = socket.set_read_timeout(Some(Duration::from_millis(100)));
    let tunnel = Tunn::new(StaticSecret::from(private), PublicKey::from(client), None, None, 0, None);
    let stop = Arc::new(AtomicBool::new(false));
    let flag = stop.clone();
    let alive = Arc::new(AtomicBool::new(true));
    let alive_flag = alive.clone();
    let thread = match std::thread::Builder::new()
        .name("madeira-wg-loopback".into())
        .spawn(move || serve(socket, flag, alive_flag, tunnel, initiate))
    {
        Ok(t) => t,
        Err(_) => return -4,
    };
    eprintln!("[jit-wg] answering the WireGuard Loopback profile on {addr}");
    *running = Some(Running { stop, alive, thread: Some(thread) });
    0
}

/// Stops the loopback peer; 0 when it was running, -1 when it was not.
#[unsafe(no_mangle)]
pub extern "C" fn madeira_wg_loopback_stop() -> c_int {
    let taken = RUNNING.lock().unwrap_or_else(|e| e.into_inner()).take();
    match taken {
        Some(mut r) => {
            r.stop.store(true, Ordering::Relaxed);
            if let Some(t) = r.thread.take() {
                let _ = t.join();
            }
            0
        }
        None => -1,
    }
}

/// 1 while the loopback peer runs and its socket works; 0 otherwise (start it
/// again after madeira_wg_loopback_stop).
#[unsafe(no_mangle)]
pub extern "C" fn madeira_wg_loopback_running() -> c_int {
    RUNNING
        .lock()
        .map(|r| r.as_ref().is_some_and(|r| r.alive.load(Ordering::Relaxed)) as c_int)
        .unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The WireGuard app's side of the "Loopback" profile, through a real handshake.
    #[test]
    fn reflects_a_packet_for_the_loopback_profile() {
        let bind = std::ffi::CString::new("127.0.0.1:51829").unwrap();
        assert_eq!(unsafe { madeira_wg_loopback_start(bind.as_ptr()) }, 0);
        let client_private = key32("AIIeeUDvk3NeAFJ9BWCQvPJize/9WZibMnGJ/0rt5k4=").unwrap();
        let peer_public = key32("kHDoekeYhBvfW9a9UQ+UCmpbG423eejTjcjW+DT+JF0=").unwrap();
        let mut client = Tunn::new(StaticSecret::from(client_private), PublicKey::from(peer_public), None, None, 1, None);
        let sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        sock.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
        sock.connect("127.0.0.1:51829").unwrap();
        // An IPv4/TCP SYN from 10.7.0.10 to 10.7.0.1:62078 (checksums are not checked here).
        let mut ip = vec![0u8; 40];
        ip[0] = 0x45; ip[3] = 40; ip[8] = 64; ip[9] = 6;
        ip[12..16].copy_from_slice(&[10, 7, 0, 10]);
        ip[16..20].copy_from_slice(&[10, 7, 0, 1]);
        ip[22..24].copy_from_slice(&62078u16.to_be_bytes());
        let mut out = [0u8; 2176];
        let mut inb = [0u8; 2176];
        let mut got = [0u8; 2048];
        // encapsulate queues the packet and starts the handshake
        if let TunnResult::WriteToNetwork(b) = client.encapsulate(&ip, &mut out) { sock.send(b).unwrap(); }
        let mut reflected = None;
        for _ in 0..10 {
            let n = match sock.recv(&mut got) { Ok(n) => n, Err(_) => break };
            match client.decapsulate(None, &got[..n], &mut inb) {
                TunnResult::WriteToNetwork(b) => {
                    sock.send(b).unwrap();
                    loop {
                        match client.decapsulate(None, &[], &mut inb) {
                            TunnResult::WriteToNetwork(b) => sock.send(b).unwrap(),
                            _ => break,
                        };
                    }
                }
                TunnResult::WriteToTunnelV4(p, _) => { reflected = Some(p.to_vec()); break; }
                _ => {}
            }
        }
        let p = reflected.expect("no packet came back");
        assert_eq!(&p[12..16], &[10, 7, 0, 1]);
        assert_eq!(&p[16..20], &[10, 7, 0, 10]);

        // Hand over to a new responder, as Madeira does to its JIT helper: it shakes hands
        // with the client's socket itself, and the client's next packet comes back.
        let mut name = [0 as c_char; 64];
        let n = unsafe { madeira_wg_loopback_peer(name.as_mut_ptr(), name.len()) };
        assert!(n > 0);
        let seen = unsafe { CStr::from_ptr(name.as_ptr()) }.to_str().unwrap().to_string();
        assert_eq!(seen, sock.local_addr().unwrap().to_string());
        madeira_wg_loopback_stop();
        let peer_name = std::ffi::CString::new(seen).unwrap();
        assert_eq!(unsafe { madeira_wg_loopback_start_to(bind.as_ptr(), peer_name.as_ptr()) }, 0);
        let n = sock.recv(&mut got).expect("no handshake from the new responder");
        match client.decapsulate(None, &got[..n], &mut inb) {
            TunnResult::WriteToNetwork(b) => { sock.send(b).unwrap(); }
            other => panic!("unexpected {:?}", std::mem::discriminant(&other)),
        }
        loop {
            match client.decapsulate(None, &[], &mut inb) {
                TunnResult::WriteToNetwork(b) => { sock.send(b).unwrap(); }
                _ => break,
            }
        }
        // The initiator's keepalive confirms the session; only then does the client
        // (the responder of this handshake) send on it.
        let n = sock.recv(&mut got).expect("no keepalive from the new responder");
        let _ = client.decapsulate(None, &got[..n], &mut inb);
        let mut again = None;
        if let TunnResult::WriteToNetwork(b) = client.encapsulate(&ip, &mut out) { sock.send(b).unwrap(); }
        for _ in 0..10 {
            let n = match sock.recv(&mut got) { Ok(n) => n, Err(_) => break };
            match client.decapsulate(None, &got[..n], &mut inb) {
                TunnResult::WriteToTunnelV4(p, _) => { again = Some(p.to_vec()); break; }
                TunnResult::WriteToNetwork(b) => { sock.send(b).unwrap(); }
                _ => {}
            }
        }
        madeira_wg_loopback_stop();
        let p = again.expect("no packet came back from the new responder");
        assert_eq!(&p[12..16], &[10, 7, 0, 1]);
    }
}
