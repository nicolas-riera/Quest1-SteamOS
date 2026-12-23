//! The boot animation's sound: Vorbis, decoded here, played by what the system has. Without a loudspeaker nothing happens.
use std::sync::OnceLock;

const BOOT: &[u8] = include_bytes!("../assets/boot.ogg");
/// Half of the headset's own: nobody expects a program to speak as it opens.
const VOLUME: f32 = 0.5;

/// The sound as a WAV file, quieter.
fn wav(ogg: &[u8], volume: f32) -> Option<Vec<u8>> {
    let mut r = lewton::inside_ogg::OggStreamReader::new(std::io::Cursor::new(ogg)).ok()?;
    let (rate, ways) = (r.ident_hdr.audio_sample_rate, r.ident_hdr.audio_channels as u16);
    let mut pcm = Vec::new();
    while let Some(p) = r.read_dec_packet_itl().ok()? {
        pcm.extend(p.iter().flat_map(|s| ((*s as f32 * volume) as i16).to_le_bytes()));
    }
    let mut w = Vec::with_capacity(44 + pcm.len());
    w.extend(b"RIFF");
    w.extend((36 + pcm.len() as u32).to_le_bytes());
    w.extend(b"WAVEfmt \x10\0\0\0\x01\0");
    w.extend(ways.to_le_bytes());
    w.extend(rate.to_le_bytes());
    w.extend((rate * ways as u32 * 2).to_le_bytes());
    w.extend((ways * 2).to_le_bytes());
    w.extend(b"\x10\0data");
    w.extend((pcm.len() as u32).to_le_bytes());
    w.extend(pcm);
    Some(w)
}

/// Made ready before the first picture, so that both start together.
pub fn boot() -> &'static [u8] {
    static WAV: OnceLock<Vec<u8>> = OnceLock::new();
    WAV.get_or_init(|| wav(BOOT, VOLUME).unwrap_or_default())
}

#[cfg(windows)]
mod os {
    use windows_sys::Win32::Media::Audio::{PlaySoundW, SND_ASYNC, SND_MEMORY, SND_NODEFAULT};

    pub struct Playing;

    pub fn play(wav: &'static [u8]) -> Playing {
        if !wav.is_empty() {
            unsafe { PlaySoundW(wav.as_ptr().cast(), std::ptr::null_mut(), SND_MEMORY | SND_ASYNC | SND_NODEFAULT) };
        }
        Playing
    }

    impl Playing {
        pub fn stop(self) {
            unsafe { PlaySoundW(std::ptr::null(), std::ptr::null_mut(), 0) };
        }
    }
}

#[cfg(not(windows))]
mod os {
    use std::process::{Child, Command, Stdio};

    pub struct Playing(Option<Child>);

    pub fn play(wav: &'static [u8]) -> Playing {
        let f = crate::sys::cache_dir().join("boot.wav");
        if wav.is_empty() || std::fs::write(&f, wav).is_err() {
            return Playing(None);
        }
        let with = |p: &str| Command::new(p).arg(&f).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).spawn().ok();
        Playing(["pw-play", "paplay", "aplay"].into_iter().find_map(with))
    }

    impl Playing {
        pub fn stop(self) {
            if let Some(mut c) = self.0 {
                let _ = c.kill();
                let _ = c.wait();
            }
        }
    }
}
pub use os::{Playing, play};

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_boot_sound_lasts_as_long_as_its_film_and_is_quieter() {
        let (half, whole) = (boot(), wav(BOOT, 1.0).unwrap());
        assert_eq!(&half[..4], b"RIFF");
        assert_eq!(half.len(), whole.len());
        let seconds = (half.len() - 44) as f64 / (48000.0 * 4.0);
        assert!((4.8..5.2).contains(&seconds), "{seconds}");
        let peak = |w: &[u8]| w[44..].as_chunks::<2>().0.iter().map(|b| i16::from_le_bytes(*b).unsigned_abs()).max().unwrap() as f64;
        assert!(peak(&whole) > 3000.0 && (peak(half) / peak(&whole) - 0.5).abs() < 0.01);
    }
}
