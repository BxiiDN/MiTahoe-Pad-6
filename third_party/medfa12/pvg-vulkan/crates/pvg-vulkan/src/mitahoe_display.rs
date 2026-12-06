//! MiTahoe: the display modes and physical size this device advertises to macOS, set by the host before boot.
//!
//! Upstream advertises a fixed list (1920×1080, 1440×1080, 1280×1024, 3840×2160) and a 400×300 mm panel.
//! A tablet wants its own aspect ratio (Xiaomi Pad 6: 16:10, 2880×1800, about 237×148 mm), so the host may
//! replace both. The first mode is the one macOS prefers. Unset, upstream's list stands.
//! SPDX-License-Identifier: GPL-2.0-or-later

use crate::model::{
    DISPLAY_HEIGHT_MM, DISPLAY_MODE1_H, DISPLAY_MODE1_W, DISPLAY_MODE2_H, DISPLAY_MODE2_W, DISPLAY_MODE3_H,
    DISPLAY_MODE3_W, DISPLAY_MODE_EFI_H, DISPLAY_MODE_EFI_W, DISPLAY_WIDTH_MM, MAX_SCANOUT_DIM,
};
use parking_lot::Mutex;

/// At most this many modes: the descriptor page has room for more, the guest's mode menu does not need it.
pub const MAX_MODES: usize = 16;

struct Config {
    modes: Vec<(u16, u16)>,
    mm: (u16, u16),
}

static CONFIG: Mutex<Option<Config>> = Mutex::new(None);

pub fn default_modes() -> Vec<(u16, u16)> {
    vec![
        (DISPLAY_MODE_EFI_W, DISPLAY_MODE_EFI_H),
        (DISPLAY_MODE1_W, DISPLAY_MODE1_H),
        (DISPLAY_MODE2_W, DISPLAY_MODE2_H),
        (DISPLAY_MODE3_W, DISPLAY_MODE3_H),
    ]
}

/// Replaces the advertised modes (an empty list restores upstream's). Modes over the scanout bound, odd sizes
/// and duplicates are dropped. Returns how many were kept.
pub fn set_modes(modes: &[(u32, u32)], width_mm: u32, height_mm: u32) -> usize {
    let mut kept: Vec<(u16, u16)> = Vec::new();
    for &(w, h) in modes {
        if w < 640 || h < 480 || w > MAX_SCANOUT_DIM || h > MAX_SCANOUT_DIM || w % 2 != 0 || h % 2 != 0 {
            continue;
        }
        let m = (w as u16, h as u16);
        if !kept.contains(&m) && kept.len() < MAX_MODES {
            kept.push(m);
        }
    }
    let mm = if width_mm > 0 && height_mm > 0 && width_mm < 2000 && height_mm < 2000 {
        (width_mm as u16, height_mm as u16)
    } else {
        (DISPLAY_WIDTH_MM, DISPLAY_HEIGHT_MM)
    };
    let n = kept.len();
    *CONFIG.lock() = if n == 0 { None } else { Some(Config { modes: kept, mm }) };
    n
}

pub fn modes() -> Vec<(u16, u16)> {
    CONFIG.lock().as_ref().map(|c| c.modes.clone()).unwrap_or_else(default_modes)
}

pub fn size_mm() -> (u16, u16) {
    CONFIG.lock().as_ref().map(|c| c.mm).unwrap_or((DISPLAY_WIDTH_MM, DISPLAY_HEIGHT_MM))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn host_modes_replace_upstreams_and_bad_ones_are_dropped() {
        assert_eq!(modes(), default_modes());
        let n = set_modes(&[(1280, 800), (2880, 1800), (1280, 800), (9000, 100), (1281, 800)], 237, 148);
        assert_eq!(n, 2);
        assert_eq!(modes(), vec![(1280, 800), (2880, 1800)]);
        assert_eq!(size_mm(), (237, 148));
        set_modes(&[], 0, 0);
        assert_eq!(modes(), default_modes());
        assert_eq!(size_mm(), (DISPLAY_WIDTH_MM, DISPLAY_HEIGHT_MM));
    }
}
