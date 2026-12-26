//! How often one sender, and all of them, may post and read. In memory only: an address is never written anywhere.
use crate::config::Config;
use std::collections::HashMap;
use std::hash::{BuildHasher, Hash, RandomState};
use std::net::{IpAddr, Ipv6Addr};
use std::time::{Duration, Instant};

const HOUR: Duration = Duration::from_secs(3600);
const DAY: Duration = Duration::from_secs(86_400);
const MINUTE: Duration = Duration::from_secs(60);
const MAX_CLIENTS: usize = 20_000;
const MAX_PAIRS: usize = 100_000;

/// One sender: an IPv4 address, or an IPv6 /64, which one subscriber has whole.
pub fn key(ip: IpAddr) -> IpAddr {
    match ip.to_canonical() {
        IpAddr::V6(v6) => IpAddr::V6(Ipv6Addr::from_bits(v6.to_bits() & !u128::from(u64::MAX))),
        v4 => v4,
    }
}

struct Window {
    since: Instant,
    n: u32,
}

impl Window {
    fn take(&mut self, now: Instant, length: Duration, max: u32) -> bool {
        if now.duration_since(self.since) >= length {
            *self = Window { since: now, n: 0 };
        }
        self.n = self.n.saturating_add(1);
        self.n <= max
    }
}

pub struct Limits {
    config: Config,
    posts: HashMap<IpAddr, Window>,
    gets: HashMap<IpAddr, Window>,
    forgets: HashMap<IpAddr, Window>,
    games: HashMap<u64, Window>,
    all_posts: Window,
    hasher: RandomState,
}

/// A full table is first emptied of what has expired; if it stays full, whoever is new waits.
fn entry<K: Hash + Eq + Copy>(
    map: &mut HashMap<K, Window>,
    k: K,
    now: Instant,
    length: Duration,
    max: usize,
) -> Option<&mut Window> {
    if map.len() >= max && !map.contains_key(&k) {
        map.retain(|_, w| now.duration_since(w.since) < length);
        if map.len() >= max {
            return None;
        }
    }
    Some(map.entry(k).or_insert(Window { since: now, n: 0 }))
}

fn take(map: &mut HashMap<IpAddr, Window>, ip: IpAddr, now: Instant, max: u32) -> bool {
    entry(map, key(ip), now, HOUR, MAX_CLIENTS).is_some_and(|w| w.take(now, HOUR, max))
}

impl Limits {
    pub fn new(config: Config) -> Limits {
        Limits {
            config,
            posts: HashMap::new(),
            gets: HashMap::new(),
            forgets: HashMap::new(),
            games: HashMap::new(),
            all_posts: Window { since: Instant::now(), n: 0 },
            hasher: RandomState::new(),
        }
    }

    /// Every POST of a report counts, a refused one too.
    pub fn post(&mut self, ip: IpAddr, now: Instant) -> bool {
        take(&mut self.posts, ip, now, self.config.posts_per_client_hour)
    }

    /// A report that is one: a sender's share of one game's numbers, and everybody's share of the machine.
    pub fn report(&mut self, ip: IpAddr, package: &str, now: Instant) -> bool {
        let max = self.config.posts_per_client_game_day;
        let pair = self.hasher.hash_one((key(ip), package));
        entry(&mut self.games, pair, now, DAY, MAX_PAIRS).is_some_and(|w| w.take(now, DAY, max))
            && self.all_posts.take(now, MINUTE, self.config.posts_per_minute)
    }

    pub fn get(&mut self, ip: IpAddr, now: Instant) -> bool {
        take(&mut self.gets, ip, now, self.config.gets_per_client_hour)
    }

    pub fn forget(&mut self, ip: IpAddr, now: Instant) -> bool {
        take(&mut self.forgets, ip, now, self.config.forgets_per_client_hour)
    }
}
