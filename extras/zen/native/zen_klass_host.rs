//! Native messaging bridge for the Klass Zen browser extension.
//!
//! Speaks Firefox's native-messaging protocol on stdin/stdout and runs until the
//! browser closes the port. It reports the active Klass palette (derived from the
//! live KWin/Klass colours) and keeps the transparency state in sync with the
//! active Klass theme's Glass switch.
//!
//! This is the small persistent sidecar formerly written in Python: it has no
//! dependencies and stays at a couple of MB of RSS while Zen is open.

use std::env;
use std::fs;
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, RecvTimeoutError};
use std::thread;
use std::time::Duration;

type Rgb = [i32; 3];
type Rgba = [i32; 4];

const BASE_SURFACE: Rgb = [35, 35, 35];
const DARK_BASE: Rgb = [16, 16, 18];
const WHITE: Rgb = [255, 255, 255];
const BLACK: Rgb = [0, 0, 0];
const FRONT: Rgb = [242, 242, 238];
const DIM: Rgb = [170, 178, 188];
const DARK_SELECTION_FG: Rgb = [12, 12, 14];
const LIGHT_SELECTION_FG: Rgb = [248, 248, 246];
const FALLBACK_ACTIVE: Rgb = [73, 205, 255];
const FALLBACK_INACTIVE: Rgb = [82, 166, 197];

struct Paths {
    home: PathBuf,
    state_file: PathBuf,
    enabled_file: PathBuf,
    kwinrc: PathBuf,
    schedule: PathBuf,
    legacy_schedule: PathBuf,
}

impl Paths {
    fn new() -> Self {
        let home = env::var_os("HOME")
            .map(PathBuf::from)
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or_else(|| PathBuf::from("/"));
        let config_home = env::var_os("XDG_CONFIG_HOME")
            .map(PathBuf::from)
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or_else(|| home.join(".config"));
        let state_home = env::var_os("XDG_STATE_HOME")
            .map(PathBuf::from)
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or_else(|| home.join(".local").join("state"));
        Self {
            kwinrc: config_home.join("kwinrc"),
            schedule: state_home.join("klass").join("schedule"),
            legacy_schedule: home.join(".klass-schedule"),
            state_file: state_home.join("klass").join("zen-transparency"),
            enabled_file: state_home.join("klass").join("zen-enabled"),
            home,
        }
    }
}

fn script_candidates(paths: &Paths) -> Vec<PathBuf> {
    let mut candidates: Vec<PathBuf> = Vec::new();
    if let Ok(script) = env::var("KLASS_SCRIPT") {
        if !script.is_empty() {
            candidates.push(PathBuf::from(script));
        }
    }
    candidates.push(paths.home.join(".local").join("bin").join("klass"));
    candidates.push(paths.home.join(".local").join("share").join("klass").join("klass"));
    candidates.push(PathBuf::from("/usr/local/bin/klass"));
    candidates.push(PathBuf::from("/usr/bin/klass"));
    candidates
}

fn feed_path(hash: &mut u64, path: &Path) {
    let (exists, len, mtime) = match fs::metadata(path) {
        Ok(meta) => {
            let mtime = meta
                .modified()
                .ok()
                .and_then(|time| time.duration_since(std::time::UNIX_EPOCH).ok())
                .map(|duration| duration.as_nanos() as u64)
                .unwrap_or(0);
            (1_u64, meta.len(), mtime)
        }
        Err(_) => (0_u64, 0_u64, 0_u64),
    };
    for value in [exists, len, mtime] {
        *hash ^= value;
        *hash = hash.wrapping_mul(1099511628211);
    }
}

fn palette_fingerprint(paths: &Paths) -> u64 {
    let mut hash = 1469598103934665603_u64;
    feed_path(&mut hash, &paths.kwinrc);
    feed_path(&mut hash, &paths.schedule);
    feed_path(&mut hash, &paths.legacy_schedule);
    for path in script_candidates(paths) {
        feed_path(&mut hash, &path);
    }
    hash
}

fn state_fingerprint(paths: &Paths) -> u64 {
    let mut hash = 1469598103934665603_u64;
    feed_path(&mut hash, &paths.state_file);
    hash
}

// ---- colour helpers ------------------------------------------------------------------------------

fn round_even(value: f64) -> i32 {
    value.round_ties_even() as i32
}

fn clamp_channel(value: f64) -> i32 {
    round_even(value).clamp(0, 255)
}

fn clamp_rgb(value: [f64; 3]) -> Rgb {
    [
        clamp_channel(value[0]),
        clamp_channel(value[1]),
        clamp_channel(value[2]),
    ]
}

fn mix(a: Rgb, b: Rgb, amount: f64) -> Rgb {
    let amount = amount.clamp(0.0, 1.0);
    clamp_rgb([
        a[0] as f64 * (1.0 - amount) + b[0] as f64 * amount,
        a[1] as f64 * (1.0 - amount) + b[1] as f64 * amount,
        a[2] as f64 * (1.0 - amount) + b[2] as f64 * amount,
    ])
}

fn luminance(rgb: Rgb) -> f64 {
    (0.2126 * rgb[0] as f64 + 0.7152 * rgb[1] as f64 + 0.0722 * rgb[2] as f64) / 255.0
}

fn rgb_hex(rgb: Rgb) -> String {
    format!("#{:02x}{:02x}{:02x}", rgb[0], rgb[1], rgb[2])
}

fn relative_luminance(rgb: Rgb) -> f64 {
    fn channel(value: f64) -> f64 {
        let value = (value / 255.0).clamp(0.0, 1.0);
        if value <= 0.03928 {
            value / 12.92
        } else {
            ((value + 0.055) / 1.055).powf(2.4)
        }
    }
    0.2126 * channel(rgb[0] as f64)
        + 0.7152 * channel(rgb[1] as f64)
        + 0.0722 * channel(rgb[2] as f64)
}

fn contrast_ratio(a: Rgb, b: Rgb) -> f64 {
    let la = relative_luminance(a);
    let lb = relative_luminance(b);
    (la.max(lb) + 0.05) / (la.min(lb) + 0.05)
}

// ---- KConfig and colour parsing ------------------------------------------------------------------

fn decode_kconfig(value: &str) -> String {
    let mut out = String::with_capacity(value.len());
    let mut chars = value.chars();
    while let Some(ch) = chars.next() {
        if ch == '\\' {
            if let Some(next) = chars.next() {
                out.push(match next {
                    'n' => '\n',
                    't' => '\t',
                    'r' => '\r',
                    '\\' => '\\',
                    's' => ' ',
                    ',' => ',',
                    other => other,
                });
                continue;
            }
        }
        out.push(ch);
    }
    out
}

fn parse_kconfig(path: &Path) -> std::collections::HashMap<String, std::collections::HashMap<String, String>> {
    let mut groups = std::collections::HashMap::new();
    let Ok(text) = fs::read_to_string(path) else {
        return groups;
    };
    let mut current: Option<String> = None;
    for raw in text.lines() {
        let line = raw.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        if line.starts_with('[') && line.ends_with(']') {
            let name = line[1..line.len() - 1].to_string();
            groups.entry(name.clone()).or_default();
            current = Some(name);
            continue;
        }
        let Some(section) = current.as_ref() else {
            continue;
        };
        let Some((key, value)) = raw.split_once('=') else {
            continue;
        };
        groups
            .entry(section.clone())
            .or_default()
            .insert(key.trim().to_string(), decode_kconfig(value.trim()));
    }
    groups
}

fn parse_color(text: &str) -> Option<Rgba> {
    let text = text.trim();
    if text.is_empty() {
        return None;
    }
    let parts: Vec<&str> = text.split(',').map(str::trim).collect();
    if parts.len() >= 3 {
        let parse = |part: &str| -> Option<i32> {
            part.parse::<f64>().ok().map(clamp_channel)
        };
        let r = parse(parts[0])?;
        let g = parse(parts[1])?;
        let b = parse(parts[2])?;
        let a = if parts.len() >= 4 {
            parse(parts[3])?
        } else {
            255
        };
        return Some([r, g, b, a]);
    }
    let hex = text.trim_start_matches('#');
    // Byte slicing below is only safe for ASCII hex digits; reject any
    // non-ASCII input before length checks (an 8-byte non-ASCII string can
    // otherwise panic on a slice boundary, aborting with panic=abort).
    if !hex.is_ascii() {
        return None;
    }
    if hex.len() == 8 {
        let a = i32::from_str_radix(&hex[0..2], 16).ok()?;
        let r = i32::from_str_radix(&hex[2..4], 16).ok()?;
        let g = i32::from_str_radix(&hex[4..6], 16).ok()?;
        let b = i32::from_str_radix(&hex[6..8], 16).ok()?;
        return Some([r, g, b, a]);
    }
    if hex.len() == 6 {
        let r = i32::from_str_radix(&hex[0..2], 16).ok()?;
        let g = i32::from_str_radix(&hex[2..4], 16).ok()?;
        let b = i32::from_str_radix(&hex[4..6], 16).ok()?;
        return Some([r, g, b, 255]);
    }
    None
}

// ---- state and Klass config ----------------------------------------------------------------------

fn current_mode(paths: &Paths) -> String {
    for path in [&paths.schedule, &paths.legacy_schedule] {
        let Ok(text) = fs::read_to_string(path) else {
            continue;
        };
        for line in text.lines() {
            if let Some(value) = line.strip_prefix("_MODE=") {
                return value
                    .trim()
                    .trim_matches(|ch| ch == '"' || ch == '\'')
                    .to_lowercase();
            }
        }
    }
    String::new()
}

fn read_theme_colors(paths: &Paths) -> (Rgb, Rgb) {
    let cfg = parse_kconfig(&paths.kwinrc);
    let empty = std::collections::HashMap::new();
    let corner = cfg.get("Round-Corners").unwrap_or(&empty);
    let blur = cfg.get("Effect-blurplus").unwrap_or(&empty);
    let active = parse_color(corner.get("OutlineColor").map(String::as_str).unwrap_or(""))
        .or_else(|| parse_color(corner.get("ShadowColor").map(String::as_str).unwrap_or("")))
        .or_else(|| parse_color(blur.get("TintColor").map(String::as_str).unwrap_or("")))
        .unwrap_or([FALLBACK_ACTIVE[0], FALLBACK_ACTIVE[1], FALLBACK_ACTIVE[2], 255]);
    let inactive = parse_color(corner.get("InactiveOutlineColor").map(String::as_str).unwrap_or(""))
        .or_else(|| parse_color(corner.get("InactiveShadowColor").map(String::as_str).unwrap_or("")))
        .unwrap_or([
            FALLBACK_INACTIVE[0],
            FALLBACK_INACTIVE[1],
            FALLBACK_INACTIVE[2],
            255,
        ]);
    ([active[0], active[1], active[2]], [inactive[0], inactive[1], inactive[2]])
}

fn read_script_value(paths: &Paths, name: &str) -> Option<String> {
    let mode = current_mode(paths);
    if mode.is_empty() {
        return None;
    }
    let Some(script) = script_candidates(paths)
        .into_iter()
        .find(|path| path.is_file())
    else {
        return None;
    };
    let prefix = format!("{}_{}=", mode.to_uppercase(), name);
    let Ok(text) = fs::read_to_string(script) else {
        return None;
    };
    for raw in text.lines() {
        if let Some(value) = raw.strip_prefix(&prefix) {
            let value = value
                .trim()
                .trim_matches(|ch| ch == '"' || ch == '\'')
                .to_lowercase();
            if !value.is_empty() {
                return Some(value);
            }
        }
    }
    None
}

fn disabled_value(value: &str) -> bool {
    matches!(value, "false" | "0" | "off" | "no" | "disabled")
}

fn read_lightness(paths: &Paths) -> i32 {
    let Some(value) = read_script_value(paths, "LIGHT_THEME") else {
        return 0;
    };
    if matches!(value.as_str(), "true" | "yes" | "on" | "enabled") {
        return 100;
    }
    if matches!(value.as_str(), "false" | "0" | "off" | "no" | "disabled" | "") {
        return 0;
    }
    value
        .parse::<f64>()
        .ok()
        .map(|number| number.round_ties_even() as i32)
        .unwrap_or(0)
        .clamp(0, 100)
}

fn read_glass_enabled(paths: &Paths) -> bool {
    if let Some(value) = read_script_value(paths, "GLASS_ENABLED") {
        return !disabled_value(&value);
    }
    let cfg = parse_kconfig(&paths.kwinrc);
    let raw = cfg
        .get("Plugins")
        .and_then(|group| group.get("glassfixEnabled"))
        .map(|value| value.trim().to_lowercase())
        .unwrap_or_else(|| "true".to_string());
    !disabled_value(&raw)
}

fn read_state_file(paths: &Paths) -> Option<bool> {
    let raw = fs::read_to_string(&paths.state_file).ok()?.trim().to_lowercase();
    match raw.as_str() {
        "on" | "true" | "1" | "yes" | "enabled" => Some(true),
        "off" | "false" | "0" | "no" | "disabled" => Some(false),
        _ => None,
    }
}

fn read_state(paths: &Paths) -> bool {
    read_state_file(paths).unwrap_or_else(|| read_glass_enabled(paths))
}

fn write_bool_file(path: &Path, enabled: bool) {
    let text = if enabled { "on\n" } else { "off\n" };
    if fs::read_to_string(path).map(|old| old == text).unwrap_or(false) {
        return;
    }
    let Some(parent) = path.parent() else {
        return;
    };
    if fs::create_dir_all(parent).is_err() {
        return;
    }
    let tmp = path.with_extension("tmp");
    if fs::write(&tmp, text).is_ok() {
        let _ = fs::rename(&tmp, path);
    }
}

fn write_state(paths: &Paths, enabled: bool) {
    write_bool_file(&paths.state_file, enabled);
}

// ---- palette -------------------------------------------------------------------------------------

#[derive(Clone, PartialEq, Eq)]
struct Palette {
    mode: String,
    light: bool,
    accent: String,
    accent_hover: String,
    inactive: String,
    bg: String,
    surface: String,
    raised: String,
    border: String,
    text: String,
    text_dim: String,
    link: String,
    link_hover: String,
    link_visited: String,
    selection_bg: String,
    selection_fg: String,
    control_bg: String,
}

#[derive(Clone, Copy)]
struct PaletteColors {
    accent: Rgb,
    accent_hover: Rgb,
    inactive: Rgb,
    bg: Rgb,
    surface: Rgb,
    raised: Rgb,
    border: Rgb,
    text: Rgb,
    text_dim: Rgb,
    link: Rgb,
    link_hover: Rgb,
    link_visited: Rgb,
    selection_bg: Rgb,
    selection_fg: Rgb,
    control_bg: Rgb,
}

fn with_luminance(color: Rgb, target: f64) -> Rgb {
    // Move `color` toward black/white until it reaches a relative luminance.
    let color = clamp_rgb([color[0] as f64, color[1] as f64, color[2] as f64]);
    let target = target.clamp(0.0, 1.0);
    let current = relative_luminance(color);
    if (current - target).abs() < 1e-9 {
        return color;
    }
    let darken = target < current;
    let toward = if darken { BLACK } else { WHITE };
    let mut lo = 0.0_f64;
    let mut hi = 1.0_f64;
    for _ in 0..28 {
        let mid = (lo + hi) / 2.0;
        let candidate = mix(color, toward, mid);
        let lum = relative_luminance(candidate);
        if (darken && lum > target) || (!darken && lum < target) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    mix(color, toward, hi)
}

fn min_contrast(color: Rgb, grounds: &[Rgb]) -> f64 {
    grounds
        .iter()
        .map(|ground| contrast_ratio(color, *ground))
        .fold(f64::INFINITY, f64::min)
}

fn ensure_contrast(color: Rgb, grounds: &[Rgb], target: f64, brighten: bool) -> Rgb {
    // Move `color` toward white (brighten) or black until every ground passes.
    let color = clamp_rgb([color[0] as f64, color[1] as f64, color[2] as f64]);
    if min_contrast(color, grounds) >= target {
        return color;
    }
    let toward = if brighten { WHITE } else { BLACK };
    let mut lo = 0.0_f64;
    let mut hi = 1.0_f64;
    for _ in 0..28 {
        let mid = (lo + hi) / 2.0;
        let candidate = mix(color, toward, mid);
        if min_contrast(candidate, grounds) >= target {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    mix(color, toward, hi)
}

fn pick_foreground(dark_value: Rgb, light_value: Rgb, grounds: &[Rgb]) -> Rgb {
    let worst = |value: Rgb| {
        grounds
            .iter()
            .map(|ground| contrast_ratio(value, *ground))
            .fold(f64::INFINITY, f64::min)
    };
    if worst(dark_value) >= worst(light_value) {
        dark_value
    } else {
        light_value
    }
}

fn readable_on_light(c: Rgb, target_luminance: f64) -> Rgb {
    let current = luminance(c);
    if current <= target_luminance || current <= 0.0 {
        return clamp_rgb([c[0] as f64, c[1] as f64, c[2] as f64]);
    }
    let factor = target_luminance / current;
    clamp_rgb([
        c[0] as f64 * factor,
        c[1] as f64 * factor,
        c[2] as f64 * factor,
    ])
}

// Original dark/light background and foreground formulas (pre-palette rewrite).
fn old_base_layers(active: Rgb, light: bool) -> ([Rgb; 4], [Rgb; 5]) {
    if light {
        let layers = [
            mix(WHITE, active, 0.47),
            mix(WHITE, active, 0.42),
            mix(WHITE, active, 0.31),
            mix(WHITE, active, 0.70),
        ];
        let link = readable_on_light(mix(active, BLACK, 0.30), 0.30);
        let fg = [
            mix([24, 26, 30], active, 0.04),
            mix([72, 78, 88], active, 0.05),
            link,
            readable_on_light(mix(link, BLACK, 0.15), 0.26),
            mix(link, [126, 90, 180], 0.30),
        ];
        (layers, fg)
    } else {
        let layers = [
            mix(BASE_SURFACE, active, 0.18),
            mix(BASE_SURFACE, active, 0.26),
            mix(BASE_SURFACE, active, 0.34),
            mix(BASE_SURFACE, active, 0.46),
        ];
        let link = mix(active, WHITE, 0.48);
        let fg = [
            mix(FRONT, active, 0.05),
            mix(DIM, active, 0.16),
            link,
            mix(active, WHITE, 0.72),
            mix(link, [196, 170, 232], 0.35),
        ];
        (layers, fg)
    }
}

// Pick pure black or white, whichever has the stronger worst-case contrast.
fn best_extreme(grounds: &[Rgb]) -> (Rgb, f64) {
    let dark = min_contrast(BLACK, grounds);
    let light = min_contrast(WHITE, grounds);
    if dark >= light {
        (BLACK, dark)
    } else {
        (WHITE, light)
    }
}

// Move a foreground toward the better black/white extreme until it passes.
fn ensure_best(base: Rgb, grounds: &[Rgb], target: f64) -> Rgb {
    let (extreme, best) = best_extreme(grounds);
    if min_contrast(base, grounds) >= target {
        return base;
    }
    if best <= target {
        return extreme;
    }
    let mut lo = 0.0_f64;
    let mut hi = 1.0_f64;
    for _ in 0..28 {
        let mid = (lo + hi) / 2.0;
        if min_contrast(mix(base, extreme, mid), grounds) >= target {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    mix(base, extreme, hi)
}

// Pick an element-fill luminance that stands out from bg without hurting text.
fn target_fill_luminance(
    bg_lum: f64,
    fg_dark: bool,
    threshold: f64,
    desired_ratio: f64,
) -> f64 {
    let lo = 0.02_f64;
    let hi = 0.78_f64;
    let candidates = [
        (1_i32, desired_ratio * (bg_lum + 0.05) - 0.05),
        (-1_i32, (bg_lum + 0.05) / desired_ratio - 0.05),
    ];
    let mut best: Option<(f64, i32, f64)> = None;
    for (direction, target) in candidates {
        let lum = target.clamp(lo, hi);
        let fg_contrast = if fg_dark {
            (lum + 0.05) / 0.05
        } else {
            1.05 / (lum + 0.05)
        };
        let separation = (lum.max(bg_lum) + 0.05) / (lum.min(bg_lum) + 0.05);
        if fg_contrast + 1e-9 >= threshold {
            let candidate = (separation, direction, lum);
            let better = match best {
                None => true,
                Some(current) => {
                    candidate.0 > current.0
                        || (candidate.0 == current.0 && candidate.1 > current.1)
                }
            };
            if better {
                best = Some(candidate);
            }
        }
    }
    if let Some(chosen) = best {
        return chosen.2;
    }
    // No visible fill can satisfy the text target: stay on the readable side.
    if fg_dark { hi } else { lo }
}

fn fill_color(
    base: Rgb,
    bg_lum: f64,
    fg_dark: bool,
    threshold: f64,
    desired_ratio: f64,
) -> Rgb {
    let lum = target_fill_luminance(bg_lum, fg_dark, threshold, desired_ratio);
    with_luminance(base, lum)
}

// Make hover visibly different from accent while improving/keeping contrast.
fn hover_fill(accent: Rgb, fg_dark: bool, threshold: f64) -> Rgb {
    if fg_dark {
        return mix(accent, WHITE, 0.18);
    }
    let lighter = mix(accent, WHITE, 0.16);
    if contrast_ratio(WHITE, lighter) + 1e-9 >= threshold {
        lighter
    } else {
        mix(accent, BLACK, 0.15)
    }
}

fn scheme_colors(active: Rgb, inactive: Rgb, light: bool, progress: f64) -> PaletteColors {
    // Build the dark or light palette with consistent contrast and surface
    // steps. Surfaces are tinted with the active colour and placed at fixed
    // relative luminance targets so elevation steps stay visible and
    // text/links/borders keep strong contrast against every surface.
    // `progress` (0..1) gently deepens the dark scheme or brightens the light
    // scheme across the opaque lightness slider; the two branches meet at the
    // midpoint without ever passing through low-contrast mid-grey surfaces.
    let p = progress.clamp(0.0, 1.0);
    let (bg, surface, raised, border, text, text_dim, accent, accent_hover, link, link_hover, link_visited, selection_bg, selection_fg, control_bg) = if !light {
        let tone = mix(DARK_BASE, active, 0.55);
        let bg = with_luminance(tone, 0.016 + 0.0025 * p);
        let surface = with_luminance(tone, 0.033 + 0.0035 * p);
        let control_bg = with_luminance(tone, 0.0425 + 0.0045 * p);
        let raised = with_luminance(tone, 0.053 + 0.004 * p);
        let border = with_luminance(mix(DARK_BASE, active, 0.85), 0.160 + 0.04 * p);
        let accent_tone = mix(active, DARK_BASE, 0.15);
        let accent = with_luminance(accent_tone, 0.060 + 0.006 * p);
        let accent_hover = with_luminance(mix(accent_tone, WHITE, 0.15), 0.075 + 0.008 * p);
        let selection_bg = with_luminance(accent_tone, 0.050 + 0.006 * p);
        let selection_fg = pick_foreground(
            DARK_SELECTION_FG,
            LIGHT_SELECTION_FG,
            &[selection_bg, accent],
        );
        let standard = [bg, surface, raised, control_bg];
        let accents = [accent, selection_bg];
        let grounds = [bg, surface, raised, control_bg, accent, selection_bg];
        let mut text = ensure_contrast(mix(FRONT, active, 0.05), &standard, 10.0 - 0.5 * p, true);
        text = ensure_contrast(text, &accents, 8.5, true);
        let text_dim = ensure_contrast(mix(DIM, active, 0.12), &grounds, 4.8, true);
        let link = ensure_contrast(mix(active, WHITE, 0.60), &grounds, 5.0, true);
        let link_hover = ensure_contrast(mix(active, WHITE, 0.80), &grounds, 6.0, true);
        let link_visited = ensure_contrast(
            mix(mix(active, WHITE, 0.55), [196, 170, 232], 0.40),
            &grounds,
            5.0,
            true,
        );
        (
            bg,
            surface,
            raised,
            border,
            text,
            text_dim,
            accent,
            accent_hover,
            link,
            link_hover,
            link_visited,
            selection_bg,
            selection_fg,
            control_bg,
        )
    } else {
        let tone = mix(WHITE, active, 0.40);
        let bg = with_luminance(tone, 0.48 + 0.04 * p);
        let control_bg = with_luminance(tone, 0.546 + 0.045 * p);
        let surface = with_luminance(tone, 0.62 + 0.05 * p);
        let raised = with_luminance(tone, 0.79 + 0.07 * p);
        let border = with_luminance(mix(WHITE, active, 0.55), 0.24 - 0.05 * p);
        let accent_tone = mix(WHITE, active, 0.65);
        let accent = with_luminance(accent_tone, 0.50 + 0.05 * p);
        let accent_hover = with_luminance(mix(accent_tone, WHITE, 0.20), 0.54 + 0.05 * p);
        let selection_bg = with_luminance(accent_tone, 0.48 + 0.04 * p);
        let selection_fg = pick_foreground(
            DARK_SELECTION_FG,
            LIGHT_SELECTION_FG,
            &[selection_bg, accent],
        );
        let grounds = [bg, surface, raised, control_bg, accent, selection_bg];
        let text = ensure_contrast(mix([24, 26, 30], active, 0.04), &grounds, 10.0, false);
        let text_dim = ensure_contrast(mix([72, 78, 88], active, 0.05), &grounds, 4.8, false);
        let link_tone = mix(active, BLACK, 0.25);
        let link = ensure_contrast(link_tone, &grounds, 5.0, false);
        let link_hover = ensure_contrast(mix(link_tone, BLACK, 0.30), &grounds, 6.0, false);
        let link_visited = ensure_contrast(
            mix(link_tone, [126, 80, 150], 0.45),
            &grounds,
            5.0,
            false,
        );
        (
            bg,
            surface,
            raised,
            border,
            text,
            text_dim,
            accent,
            accent_hover,
            link,
            link_hover,
            link_visited,
            selection_bg,
            selection_fg,
            control_bg,
        )
    };
    PaletteColors {
        accent,
        accent_hover,
        inactive,
        bg,
        surface,
        raised,
        border,
        text,
        text_dim,
        link,
        link_hover,
        link_visited,
        selection_bg,
        selection_fg,
        control_bg,
    }
}

fn link_target_contrast(best: f64, kind: &str) -> f64 {
    let desired = match kind {
        "link" => 5.5,
        "hover" => 6.5,
        _ => 5.2,
    };
    if best >= desired {
        return desired;
    }
    if kind == "link" {
        if best >= 4.65 {
            return (best - 0.22).max(4.55);
        }
        if best >= 4.5 {
            return 4.5;
        }
        return (best - 0.02).max(0.0);
    }
    if kind == "hover" {
        if best >= 4.8 {
            return (best - 0.05).max(4.7);
        }
        if best >= 4.55 {
            return 4.55;
        }
        return (best - 0.01).max(0.0);
    }
    // visited
    if best >= 4.7 {
        return (best - 0.18).max(4.55);
    }
    if best >= 4.55 {
        return 4.55;
    }
    (best - 0.03).max(0.0)
}

// Coloured, readable link tone: dark navy when text is dark, light tint when light.
fn link_color(kind: &str, active: Rgb, grounds: &[Rgb], fg_layers: &[Rgb; 5]) -> Rgb {
    let (extreme, best) = best_extreme(grounds);
    if best < 4.5 {
        // Mid-tone ceiling below 4.5: take the highest-contrast extreme; the
        // underline keeps links identifiable.
        return extreme;
    }
    let target = link_target_contrast(best, kind);
    let fg_dark = extreme == BLACK;
    let lum;
    let base;
    if fg_dark {
        base = if kind == "link" {
            mix([0, 0, 110], active, 0.06)
        } else if kind == "hover" {
            mix([0, 24, 140], active, 0.08)
        } else {
            mix([52, 0, 108], active, 0.05)
        };
        let lmin = grounds
            .iter()
            .map(|g| relative_luminance(*g))
            .fold(f64::INFINITY, f64::min);
        lum = ((lmin + 0.05) / target.max(0.001) - 0.05)
            .max(0.0004)
            .min(0.5);
    } else {
        base = match kind {
            "link" => fg_layers[2],
            "hover" => fg_layers[3],
            _ => fg_layers[4],
        };
        let lmax = grounds
            .iter()
            .map(|g| relative_luminance(*g))
            .fold(f64::NEG_INFINITY, f64::max);
        lum = (target * (lmax + 0.05) - 0.05).max(0.5).min(0.985);
    }
    with_luminance(base, lum)
}

fn palette_colors(active: Rgb, inactive: Rgb, level: i32) -> PaletteColors {
    let amount = level as f64 / 100.0;
    let (dark_layers, dark_fg) = old_base_layers(active, false);
    let (light_layers, light_fg) = old_base_layers(active, true);
    let layers = if level <= 0 {
        dark_layers
    } else if level >= 100 {
        light_layers
    } else {
        [
            mix(dark_layers[0], light_layers[0], amount),
            mix(dark_layers[1], light_layers[1], amount),
            mix(dark_layers[2], light_layers[2], amount),
            mix(dark_layers[3], light_layers[3], amount),
        ]
    };

    // Use the earlier contrast-tuned colours only as tinted hue/saturation
    // carriers for buttons, selection and controls; their luminance is
    // steered below so text/links stay readable on every ground.
    let dark_fills = scheme_colors(active, inactive, false, 0.0);
    let light_fills = scheme_colors(active, inactive, true, 1.0);
    let (base_accent, base_selection, base_control) = if level <= 0 {
        (
            dark_fills.accent,
            dark_fills.selection_bg,
            dark_fills.control_bg,
        )
    } else if level >= 100 {
        (
            light_fills.accent,
            light_fills.selection_bg,
            light_fills.control_bg,
        )
    } else {
        (
            mix(dark_fills.accent, light_fills.accent, amount),
            mix(dark_fills.selection_bg, light_fills.selection_bg, amount),
            mix(dark_fills.control_bg, light_fills.control_bg, amount),
        )
    };

    let bg = layers[0];
    let surface = layers[1];
    let raised = layers[2];
    let surfaces = [bg, surface, raised];
    let (fg_extreme, best_surface) = best_extreme(&surfaces);
    let fg_dark = fg_extreme == BLACK;
    let threshold = best_surface.min(10.0);
    let bg_lum = relative_luminance(bg);

    let control_bg = fill_color(base_control, bg_lum, fg_dark, threshold, 1.15);
    let selection_bg = fill_color(base_selection, bg_lum, fg_dark, threshold, 1.30);
    let accent = fill_color(base_accent, bg_lum, fg_dark, threshold, 1.45);
    let accent_hover = hover_fill(accent, fg_dark, threshold);
    let grounds = [
        bg,
        surface,
        raised,
        control_bg,
        accent,
        selection_bg,
        accent_hover,
    ];

    let fg_layers = if level <= 0 {
        dark_fg
    } else if level >= 100 {
        light_fg
    } else {
        [
            mix(dark_fg[0], light_fg[0], amount),
            mix(dark_fg[1], light_fg[1], amount),
            mix(dark_fg[2], light_fg[2], amount),
            mix(dark_fg[3], light_fg[3], amount),
            mix(dark_fg[4], light_fg[4], amount),
        ]
    };
    let text = ensure_best(fg_layers[0], &grounds, 10.0);
    let text_dim = ensure_best(fg_layers[1], &grounds, 4.8);
    let link = link_color("link", active, &grounds, &fg_layers);
    let link_hover = link_color("hover", active, &grounds, &fg_layers);
    let link_visited = link_color("visited", active, &grounds, &fg_layers);
    let selection_fg = best_extreme(&grounds).0;
    PaletteColors {
        accent,
        accent_hover,
        inactive,
        bg,
        surface,
        raised,
        border: layers[3],
        text,
        text_dim,
        link,
        link_hover,
        link_visited,
        selection_bg,
        selection_fg,
        control_bg,
    }
}

fn build_palette(paths: &Paths) -> Palette {
    let (active, inactive) = read_theme_colors(paths);
    let mode = current_mode(paths);
    let level = read_lightness(paths);
    let colours = palette_colors(active, inactive, level);
    Palette {
        mode: if mode.is_empty() { "klass".to_string() } else { mode },
        light: relative_luminance(colours.bg) >= 0.18,
        accent: rgb_hex(colours.accent),
        accent_hover: rgb_hex(colours.accent_hover),
        inactive: rgb_hex(colours.inactive),
        bg: rgb_hex(colours.bg),
        surface: rgb_hex(colours.surface),
        raised: rgb_hex(colours.raised),
        border: rgb_hex(colours.border),
        text: rgb_hex(colours.text),
        text_dim: rgb_hex(colours.text_dim),
        link: rgb_hex(colours.link),
        link_hover: rgb_hex(colours.link_hover),
        link_visited: rgb_hex(colours.link_visited),
        selection_bg: rgb_hex(colours.selection_bg),
        selection_fg: rgb_hex(colours.selection_fg),
        control_bg: rgb_hex(colours.control_bg),
    }
}

// ---- tiny JSON parser/writer for the native-messaging protocol ----------------------------------

#[derive(Debug)]
enum Json {
    Null,
    Bool(bool),
    Number,
    Str(String),
    Array(Vec<Json>),
    Object(Vec<(String, Json)>),
}

impl Json {
    fn truthy(&self) -> bool {
        match self {
            Json::Null => false,
            Json::Bool(value) => *value,
            Json::Number => false, // the protocol only sends booleans for flags
            Json::Str(value) => !value.is_empty(),
            Json::Array(items) => !items.is_empty(),
            Json::Object(items) => !items.is_empty(),
        }
    }
}

const MAX_JSON_DEPTH: usize = 64;

struct JsonParser<'a> {
    bytes: &'a [u8],
    pos: usize,
    depth: usize,
}

impl<'a> JsonParser<'a> {
    fn new(bytes: &'a [u8]) -> Self {
        Self { bytes, pos: 0, depth: 0 }
    }

    fn skip_ws(&mut self) {
        while self.pos < self.bytes.len() && matches!(self.bytes[self.pos], b' ' | b'\t' | b'\r' | b'\n') {
            self.pos += 1;
        }
    }

    fn peek(&self) -> Option<u8> {
        self.bytes.get(self.pos).copied()
    }

    fn expect(&mut self, byte: u8) -> Result<(), ()> {
        if self.peek() == Some(byte) {
            self.pos += 1;
            Ok(())
        } else {
            Err(())
        }
    }

    fn literal(&mut self, text: &[u8]) -> Result<(), ()> {
        if self.bytes.len() >= self.pos + text.len() && &self.bytes[self.pos..self.pos + text.len()] == text {
            self.pos += text.len();
            Ok(())
        } else {
            Err(())
        }
    }

    fn parse_value(&mut self) -> Result<Json, ()> {
        if self.depth >= MAX_JSON_DEPTH {
            return Err(());
        }
        self.depth += 1;
        let result = self.parse_value_inner();
        self.depth -= 1;
        result
    }

    fn parse_value_inner(&mut self) -> Result<Json, ()> {
        self.skip_ws();
        match self.peek().ok_or(())? {
            b'n' => {
                self.literal(b"null")?;
                Ok(Json::Null)
            }
            b't' => {
                self.literal(b"true")?;
                Ok(Json::Bool(true))
            }
            b'f' => {
                self.literal(b"false")?;
                Ok(Json::Bool(false))
            }
            b'"' => Ok(Json::Str(self.parse_string()?)),
            b'[' => {
                self.pos += 1;
                let mut items = Vec::new();
                self.skip_ws();
                if self.peek() == Some(b']') {
                    self.pos += 1;
                    return Ok(Json::Array(items));
                }
                loop {
                    items.push(self.parse_value()?);
                    self.skip_ws();
                    match self.peek() {
                        Some(b',') => self.pos += 1,
                        Some(b']') => {
                            self.pos += 1;
                            break;
                        }
                        _ => return Err(()),
                    }
                }
                Ok(Json::Array(items))
            }
            b'{' => {
                self.pos += 1;
                let mut entries = Vec::new();
                self.skip_ws();
                if self.peek() == Some(b'}') {
                    self.pos += 1;
                    return Ok(Json::Object(entries));
                }
                loop {
                    self.skip_ws();
                    let key = self.parse_string()?;
                    self.skip_ws();
                    self.expect(b':')?;
                    let value = self.parse_value()?;
                    entries.push((key, value));
                    self.skip_ws();
                    match self.peek() {
                        Some(b',') => self.pos += 1,
                        Some(b'}') => {
                            self.pos += 1;
                            break;
                        }
                        _ => return Err(()),
                    }
                }
                Ok(Json::Object(entries))
            }
            b'-' | b'0'..=b'9' => {
                while let Some(byte) = self.peek() {
                    if matches!(byte, b'-' | b'+' | b'.' | b'e' | b'E' | b'0'..=b'9') {
                        self.pos += 1;
                    } else {
                        break;
                    }
                }
                Ok(Json::Number)
            }
            _ => Err(()),
        }
    }

    fn parse_string(&mut self) -> Result<String, ()> {
        self.expect(b'"')?;
        let mut out: Vec<u8> = Vec::new();
        while self.pos < self.bytes.len() {
            let byte = self.bytes[self.pos];
            self.pos += 1;
            match byte {
                b'"' => return Ok(String::from_utf8_lossy(&out).into_owned()),
                b'\\' => {
                    if self.pos >= self.bytes.len() {
                        return Err(());
                    }
                    let esc = self.bytes[self.pos];
                    self.pos += 1;
                    match esc {
                        b'"' => out.push(b'"'),
                        b'\\' => out.push(b'\\'),
                        b'/' => out.push(b'/'),
                        b'b' => out.push(0x08),
                        b'f' => out.push(0x0c),
                        b'n' => out.push(b'\n'),
                        b'r' => out.push(b'\r'),
                        b't' => out.push(b'\t'),
                        b'u' => {
                            if self.pos + 4 > self.bytes.len() {
                                return Err(());
                            }
                            let hex = std::str::from_utf8(&self.bytes[self.pos..self.pos + 4]).map_err(|_| ())?;
                            let mut code = u32::from_str_radix(hex, 16).map_err(|_| ())?;
                            self.pos += 4;
                            if (0xD800..=0xDBFF).contains(&code) {
                                if self.pos + 6 <= self.bytes.len() && &self.bytes[self.pos..self.pos + 2] == b"\\u" {
                                    let low_hex = std::str::from_utf8(&self.bytes[self.pos + 2..self.pos + 6]).map_err(|_| ())?;
                                    if let Ok(low) = u32::from_str_radix(low_hex, 16) {
                                        if (0xDC00..=0xDFFF).contains(&low) {
                                            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                                            self.pos += 6;
                                        }
                                    }
                                }
                            }
                            if let Some(ch) = char::from_u32(code) {
                                let mut buf = [0u8; 4];
                                out.extend_from_slice(ch.encode_utf8(&mut buf).as_bytes());
                            }
                        }
                        other => out.push(other),
                    }
                }
                other => out.push(other),
            }
        }
        Err(())
    }
}

fn parse_json(bytes: &[u8]) -> Result<Json, ()> {
    let mut parser = JsonParser::new(bytes);
    let value = parser.parse_value()?;
    parser.skip_ws();
    if parser.pos == parser.bytes.len() {
        Ok(value)
    } else {
        Err(())
    }
}

fn json_escape(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    for ch in text.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            '\u{08}' => out.push_str("\\b"),
            '\u{0c}' => out.push_str("\\f"),
            ch if (ch as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", ch as u32)),
            ch => out.push(ch),
        }
    }
    out
}

fn palette_json(palette: &Palette) -> String {
    format!(
        "{{\"mode\":\"{}\",\"light\":{},\"accent\":\"{}\",\"accentHover\":\"{}\",\"inactive\":\"{}\",\"bg\":\"{}\",\"surface\":\"{}\",\"raised\":\"{}\",\"border\":\"{}\",\"text\":\"{}\",\"textDim\":\"{}\",\"link\":\"{}\",\"linkHover\":\"{}\",\"linkVisited\":\"{}\",\"selectionBg\":\"{}\",\"selectionFg\":\"{}\",\"controlBg\":\"{}\"}}",
        json_escape(&palette.mode),
        if palette.light { "true" } else { "false" },
        palette.accent,
        palette.accent_hover,
        palette.inactive,
        palette.bg,
        palette.surface,
        palette.raised,
        palette.border,
        palette.text,
        palette.text_dim,
        palette.link,
        palette.link_hover,
        palette.link_visited,
        palette.selection_bg,
        palette.selection_fg,
        palette.control_bg,
    )
}

fn theme_message(palette: &Palette) -> String {
    format!(
        "{{\"type\":\"theme\",\"palette\":{},\"mode\":\"{}\"}}",
        palette_json(palette),
        json_escape(&palette.mode)
    )
}

fn state_message(enabled: bool, glass: bool) -> String {
    format!(
        "{{\"type\":\"state\",\"enabled\":{},\"glassEnabled\":{}}}",
        if enabled { "true" } else { "false" },
        if glass { "true" } else { "false" }
    )
}

// ---- native messaging loop -----------------------------------------------------------------------

enum Message {
    GetTheme,
    GetState,
    SetState(bool),
    SetEnabled(bool),
    Ping,
    Unknown,
}

fn message_from_json(value: &Json) -> Message {
    let Json::Object(entries) = value else {
        return Message::Unknown;
    };
    let get = |key: &str| {
        entries
            .iter()
            .rev()
            .find(|(name, _)| name == key)
            .map(|(_, value)| value)
    };
    let Some(Json::Str(kind)) = get("type") else {
        return Message::Unknown;
    };
    match kind.as_str() {
        "getTheme" => Message::GetTheme,
        "getState" => Message::GetState,
        "setState" => Message::SetState(get("enabled").map(Json::truthy).unwrap_or(false)),
        "setEnabled" => Message::SetEnabled(get("enabled").map(Json::truthy).unwrap_or(false)),
        "ping" => Message::Ping,
        _ => Message::Unknown,
    }
}

fn send_message(message: &str) -> bool {
    let data = message.as_bytes();
    let header = (data.len() as u32).to_ne_bytes();
    let mut stdout = io::stdout().lock();
    let result = stdout
        .write_all(&header)
        .and_then(|_| stdout.write_all(data))
        .and_then(|_| stdout.flush());
    result.is_ok()
}

fn read_frame(reader: &mut impl Read, buffer: &mut [u8]) -> bool {
    let mut filled = 0;
    while filled < buffer.len() {
        match reader.read(&mut buffer[filled..]) {
            Ok(0) => return false,
            Ok(count) => filled += count,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(_) => return false,
        }
    }
    true
}

fn reader_thread(tx: mpsc::Sender<Option<Message>>) {
    let stdin = io::stdin();
    let mut stdin = stdin.lock();
    loop {
        let mut header = [0u8; 4];
        if !read_frame(&mut stdin, &mut header) {
            let _ = tx.send(None);
            return;
        }
        let length = u32::from_ne_bytes(header) as usize;
        if length > 64 * 1024 * 1024 {
            let _ = tx.send(None);
            return;
        }
        let mut body = vec![0u8; length];
        if !read_frame(&mut stdin, &mut body) {
            let _ = tx.send(None);
            return;
        }
        if let Ok(value) = parse_json(&body) {
            if tx.send(Some(message_from_json(&value))).is_err() {
                return;
            }
        }
    }
}

fn main() {
    let paths = Paths::new();
    let (tx, rx) = mpsc::channel();
    thread::spawn(move || reader_thread(tx));

    let mut last_glass = read_glass_enabled(&paths);
    let mut last_state = read_state(&paths);
    let mut last_palette_fp = palette_fingerprint(&paths);
    let mut last_state_fp = state_fingerprint(&paths);

    let palette = build_palette(&paths);
    if !send_message(&theme_message(&palette)) {
        return;
    }
    let mut last_theme = palette;
    if !send_message(&state_message(last_state, last_glass)) {
        return;
    }

    loop {
        match rx.recv_timeout(Duration::from_millis(150)) {
            Ok(Some(message)) => match message {
                Message::GetTheme => {
                    let palette = build_palette(&paths);
                    if !send_message(&theme_message(&palette)) {
                        return;
                    }
                    last_theme = palette;
                }
                Message::GetState => {
                    if !send_message(&state_message(last_state, last_glass)) {
                        return;
                    }
                }
                Message::SetState(enabled) => {
                    write_state(&paths, enabled);
                    last_state = enabled;
                    last_state_fp = state_fingerprint(&paths);
                    if !send_message(&format!(
                        "{{\"type\":\"ack\",\"enabled\":{}}}",
                        if enabled { "true" } else { "false" }
                    )) {
                        return;
                    }
                }
                Message::SetEnabled(enabled) => {
                    write_bool_file(&paths.enabled_file, enabled);
                    if !send_message(&format!(
                        "{{\"type\":\"ack\",\"kind\":\"setEnabled\",\"enabled\":{}}}",
                        if enabled { "true" } else { "false" }
                    )) {
                        return;
                    }
                }
                Message::Ping => {
                    if !send_message("{\"type\":\"pong\"}") {
                        return;
                    }
                }
                Message::Unknown => {}
            },
            Ok(None) | Err(RecvTimeoutError::Disconnected) => return,
            Err(RecvTimeoutError::Timeout) => {}
        }

        // Poll file metadata instead of reparsing kwinrc/klass/theme maths on
        // every tick; the palette and glass switch are only rebuilt when a
        // relevant file actually changes.
        let palette_fp = palette_fingerprint(&paths);
        if palette_fp != last_palette_fp {
            last_palette_fp = palette_fp;
            let glass = read_glass_enabled(&paths);
            if glass != last_glass {
                last_glass = glass;
                write_state(&paths, glass);
                last_state_fp = state_fingerprint(&paths);
            }
            let palette = build_palette(&paths);
            if palette != last_theme {
                last_theme = palette;
                if !send_message(&theme_message(&last_theme)) {
                    return;
                }
            }
        }
        let state_fp = state_fingerprint(&paths);
        if state_fp != last_state_fp {
            last_state_fp = state_fp;
            let state = read_state(&paths);
            if state != last_state {
                last_state = state;
                if !send_message(&state_message(last_state, last_glass)) {
                    return;
                }
            }
        }
    }
}
