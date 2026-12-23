//! The cable's dots: each one leaves one end and arrives at the other. More data, more of them and faster, within what the eye
//! can rest on: at 30 MB/s twelve dots crossed in 0.9 s each, which was unpleasant to have on the screen (2026-12-23).
use std::collections::VecDeque;

/// Under this (bytes a second) nothing leaves.
pub const QUIET: f64 = 500.0;

/// 0 at 1 kB/s and less, 1 at 100 MB/s and more: a cable goes from one to the other, so each tenfold counts the same.
fn strength(rate: f64) -> f64 {
    ((rate / 1e3).max(1.0).log10() / 1e5f64.log10()).min(1.0)
}

/// Seconds from one end to the other.
fn takes(rate: f64) -> f64 {
    3.6 - 1.2 * strength(rate)
}

/// Seconds from one dot to the next: six of them on their way at the most.
fn apart(rate: f64) -> f64 {
    1.8 * (0.4f64 / 1.8).powf(strength(rate))
}

/// One way of the cable. Times are seconds of any clock.
#[derive(Default)]
pub struct Flow {
    left: Option<f64>,
    flying: VecDeque<f64>, // when each arrives, the first to leave first
}

impl Flow {
    /// What happens now: how many dots have arrived (the oldest), and the seconds that a new one takes, if one leaves.
    pub fn step(&mut self, now: f64, rate: f64) -> (usize, Option<f64>) {
        let before = self.flying.len();
        while self.flying.front().is_some_and(|t| *t <= now) {
            self.flying.pop_front();
        }
        let arrived = before - self.flying.len();
        if rate < QUIET || self.left.is_some_and(|t| now < t + apart(rate)) {
            return (arrived, None);
        }
        // never before the one ahead, however fast the data has become: none passes another
        let arrives = (now + takes(rate)).max(self.flying.back().map_or(0.0, |t| t + apart(rate) / 2.0));
        self.left = Some(now);
        self.flying.push_back(arrives);
        (arrived, Some(arrives - now))
    }

    /// When something happens next at this rate, if anything does.
    pub fn next(&self, rate: f64) -> Option<f64> {
        let leaves = (rate >= QUIET).then(|| self.left.map_or(0.0, |t| t + apart(rate)));
        [leaves, self.flying.front().copied()].into_iter().flatten().reduce(f64::min)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Follows `next` for `seconds`: (when it left, when it arrives) of each dot, and how many are still on their way.
    fn run(flow: &mut Flow, from: f64, seconds: f64, rate: impl Fn(f64) -> f64) -> (Vec<(f64, f64)>, i64) {
        let (mut now, mut all, mut there) = (from, Vec::new(), flow.flying.len() as i64);
        while now < from + seconds {
            let (arrived, new) = flow.step(now, rate(now));
            there -= arrived as i64;
            if let Some(t) = new {
                all.push((now, now + t));
                there += 1;
            }
            // (looked at twice a second at least, as the app does)
            now = flow.next(rate(now)).unwrap_or(f64::MAX).clamp(now + 1e-4, now + 0.5);
        }
        (all, there)
    }

    #[test]
    fn more_data_is_more_dots_and_faster_ones() {
        let at = |rate: f64| {
            let (all, _) = run(&mut Flow::default(), 0.0, 20.0, |_| rate);
            (all.len(), all[0].1 - all[0].0)
        };
        let seen: Vec<_> = [600.0, 3e3, 273e3, 7e6, 30e6, 90e6].map(at).into();
        for w in seen.windows(2) {
            assert!(w[1].0 >= w[0].0 && w[1].1 <= w[0].1, "{seen:?}");
        }
        assert!(seen[4].0 > 3 * seen[0].0 && seen[4].1 < 0.75 * seen[0].1, "{seen:?}");
        assert!(seen[5].0 > seen[4].0, "{seen:?}");
        assert_eq!(at(1e12), at(1e8));
    }

    #[test]
    fn the_most_data_is_still_calm() {
        // no more than six on their way, 2 s at least from one end to the other, never three a second
        for rate in [7e6, 30e6, 1e9] {
            let mut flow = Flow::default();
            let (all, there) = run(&mut flow, 0.0, 20.0, |_| rate);
            assert!(there <= 6 && all.len() < 60 && all.iter().all(|(a, b)| b - a >= 2.0), "{rate}: {there} {}", all.len());
        }
    }

    #[test]
    fn no_dot_passes_another_when_the_rate_jumps() {
        let mut flow = Flow::default();
        let (all, _) = run(&mut flow, 0.0, 30.0, |t| if (t as u64).is_multiple_of(3) { 95e6 } else { 1e3 });
        assert!(all.len() > 20);
        for w in all.windows(2) {
            assert!(w[1].0 > w[0].0 && w[1].1 > w[0].1, "{w:?}");
        }
    }

    #[test]
    fn those_on_their_way_arrive_once_the_data_stops() {
        let mut flow = Flow::default();
        let (_, there) = run(&mut flow, 0.0, 5.0, |_| 7e6);
        assert!(there > 2);
        let (new, there) = run(&mut flow, 5.0, 5.0, |_| 0.0);
        assert_eq!((new.len(), there, flow.next(0.0)), (0, 0, None));
    }
}
