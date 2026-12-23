//! The two films of the first page, silent: AV1 in the simplest container (IVF), decoded here so that nothing has to be installed.
use re_rav1d::dav1d::{Decoder, Error, Picture, PlanarImageComponent as C, Settings};
use slint::{Rgba8Pixel, SharedPixelBuffer};
use std::time::{Duration, Instant};

pub const BOOT: &[u8] = include_bytes!("../assets/boot.ivf");
pub const FILM: &[u8] = include_bytes!("../assets/film.ivf");

pub type Frame = SharedPixelBuffer<Rgba8Pixel>;

fn u32_at(d: &[u8], i: usize) -> usize {
    u32::from_le_bytes(d[i..i + 4].try_into().unwrap()) as usize
}

/// Plays `data` at its own pace until `show` returns false or, without `again`, to its end. Pictures that are late are left out.
pub fn play(data: &'static [u8], again: bool, mut show: impl FnMut(Frame) -> bool) {
    let rate = u32_at(data, 16) as f64 / u32_at(data, 20).max(1) as f64;
    let mut s = Settings::new();
    s.set_n_threads(2);
    s.set_max_frame_delay(1);
    let Ok(mut dec) = Decoder::with_settings(&s) else { return };
    let start = Instant::now();
    let mut n = 0u32;
    loop {
        let mut at = 32;
        while at + 12 <= data.len() {
            let size = u32_at(data, at);
            let frame = &data[at + 12..at + 12 + size];
            at += 12 + size;
            if matches!(dec.send_data(frame, None, None, None), Err(e) if e != Error::Again) {
                return;
            }
            while let Ok(p) = dec.get_picture() {
                let due = start + Duration::from_secs_f64(n as f64 / rate.max(1.0));
                n += 1;
                let now = Instant::now();
                if now > due + Duration::from_millis(40) {
                    continue;
                }
                let f = rgba(&p);
                std::thread::sleep(due.saturating_duration_since(Instant::now()));
                if !show(f) {
                    return;
                }
                let _ = dec.send_pending_data();
            }
        }
        if !again {
            return;
        }
        dec.flush();
    }
}

/// One picture of a film, for the places that cannot play it.
pub fn still(data: &'static [u8], seconds: f64) -> Option<Frame> {
    let mut out = None;
    let mut s = Settings::new();
    s.set_max_frame_delay(1);
    let mut dec = Decoder::with_settings(&s).ok()?;
    let rate = u32_at(data, 16) as f64 / u32_at(data, 20).max(1) as f64;
    let (mut at, mut n) = (32, 0.0);
    while at + 12 <= data.len() && n / rate <= seconds {
        let size = u32_at(data, at);
        let _ = dec.send_data(&data[at + 12..at + 12 + size], None, None, None);
        at += 12 + size;
        while let Ok(p) = dec.get_picture() {
            n += 1.0;
            out = Some(p);
        }
    }
    out.map(|p| rgba(&p))
}

/// BT.709 limited range (what ffmpeg made), 4:2:0, 8 bits.
fn rgba(p: &Picture) -> Frame {
    let (w, h) = (p.width() as usize, p.height() as usize);
    let mut out = Frame::new(w as u32, h as u32);
    let (y, u, v) = (p.plane(C::Y), p.plane(C::U), p.plane(C::V));
    let (sy, su, sv) = (p.stride(C::Y) as usize, p.stride(C::U) as usize, p.stride(C::V) as usize);
    let small = h < 720 && w == h; // the boot animation is BT.601, as its source
    let (rv, gu, gv, bu) = if small { (409, 100, 208, 516) } else { (459, 55, 136, 541) };
    for (j, row) in out.make_mut_slice().chunks_exact_mut(w).enumerate() {
        let (ly, lu, lv) = (&y[j * sy..j * sy + w], &u[j / 2 * su..], &v[j / 2 * sv..]);
        for (i, px) in row.iter_mut().enumerate() {
            let c = 298 * (ly[i] as i32 - 16) + 128;
            let (d, e) = (lu[i / 2] as i32 - 128, lv[i / 2] as i32 - 128);
            let k = |x: i32| (x >> 8).clamp(0, 255) as u8;
            *px = Rgba8Pixel { r: k(c + rv * e), g: k(c - gu * d - gv * e), b: k(c + bu * d), a: 255 };
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn both_films_decode() {
        for (d, w) in [(BOOT, 450), (FILM, 960)] {
            let f = still(d, 1.0).unwrap();
            assert!(f.width() >= w && f.width() < w + 8, "{}", f.width());
        }
        // (how many are shown is the PC's business: those that are late are left out)
        let mut n = 0;
        play(BOOT, false, |_| {
            n += 1;
            n < 5
        });
        assert!(n > 0);
    }
}
