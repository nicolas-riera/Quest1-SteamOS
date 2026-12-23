//! The tips of the installing page (lang/*.json, "tip-1"...): which one comes next, and how long it stays.
use std::time::Duration;

/// The time to read a text, and a margin. A Chinese, Japanese or Korean character says more than a letter.
pub fn duration(text: &str) -> Duration {
    let seconds: f64 = 2.5 + text.chars().filter(|c| *c != '\u{200b}').map(|c| if dense(c) { 1.0 / 6.5 } else { 1.0 / 15.0 }).sum::<f64>();
    Duration::from_secs_f64(seconds.clamp(5.0, 14.0))
}

/// Kana, hangul, ideographs and their full-width punctuation.
fn dense(c: char) -> bool {
    matches!(c, '\u{1100}'..='\u{11ff}' | '\u{3000}'..='\u{9fff}' | '\u{ac00}'..='\u{d7af}' | '\u{f900}'..='\u{faff}' | '\u{ff00}'..='\u{ff60}')
}

/// All of them in a random order, then all of them again in another.
#[derive(Default)]
pub struct Deck {
    order: Vec<usize>,
    at: usize,
}

impl Deck {
    /// The next of `count` tips, 0 when there is none.
    pub fn next(&mut self, count: usize) -> usize {
        if self.at >= self.order.len() || self.order.len() != count {
            let last = self.at.checked_sub(1).and_then(|i| self.order.get(i).copied());
            self.order = (0..count).collect();
            crate::covers::shuffle(&mut self.order);
            // not the same one twice in a row, from one round to the next
            if count > 1 && self.order.first().copied() == last {
                self.order.swap(0, count - 1);
            }
            self.at = 0;
        }
        self.at += 1;
        self.order.get(self.at - 1).copied().unwrap_or(0)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_longer_text_stays_longer_within_bounds() {
        let secs = |s: &str| duration(s).as_secs_f64();
        assert_eq!(secs(""), 5.0);
        assert!((secs(&"a".repeat(90)) - 8.5).abs() < 0.01);
        assert_eq!(secs(&"a".repeat(500)), 14.0);
        for c in ["あ", "串", "팁", "。"] {
            assert!((secs(&c.repeat(39)) - 8.5).abs() < 0.01, "{c}");
        }
        // Thai's marks where a line may break are not read
        assert_eq!(secs(&"a\u{200b}".repeat(90)), secs(&"a".repeat(90)));
    }

    #[test]
    fn every_tip_shows_once_before_one_comes_back() {
        let mut deck = Deck::default();
        let mut last = usize::MAX;
        for _ in 0..50 {
            let mut round: Vec<_> = (0..7).map(|_| deck.next(7)).collect();
            assert_ne!(round[0], last);
            last = round[6];
            round.sort();
            assert_eq!(round, (0..7).collect::<Vec<_>>());
        }
        assert_eq!(Deck::default().next(0), 0);
    }

    #[test]
    fn a_start_is_not_always_the_same() {
        let firsts: std::collections::HashSet<_> = (0..100).map(|_| Deck::default().next(20)).collect();
        assert!(firsts.len() > 5);
    }
}
