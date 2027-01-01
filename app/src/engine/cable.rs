//! The way to the headset. It always has the same address on its USB network, and gives the PC the same one. Another network of this PC may have
//! these addresses too (a router's, a virtual machine's: issue #276): the system then has two ways to the same address, and takes the one it
//! likes better. So what goes to the headset leaves by its cable, whatever the routes say. No setting of the PC is changed for it, and it
//! takes no administrator. A Linux that leaves the cable without an address is nm.rs' matter.
use std::collections::HashMap;
use std::io;
use std::net::{IpAddr, Ipv4Addr, Shutdown, SocketAddr, TcpListener, TcpStream, UdpSocket};
use std::sync::{Arc, Mutex, Once};
use std::time::Duration;

pub const HEADSET: Ipv4Addr = Ipv4Addr::new(192, 168, 77, 1);
/// The one address that the headset gives a PC, in SteamOS as in the installer (device/native-setup.sh, initrd/init, installer/micro-init).
/// The end of the cable is known by it.
const PC: Ipv4Addr = Ipv4Addr::new(192, 168, 77, 2);

/// This PC's other networks, before an installation: the headset gives no address yet.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Others {
    #[default]
    Elsewhere,
    /// One of them has the headset's addresses. The headset is reached all the same.
    Same,
    /// It keeps the headset from being reached. This PC itself has the headset's address there (its end of a virtual machine's network,
    /// mostly): the system keeps what is meant for that address, whatever way it is told to take. Or this Linux drops what comes by another
    /// way than its own.
    Taken,
}

pub fn others() -> Others {
    if cfg!(test) && !made_up() {
        return Others::Elsewhere; // (this PC's own networks are no test's)
    }
    if has(HEADSET) {
        return Others::Taken;
    }
    match route().is_some_and(same) {
        true if strict() => Others::Taken,
        true => Others::Same,
        false => Others::Elsewhere,
    }
}

/// Does this Linux drop what comes in by an interface that it would not answer by (rp_filter 1)? For an interface that is still to come.
fn strict() -> bool {
    let of = |who: &str| std::fs::read_to_string(format!("/proc/sys/net/ipv4/conf/{who}/rp_filter")).ok()?.trim().parse::<u8>().ok();
    cfg!(target_os = "linux") && of("all").max(of("default")) == Some(1)
}

/// Is `own` on a network of the headset's addresses that is not a headset's cable (another one may be plugged in)? Without such a network the
/// way there is the one to the internet.
fn same(own: Ipv4Addr) -> bool {
    own != PC && own.octets()[..3] == HEADSET.octets()[..3]
}

/// Is it an address of this PC?
fn has(address: Ipv4Addr) -> bool {
    UdpSocket::bind((address, 0)).is_ok()
}

/// The address this PC has on the way to the headset that its routes give. Nothing is sent.
fn route() -> Option<Ipv4Addr> {
    let s = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)).ok()?;
    s.connect((HEADSET, 9)).ok()?;
    match s.local_addr().ok()?.ip() {
        IpAddr::V4(a) => Some(a),
        IpAddr::V6(_) => None,
    }
}

/// The interfaces of this PC that have `address`, the last one that came first: the headset's is made anew at each of its starts.
/// On Windows the address is enough: what leaves from it leaves by its interface (the "strong host model", the default since Vista), so
/// they have no name here.
#[cfg(windows)]
fn interfaces(address: Ipv4Addr) -> Vec<String> {
    if has(address) { vec![String::new()] } else { Vec::new() }
}

#[cfg(unix)]
fn interfaces(address: Ipv4Addr) -> Vec<String> {
    let mut all: Vec<(u32, String)> = Vec::new();
    unsafe {
        let mut first = std::ptr::null_mut();
        if libc::getifaddrs(&mut first) != 0 {
            return Vec::new();
        }
        let mut at = first;
        while let Some(i) = at.as_ref() {
            at = i.ifa_next;
            if i.ifa_addr.is_null() || i32::from((*i.ifa_addr).sa_family) != libc::AF_INET {
                continue;
            }
            let a = std::ptr::read_unaligned(i.ifa_addr.cast::<libc::sockaddr_in>()).sin_addr.s_addr;
            if Ipv4Addr::from(u32::from_be(a)) == address {
                all.push((libc::if_nametoindex(i.ifa_name), std::ffi::CStr::from_ptr(i.ifa_name).to_string_lossy().into_owned()));
            }
        }
        libc::freeifaddrs(first);
    }
    all.sort_by(|a, b| b.cmp(a));
    all.into_iter().map(|(_, name)| name).collect()
}

/// Do the routes lead to the cable by themselves?
fn straight() -> bool {
    route() == Some(PC) && interfaces(PC).len() < 2
}

/// A connection to `to` from the address `own` of `interface`, by that interface.
fn leave(interface: &str, own: Ipv4Addr, to: SocketAddr, time: Duration) -> io::Result<TcpStream> {
    use socket2::{Domain, Socket, Type};
    let s = Socket::new(Domain::IPV4, Type::STREAM, None)?;
    // Linux and macOS choose the way by where it goes only, so they are told the interface
    #[cfg(target_os = "linux")]
    let bound = s.bind_device(Some(interface.as_bytes()));
    #[cfg(target_os = "macos")]
    let bound = {
        let name = std::ffi::CString::new(interface).map_err(io::Error::other)?;
        s.bind_device_by_index_v4(std::num::NonZeroU32::new(unsafe { libc::if_nametoindex(name.as_ptr()) }))
    };
    #[cfg(windows)]
    let bound: io::Result<()> = Ok(_ = interface);
    // (Linux before 5.7 keeps this for root: no loss where there is one way only)
    if let Err(e) = bound
        && !straight()
    {
        return Err(e);
    }
    s.bind(&SocketAddr::from((own, 0)).into())?;
    s.connect_timeout(&to.into(), time)?;
    Ok(s.into())
}

/// A connection to a port of the headset, by its cable. An error at once without a cable.
pub fn connect(port: u16, time: Duration) -> io::Result<TcpStream> {
    if cfg!(test) && !made_up() {
        panic!("a test reaches for the headset of this PC");
    }
    if has(HEADSET) {
        static SAID: Once = Once::new();
        SAID.call_once(|| crate::logs::line(&format!("{HEADSET} is an address of this PC itself, on another network: the headset cannot be reached")));
        return Err(io::ErrorKind::AddrInUse.into());
    }
    // (one alone: a port that the headset keeps closed is not to be looked for on the other network)
    match interfaces(PC).first() {
        Some(cable) => leave(cable, PC, (HEADSET, port).into(), time),
        None => {
            #[cfg(target_os = "linux")]
            super::nm::see_to_it();
            Err(io::ErrorKind::NetworkUnreachable.into())
        }
    }
}

/// Did a headset give this PC its address?
#[cfg(target_os = "linux")]
pub fn there() -> bool {
    !interfaces(PC).is_empty()
}

/// Is a headset there on USB, without its network? Linux alone is asked: elsewhere the system takes it up by itself.
pub fn stranded() -> bool {
    #[cfg(target_os = "linux")]
    return super::nm::stranded();
    #[cfg(not(target_os = "linux"))]
    false
}

/// Is there a cable, and do the routes lead somewhere else?
pub fn beside() -> bool {
    !straight() && !has(HEADSET) && !interfaces(PC).is_empty()
}

/// Where a program that chooses no way of its own (ssh, the system's file sharing, an HTTP library) finds this port of the headset: at the
/// headset itself, or at a door of this PC that leads there when another network is in the way. Asked for each connection: the cable comes and
/// goes. A door stays as long as the app runs.
pub fn way(port: u16) -> SocketAddr {
    static DOORS: Mutex<Option<HashMap<u16, SocketAddr>>> = Mutex::new(None);
    let there = (HEADSET, port).into();
    if !beside() {
        return there;
    }
    let mut doors = DOORS.lock().unwrap();
    let doors = doors.get_or_insert_default();
    if let Some(d) = doors.get(&port) {
        return *d;
    }
    match door(move || connect(port, Duration::from_secs(5))) {
        Ok(d) => {
            crate::logs::line(&format!("another network of this PC has the headset's addresses: its port {port} is reached by the cable's own way"));
            doors.insert(port, d);
            d
        }
        Err(e) => {
            crate::logs::line(&format!("no way of its own to the headset's port {port}: {e}"));
            there
        }
    }
}

/// An address of this PC, for its own programs alone, where each connection goes on through one that `out` makes.
fn door(out: impl Fn() -> io::Result<TcpStream> + Send + Sync + 'static) -> io::Result<SocketAddr> {
    let l = TcpListener::bind((Ipv4Addr::LOCALHOST, 0))?;
    let (at, out) = (l.local_addr()?, Arc::new(out));
    std::thread::Builder::new().spawn(move || {
        for program in l.incoming().flatten() {
            let out = out.clone();
            // (without a thread for it, it is closed: the program hears that nobody is there)
            let _ = std::thread::Builder::new().spawn(move || _ = out().and_then(|headset| carry(program, headset)));
        }
    })?;
    Ok(at)
}

fn carry(program: TcpStream, headset: TcpStream) -> io::Result<()> {
    program.set_nodelay(true)?;
    headset.set_nodelay(true)?;
    let ends = Arc::new((program, headset));
    let up = ends.clone();
    let up = std::thread::Builder::new().spawn(move || {
        let _ = io::copy(&mut &up.0, &mut &up.1);
        // the program is gone: nobody is left to hear the headset
        super::agent::close(&up.1);
    })?;
    let _ = io::copy(&mut &ends.1, &mut &ends.0);
    let _ = ends.0.shutdown(Shutdown::Write); // (what was sent still arrives; the program then closes its side)
    let _ = up.join();
    Ok(())
}

/// A test that runs in networks made for it, where the headset's address leads to nothing of this PC's.
#[cfg(test)]
fn made_up() -> bool {
    std::env::var_os("Q1_MADE_UP_NETWORKS").is_some()
}
#[cfg(not(test))]
fn made_up() -> bool {
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{Read, Write};

    #[test]
    fn which_networks_are_in_the_way() {
        let same = |a: &str| same(a.parse().unwrap());
        assert!(same("192.168.77.1") && same("192.168.77.100"));
        assert!(!same("192.168.77.2") && !same("192.168.1.20") && !same("198.18.0.1"));
        // what the headset gives, in each of the systems that give it
        for (file, line) in [
            (include_str!("../../../initrd/init"), "\nend 192.168.77.2\n"),
            (include_str!("../../../installer/micro-init"), "\nend 192.168.77.2\n"),
            (include_str!("../../../device/native-setup.sh"), "\nPoolOffset=2\nPoolSize=1\n"),
        ] {
            assert!(file.replace('\r', "").contains(line), "{line}");
        }
    }

    #[test]
    fn a_connection_leaves_from_the_address_it_is_told() {
        let here = Ipv4Addr::LOCALHOST;
        assert!(has(here) && !has(Ipv4Addr::new(192, 0, 2, 1)));
        assert!(interfaces(Ipv4Addr::new(192, 0, 2, 1)).is_empty());
        let i = interfaces(here);
        assert_eq!(i.len(), 1);
        let l = TcpListener::bind((here, 0)).unwrap();
        let s = leave(&i[0], here, l.local_addr().unwrap(), Duration::from_secs(5)).unwrap();
        assert_eq!(l.accept().unwrap().1, s.local_addr().unwrap());
        assert_eq!(s.local_addr().unwrap().ip(), here);
    }

    #[test]
    fn a_door_leads_both_ways_and_closes_with_either_end() {
        let headset = TcpListener::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
        let to = headset.local_addr().unwrap();
        let door = door(move || TcpStream::connect(to)).unwrap();
        assert!(door.ip().is_loopback());
        let open = || {
            let program = TcpStream::connect(door).unwrap();
            let (far, _) = headset.accept().unwrap();
            for s in [&program, &far] {
                s.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
            }
            (program, far)
        };
        // more than what waits on the way, and the end of it
        let sent: Vec<u8> = (0..3_000_000u32).map(|n| (n % 251) as u8).collect();
        let (mut program, mut far) = open();
        program.write_all(b"question").unwrap();
        let mut b = [0; 8];
        far.read_exact(&mut b).unwrap();
        assert_eq!(&b, b"question");
        let all = sent.clone();
        std::thread::spawn(move || far.write_all(&all)); // (and closes it)
        let mut got = Vec::new();
        program.read_to_end(&mut got).unwrap();
        assert!(got == sent, "{} bytes", got.len());
        // the program goes: the headset hears it
        let (program, mut far) = open();
        drop(program);
        assert!(!matches!(far.read(&mut b), Ok(1..)));
    }

    #[test]
    fn a_door_to_nobody_closes() {
        let door = door(|| Err(io::ErrorKind::TimedOut.into())).unwrap();
        let mut s = TcpStream::connect(door).unwrap();
        s.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
        let e = s.read(&mut [0; 1]);
        assert!(!matches!(&e, Ok(1..)) && !e.is_err_and(|e| matches!(e.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut)), "still open");
    }

    /// "$1", "$2": the addresses of this PC and of the other machine on the other network, "" without one. "$5": rp_filter, 2 as systemd sets
    /// it. Each network, and this PC, in a namespace of its own.
    #[cfg(target_os = "linux")]
    const NETWORKS: &str = r#"
        set -e
        started=
        trap 'kill $started || :' EXIT
        ip link set lo up
        network() { # its name, this PC's address there, the other machine's and what it is
            unshare --net sleep 60 >/dev/null 2>&1 & far=$!
            started="$started $far"
            while [ "$(readlink /proc/$far/ns/net)" = "$(readlink /proc/$$/ns/net)" ]; do sleep 0.05; done
            ip link add $1 type veth peer name far netns $far
            nsenter --target $far --net sh -c "ip addr add $3/24 dev far; ip link set far up"
            ip addr add $2/24 dev $1; ip link set $1 up
            Q1_MADE_UP_NETWORKS=$4 nsenter --target $far --net "$me" --exact "$test" >/dev/null 2>&1 &
            started="$started $!"
        }
        me=$3 test=$4
        [ -z "$1" ] || network home "$1" "$2" other
        network cable 192.168.77.2 192.168.77.1 headset
        for f in /proc/sys/net/ipv4/conf/*/rp_filter; do echo $5 > $f; done
        Q1_MADE_UP_NETWORKS=pc "$me" --exact "$test" --nocapture
    "#;

    #[cfg(target_os = "linux")]
    #[test]
    fn the_headset_is_reached_beside_a_network_with_its_addresses() {
        const ME: &str = "engine::cable::tests::the_headset_is_reached_beside_a_network_with_its_addresses";
        match std::env::var("Q1_MADE_UP_NETWORKS").as_deref() {
            Ok("pc") => return on_the_pc(),
            Ok(who) => {
                // (a port that the headset does not have)
                let _more = (who == "other").then(|| TcpListener::bind((Ipv4Addr::UNSPECIFIED, 8076)).unwrap());
                let l = TcpListener::bind((Ipv4Addr::UNSPECIFIED, 8077)).unwrap();
                l.incoming().flatten().for_each(|mut c| _ = c.write_all(who.as_bytes()));
            }
            Err(_) => {}
        }
        let run = |by: &[&str], command: &[&str]| {
            let mut all = by.iter().chain(command);
            std::process::Command::new(all.next().unwrap()).args(all).stdin(std::process::Stdio::null()).output()
        };
        let ways: [&[&str]; 2] = [&["unshare", "--user", "--map-root-user", "--net"], &["sudo", "-n", "unshare", "--net"]];
        let Some(by) = ways.into_iter().find(|by| run(by, &["ip", "link"]).is_ok_and(|o| o.status.success())) else {
            return eprintln!("not run: no network of its own can be made here");
        };
        let me = std::env::current_exe().unwrap();
        let all = [
            ("", "", "2"),
            ("192.168.77.50", "192.168.77.1", "2"),
            ("192.168.77.50", "192.168.77.1", "1"),
            ("192.168.77.2", "192.168.77.1", "2"),
            ("192.168.77.1", "192.168.77.9", "2"),
        ];
        for (own, theirs, filter) in all {
            let o = run(by, &["sh", "-c", NETWORKS, "sh", own, theirs, me.to_str().unwrap(), ME, filter]).unwrap();
            assert!(o.status.success(), "{own}: {}{}", String::from_utf8_lossy(&o.stdout), String::from_utf8_lossy(&o.stderr));
        }
    }

    #[cfg(target_os = "linux")]
    fn on_the_pc() {
        let there = SocketAddr::from((HEADSET, 8077));
        let who = |s: io::Result<TcpStream>| {
            let mut said = String::new();
            s.and_then(|mut s| s.read_to_string(&mut said)).map(|_| said)
        };
        let by_the_routes = || who(TcpStream::connect_timeout(&there, Duration::from_secs(2)));
        let by_the_cable = || who(connect(8077, Duration::from_secs(2)));
        // (their servers start meanwhile)
        let start = std::time::Instant::now();
        while by_the_routes().is_err() && !has(HEADSET) && start.elapsed() < Duration::from_secs(20) {
            std::thread::sleep(Duration::from_millis(50));
        }
        if has(HEADSET) {
            assert_eq!(others(), Others::Taken);
            assert_eq!(by_the_cable().unwrap_err().kind(), io::ErrorKind::AddrInUse);
            return assert_eq!(way(8077), there);
        }
        if strict() {
            assert_eq!(others(), Others::Taken);
            return assert_eq!(by_the_cable().unwrap_err().kind(), io::ErrorKind::TimedOut);
        }
        while by_the_cable().is_err() && start.elapsed() < Duration::from_secs(20) {
            std::thread::sleep(Duration::from_millis(50));
        }
        assert_eq!(by_the_cable().unwrap(), "headset");
        assert_eq!(connect(8076, Duration::from_secs(2)).unwrap_err().kind(), io::ErrorKind::ConnectionRefused);
        if interfaces(PC).len() == 1 && route() == Some(PC) {
            assert_eq!((others(), way(8077), by_the_routes().unwrap().as_str()), (Others::Elsewhere, there, "headset"));
            return;
        }
        assert_eq!(by_the_routes().unwrap(), "other", "the fault this is for");
        let door = way(8077);
        assert!(door.ip().is_loopback() && door == way(8077), "{door}");
        assert_eq!(who(TcpStream::connect(door)).unwrap(), "headset");
    }
}
