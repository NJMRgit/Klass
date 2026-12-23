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
const FRONT: Rgb = [242, 242, 238];
const DIM: Rgb = [170, 178, 188];
const FALLBACK_ACTIVE: Rgb = [73, 205, 255];
const FALLBACK_INACTIVE: Rgb = [82, 166, 197];

struct Paths {
    home: PathBuf,
    state_file: PathBuf,
    kwinrc: PathBuf,
    schedule: PathBuf,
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
            schedule: home.join(".klass-schedule"),
            state_file: state_home.join("klass").join("zen-transparency"),
            home,
        }
    }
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

fn readable_on_light(c: Rgb, target_luminance: f64) -> Rgb {
    let current = luminance(c);
    if current <= target_luminance || current <= 0.0 {
        return c;
    }
    let factor = target_luminance / current;
    clamp_rgb([
        c[0] as f64 * factor,
        c[1] as f64 * factor,
        c[2] as f64 * factor,
    ])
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
    let Ok(text) = fs::read_to_string(&paths.schedule) else {
        return String::new();
    };
    for line in text.lines() {
        if let Some(value) = line.strip_prefix("_MODE=") {
            return value
                .trim()
                .trim_matches(|ch| ch == '"' || ch == '\'')
                .to_lowercase();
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
    let Some(script) = candidates.into_iter().find(|path| path.is_file()) else {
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

fn read_light_theme(paths: &Paths) -> bool {
    match read_script_value(paths, "LIGHT_THEME") {
        Some(value) => !disabled_value(&value),
        None => false,
    }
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

fn write_state(paths: &Paths, enabled: bool) {
    let text = if enabled { "on\n" } else { "off\n" };
    if fs::read_to_string(&paths.state_file).map(|old| old == text).unwrap_or(false) {
        return;
    }
    let Some(parent) = paths.state_file.parent() else {
        return;
    };
    if fs::create_dir_all(parent).is_err() {
        return;
    }
    let tmp = paths.state_file.with_extension("tmp");
    if fs::write(&tmp, text).is_ok() {
        let _ = fs::rename(&tmp, &paths.state_file);
    }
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

fn build_palette(paths: &Paths) -> Palette {
    let (active, inactive) = read_theme_colors(paths);
    let mode = current_mode(paths);
    let light = read_light_theme(paths);
    let white = [255, 255, 255];
    let dark_text = [20, 22, 24];
    let light_text = [245, 245, 245];
    let (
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
        control_bg,
    ) = if light {
        let bg = mix(white, active, 0.47);
        let surface = mix(white, active, 0.42);
        let raised = mix(white, active, 0.31);
        let border = mix(white, active, 0.70);
        let text = mix([24, 26, 30], active, 0.04);
        let text_dim = mix([72, 78, 88], active, 0.05);
        let accent = mix(active, [16, 18, 22], 0.18);
        let accent_hover = mix(accent, white, 0.10);
        let link = readable_on_light(mix(active, [0, 0, 0], 0.30), 0.30);
        let link_hover = readable_on_light(mix(link, [0, 0, 0], 0.15), 0.26);
        let link_visited = mix(link, [126, 90, 180], 0.30);
        let selection_bg = active;
        let control_bg = mix(white, active, 0.55);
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
            control_bg,
        )
    } else {
        let bg = mix(BASE_SURFACE, active, 0.18);
        let surface = mix(BASE_SURFACE, active, 0.26);
        let raised = mix(BASE_SURFACE, active, 0.34);
        let border = mix(BASE_SURFACE, active, 0.46);
        let text = mix(FRONT, active, 0.05);
        let text_dim = mix(DIM, active, 0.16);
        let accent = active;
        let accent_hover = mix(active, white, 0.25);
        let link = mix(active, white, 0.48);
        let link_hover = mix(active, white, 0.72);
        let link_visited = mix(link, [196, 170, 232], 0.35);
        let selection_bg = mix(BASE_SURFACE, active, 0.68);
        let control_bg = mix(BASE_SURFACE, active, 0.30);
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
            control_bg,
        )
    };
    let selection_fg = if luminance(selection_bg) > 0.55 {
        dark_text
    } else {
        light_text
    };
    Palette {
        mode: if mode.is_empty() { "klass".to_string() } else { mode },
        light,
        accent: rgb_hex(accent),
        accent_hover: rgb_hex(accent_hover),
        inactive: rgb_hex(inactive),
        bg: rgb_hex(bg),
        surface: rgb_hex(surface),
        raised: rgb_hex(raised),
        border: rgb_hex(border),
        text: rgb_hex(text),
        text_dim: rgb_hex(text_dim),
        link: rgb_hex(link),
        link_hover: rgb_hex(link_hover),
        link_visited: rgb_hex(link_visited),
        selection_bg: rgb_hex(selection_bg),
        selection_fg: rgb_hex(selection_fg),
        control_bg: rgb_hex(control_bg),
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

struct JsonParser<'a> {
    bytes: &'a [u8],
    pos: usize,
}

impl<'a> JsonParser<'a> {
    fn new(bytes: &'a [u8]) -> Self {
        Self { bytes, pos: 0 }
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
                    if !send_message(&format!(
                        "{{\"type\":\"ack\",\"enabled\":{}}}",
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

        let glass = read_glass_enabled(&paths);
        if glass != last_glass {
            last_glass = glass;
            write_state(&paths, glass);
        }
        let state = read_state(&paths);
        if state != last_state {
            last_state = state;
            if !send_message(&state_message(last_state, last_glass)) {
                return;
            }
        }
        let palette = build_palette(&paths);
        if palette != last_theme {
            last_theme = palette;
            if !send_message(&theme_message(&last_theme)) {
                return;
            }
        }
    }
}
