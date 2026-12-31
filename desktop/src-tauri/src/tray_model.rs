//! Pure native-menu projection and mutation planning. The engine remains the
//! authority for OS capability/registration/geometry checks. No title is used
//! as source identity, and every apply carries both emergency and config CAS.
use crate::i18n::text;
use serde_json::{json, Value};
use std::collections::HashSet;

#[derive(Clone, Debug, PartialEq, Eq, serde::Serialize)]
pub struct Entry {
    pub id: String,
    pub label: String,
    pub enabled: bool,
    pub checked: Option<bool>,
}
#[derive(Clone, Debug, PartialEq, Eq, serde::Serialize)]
pub struct Group {
    pub label: String,
    pub entries: Vec<Entry>,
}
#[derive(Clone, Debug, PartialEq, Eq, serde::Serialize)]
pub struct MenuModel {
    pub emergency_sequence: u64,
    pub status: String,
    pub testcard_label: String,
    /// Dispatch uses semantic state, never translated text. The controller
    /// additionally treats a pending operation or absent model as an Off intent.
    pub wants_off: bool,
    pub power: Entry,
    pub fullscreen: Option<Entry>,
    pub automatic: Entry,
    pub sources: Vec<Entry>,
    pub effects: Vec<Entry>,
    pub settings: Vec<Group>,
    pub confirmation_pending: bool,
}
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Action {
    Power,
    Follow,
    Off,
    Source(String),
    Monitor(u32),
    Preset(String),
    Shader(String),
    Shape(String),
    Fullscreen(bool),
    Format(String),
    Framing(String),
    InputMode(String),
    Scale(String),
    Dar(String),
    Backend(String),
    Hotkeys(String),
}
#[derive(Clone, Debug, PartialEq)]
pub struct Mutation {
    pub kind: &'static str,
    pub payload: Value,
}

/// Escape Windows menu mnemonics and remove shortcut/control injection while
/// preserving ordinary Unicode names. The identity always uses unmodified data.
pub fn menu_label(value: &str) -> String {
    value
        .chars()
        .map(|c| if c.is_control() { ' ' } else { c })
        .collect::<String>()
        .replace('&', "&&")
}
fn hex(value: &str) -> String {
    use std::fmt::Write;
    let mut out = String::with_capacity(value.len() * 2);
    for byte in value.as_bytes() {
        let _ = write!(out, "{byte:02x}");
    }
    out
}
fn unhex(value: &str) -> Option<String> {
    if value.is_empty() || value.len() > 32768 || value.len() % 2 != 0 {
        return None;
    }
    let mut bytes = Vec::with_capacity(value.len() / 2);
    for pair in value.as_bytes().chunks_exact(2) {
        let digit = |b| match b {
            b'0'..=b'9' => Some(b - b'0'),
            b'a'..=b'f' => Some(b - b'a' + 10),
            _ => None,
        };
        bytes.push(digit(pair[0])? * 16 + digit(pair[1])?);
    }
    String::from_utf8(bytes).ok()
}
fn hash_id(value: &str) -> bool {
    value.len() == 64
        && value
            .bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}
fn one_of(value: &str, choices: &[&str]) -> bool {
    choices.contains(&value)
}
impl Action {
    pub fn id(&self) -> String {
        let suffix = match self {
            Self::Power => "power".into(),
            Self::Follow => "follow".into(),
            Self::Off => "off".into(),
            Self::Source(key) => format!("source:{}", hex(key)),
            Self::Monitor(index) => format!("monitor:{index}"),
            Self::Preset(name) => format!("preset:{}", hex(name)),
            Self::Shader(id) => format!("shader:{id}"),
            Self::Shape(v) => format!("shape:{v}"),
            Self::Fullscreen(true) => "fullscreen:on".into(),
            Self::Fullscreen(false) => "fullscreen:off".into(),
            Self::Format(v) => format!("format:{v}"),
            Self::Framing(v) => format!("framing:{v}"),
            Self::InputMode(v) => format!("input:{v}"),
            Self::Scale(v) => format!("scale:{v}"),
            Self::Dar(v) => format!("dar:{v}"),
            Self::Backend(v) => format!("backend:{v}"),
            Self::Hotkeys(v) => format!("hotkeys:{v}"),
        };
        format!("model:{suffix}")
    }
}
pub fn parse_action(id: &str) -> Option<Action> {
    let value = id.strip_prefix("model:")?;
    if value == "power" {
        return Some(Action::Power);
    }
    if value == "follow" {
        return Some(Action::Follow);
    }
    if value == "off" {
        return Some(Action::Off);
    }
    let (kind, value) = value.split_once(':')?;
    Some(match kind {
        "source" => Action::Source(unhex(value)?),
        "monitor" => {
            let index = value.parse::<u32>().ok()?;
            if index > 1024 || index.to_string() != value {
                return None;
            }
            Action::Monitor(index)
        }
        "preset" => Action::Preset(unhex(value)?),
        "shader" if hash_id(value) => Action::Shader(value.into()),
        "shape" if one_of(value, &["flat", "rounded", "convex"]) => Action::Shape(value.into()),
        "fullscreen" if one_of(value, &["on", "off"]) => Action::Fullscreen(value == "on"),
        "format" if one_of(value, &["off", "mask", "window", "system"]) => {
            Action::Format(value.into())
        }
        "framing" if one_of(value, &["native", "fit43", "crop43"]) => Action::Framing(value.into()),
        "input" if one_of(value, &["mouse-exact", "keyboard-gamepad"]) => {
            Action::InputMode(value.into())
        }
        "scale" if one_of(value, &["fit", "crop", "stretch"]) => Action::Scale(value.into()),
        "dar" if one_of(value, &["auto", "4:3"]) => Action::Dar(value.into()),
        "backend"
            if one_of(
                value,
                &[
                    "full-direct",
                    "full-auto",
                    "full-gpu",
                    "full-compatibility",
                    "overlay",
                ],
            ) =>
        {
            Action::Backend(value.into())
        }
        "hotkeys" if one_of(value, &["standard", "compact"]) => Action::Hotkeys(value.into()),
        _ => return None,
    })
}
fn bad(field: &str) -> String {
    crate::localized!(
        "Движок вернул неполное или неизвестное состояние ({field}). Подождите немного и снова откройте меню.",
        "The engine returned an incomplete or unknown state ({field}). Wait a moment and reopen the menu."
    )
}
fn string<'a>(value: &'a Value, pointer: &str) -> Result<&'a str, String> {
    value
        .pointer(pointer)
        .and_then(Value::as_str)
        .ok_or_else(|| bad(pointer))
}
fn boolean(value: &Value, pointer: &str) -> Result<bool, String> {
    value
        .pointer(pointer)
        .and_then(Value::as_bool)
        .ok_or_else(|| bad(pointer))
}
fn number(value: &Value, pointer: &str, min: f64, max: f64) -> Result<f64, String> {
    let n = value
        .pointer(pointer)
        .and_then(Value::as_f64)
        .ok_or_else(|| bad(pointer))?;
    if n.is_finite() && n >= min && n <= max {
        Ok(n)
    } else {
        Err(bad(pointer))
    }
}
fn enumeration<'a>(value: &'a Value, pointer: &str, choices: &[&str]) -> Result<&'a str, String> {
    let s = string(value, pointer)?;
    if one_of(s, choices) {
        Ok(s)
    } else {
        Err(bad(pointer))
    }
}
fn array<'a>(value: &'a Value, pointer: &str) -> Result<&'a [Value], String> {
    value
        .pointer(pointer)
        .and_then(Value::as_array)
        .map(Vec::as_slice)
        .ok_or_else(|| bad(pointer))
}
fn effect_fields(value: &Value) -> Result<(), String> {
    for field in [
        "/crt/scanlines",
        "/crt/mask",
        "/crt/bloom",
        "/crt/softness",
        "/crt/vignette",
        "/crt/curvature",
        "/vhs/chroma_bleed",
        "/vhs/noise",
        "/vhs/jitter",
        "/vhs/tracking",
    ] {
        number(value, field, 0., 1.)?;
    }
    Ok(())
}
fn validate_config(c: &Value) -> Result<(), String> {
    if c["version"].as_u64() != Some(1) {
        return Err(bad("config.version"));
    }
    enumeration(c, "/mode", &["full", "overlay"])?;
    boolean(c, "/enabled")?;
    if c.get("auto_window").is_some() {
        boolean(c, "/auto_window")?;
    }
    enumeration(
        c,
        "/capture/transfer",
        &["direct", "auto", "gpu", "compatibility"],
    )?;
    if c["capture"].get("allow_window_capture").is_some() {
        boolean(c, "/capture/allow_window_capture")?;
    }
    enumeration(c, "/target/kind", &["window", "monitor"])?;
    if c["target"]["monitor"]
        .as_u64()
        .filter(|n| *n <= 1024)
        .is_none()
    {
        return Err(bad("target.monitor"));
    }
    let title = string(c, "/target/window_title")?;
    if title.len() > 4096
        || title.contains('\0')
        || (c["target"]["kind"] == "window"
            && title.trim().is_empty()
            && (c["enabled"] == true || c["aspect"]["enabled"] == true))
    {
        return Err(bad("target.window_title"));
    }
    enumeration(
        c,
        "/preset",
        &[
            "Subtle CRT",
            "CRT Classic",
            "Soft TV",
            "VHS Light",
            "VHS Tape",
            "Custom",
        ],
    )?;
    number(c, "/effects/intensity", 0., 1.)?;
    boolean(c, "/effects/freeze_noise")?;
    if c["effects"]["noise_seed"]
        .as_u64()
        .filter(|n| *n <= u32::MAX.into())
        .is_none()
    {
        return Err(bad("effects.noise_seed"));
    }
    effect_fields(&c["effects"])?;
    enumeration(c, "/screen/shape", &["flat", "rounded", "convex"])?;
    number(c, "/screen/corner_radius", 0., 0.2)?;
    number(c, "/screen/curvature", 0., 1.)?;
    number(c, "/screen/glass", 0., 1.)?;
    boolean(c, "/aspect/enabled")?;
    enumeration(c, "/aspect/method", &["mask", "window", "system"])?;
    enumeration(c, "/aspect/scale", &["fit", "crop", "stretch"])?;
    number(c, "/aspect/source_dar", 0., 100.)?;
    enumeration(c, "/input_mode", &["mouse-exact", "keyboard-gamepad"])?;
    let id = string(c, "/shader/id")?;
    if !id.is_empty() && !hash_id(id) {
        return Err(bad("shader.id"));
    }
    let params = array(c, "/shader/params")?;
    if params.len() != 8
        || params.iter().any(|p| {
            p.as_f64()
                .is_none_or(|v| !v.is_finite() || v.abs() > 1e6 || (id.is_empty() && v != 0.))
        })
    {
        return Err(bad("shader.params"));
    }
    let toggle = string(c, "/hotkeys/toggle")?;
    let emergency = string(c, "/hotkeys/emergency")?;
    if toggle.trim().is_empty()
        || emergency.trim().is_empty()
        || toggle.eq_ignore_ascii_case(emergency)
    {
        return Err(bad("hotkeys"));
    }
    Ok(())
}
pub fn distortion_hint() -> &'static str {
    text(
        "На вкладке «Экран» раскройте «Масштаб и пропорции». В списке «Искажения изображения» выберите «Разрешить произвольные искажения». Клики могут смещаться.",
        "On the Screen tab, expand Scaling and aspect ratio. Under Image distortion, select Allow arbitrary distortion. Clicks may no longer line up.",
    )
}

fn combinations(c: &Value) -> Result<(), String> {
    let full = c["mode"] == "full";
    if c["capture"]["transfer"] == "direct"
        && (!full || c["capture"]["allow_window_capture"] != false)
    {
        return Err(bad("capture.allow_window_capture"));
    }
    let window = c["target"]["kind"] == "window";
    let exact = c["input_mode"] == "mouse-exact";
    if !c["shader"]["id"].as_str().unwrap_or_default().is_empty() && !full {
        return Err(text(
            "Свой шейдер требует полной обработки изображения.",
            "Custom shaders require full image processing.",
        )
        .into());
    }
    if full && !window {
        return Err(text(
            "Для полной обработки выберите окно игры.",
            "Select a game window for full image processing.",
        )
        .into());
    }
    if exact && (c["aspect"]["scale"] != "fit" || c["aspect"]["source_dar"].as_f64() != Some(0.)) {
        let reason = text(
            "Обрезка, растяжение и смена пропорций смещают изображение.",
            "Cropping, stretching and changing the aspect ratio move the image.",
        );
        return Err(format!("{reason} {}", distortion_hint()));
    }
    if c["aspect"]["enabled"] == true && c["aspect"]["method"] == "window" && !window {
        return Err(text("Сначала выберите окно игры.", "Select a game window first.").into());
    }
    if c["screen"]["shape"] == "convex" && !full {
        return Err(text(
            "Выпуклый экран требует полной обработки изображения.",
            "A curved screen requires full image processing.",
        )
        .into());
    }
    Ok(())
}
struct Snapshot<'a> {
    config: &'a Value,
    sequence: u64,
    should_stop: bool,
    recovery: bool,
    confirmation: bool,
    fullscreen_supported: bool,
    fullscreen_owned: bool,
    fullscreen_active: bool,
    live_window: bool,
}
impl<'a> Snapshot<'a> {
    fn read(raw: &'a Value, available: &[Value]) -> Result<Self, String> {
        let sequence = raw["emergency_sequence"]
            .as_u64()
            .ok_or_else(|| bad("emergency_sequence"))?;
        let config = &raw["config"];
        validate_config(config)?;
        combinations(config)?;
        let phase = enumeration(
            raw,
            "/runtime/phase",
            &[
                "starting",
                "active",
                "ready",
                "disabled",
                "bypass",
                "paused-settings",
                "paused-stale",
                "waiting-source",
                "paused-focus",
                "paused-moving",
                "paused-offscreen",
                "waiting-frame",
                "source-closed",
                "error",
                "recovery-error",
            ],
        )?;
        enumeration(
            raw,
            "/runtime/backend",
            &[
                "",
                "lightweight",
                "full-gpu",
                "full-compatibility",
                "d3d9",
                "d3d9-fullscreen",
                "d3d11",
                "d3d11-fullscreen",
                "d3d12",
                "d3d12-fullscreen",
                "vulkan",
                "opengl",
            ],
        )?;
        let runtime_on = boolean(raw, "/runtime/enabled")?;
        boolean(raw, "/runtime/effect_active")?;
        boolean(raw, "/runtime/surface_visible")?;
        let format = boolean(raw, "/runtime/format_active")?;
        // An older engine has neither field. Never send it an unrecognised
        // geometry request, or infer ownership just from the window size.
        let fullscreen_supported = raw["runtime"].get("fullscreen_owned").is_some()
            || raw["runtime"].get("fullscreen_active").is_some();
        let fullscreen_owned = fullscreen_supported && boolean(raw, "/runtime/fullscreen_owned")?;
        let fullscreen_active = fullscreen_supported && boolean(raw, "/runtime/fullscreen_active")?;
        let recovery = boolean(raw, "/runtime/recovery_pending")? || phase == "recovery-error";
        let unsaved = boolean(raw, "/runtime/unsaved")?;
        for path in ["/runtime/gpu/state", "/runtime/compatibility/state"] {
            enumeration(
                raw,
                path,
                &["unknown", "available", "unavailable", "failed"],
            )?;
        }
        let confirmation = match raw.get("confirmation_deadline") {
            None | Some(Value::Null) => false,
            Some(Value::String(s)) if !s.is_empty() => true,
            _ => return Err(bad("confirmation_deadline")),
        };
        let selected = raw
            .get("source")
            .filter(|s| !s.is_null())
            .map(source_key)
            .transpose()?;
        // A confirmed OS format can be active with the filter off. Preserve
        // its Restore button and allow Power to start the filter on that same
        // window. Without a live match, keep emergency restoration reachable.
        let aspect = config["aspect"]["enabled"] == true;
        let live_window = config["target"]["kind"] == "window"
            && !matches!(phase, "waiting-source" | "source-closed")
            && selected.is_some_and(|key| window_by_key(available, &key).is_some());
        let can_keep_format = aspect
            && format
            && changes_os_geometry(config)
            && live_window
            && phase != "paused-stale";
        let should_stop = (config["auto_window"] == true && phase == "waiting-source")
            || config["enabled"] == true
            || runtime_on
            || (aspect || format) && !can_keep_format
            || fullscreen_owned && !live_window
            || phase == "error"
            || recovery
            || unsaved
            || confirmation;
        Ok(Self {
            config,
            sequence,
            should_stop,
            recovery,
            confirmation,
            fullscreen_supported,
            fullscreen_owned,
            fullscreen_active,
            live_window,
        })
    }
}
fn changes_os_geometry(config: &Value) -> bool {
    matches!(
        config["aspect"]["method"].as_str(),
        Some("window" | "system")
    )
}
fn window_by_key<'a>(windows: &'a [Value], key: &str) -> Option<&'a Value> {
    windows
        .iter()
        .find(|w| source_key(w).is_ok_and(|candidate| candidate == key))
}
pub(crate) fn source_key(source: &Value) -> Result<String, String> {
    let hwnd = string(source, "/hwnd")?;
    let handle = hwnd
        .strip_prefix("0x")
        .and_then(|h| u64::from_str_radix(h, 16).ok());
    let pid = source["pid"]
        .as_u64()
        .filter(|pid| *pid > 0 && *pid <= u32::MAX.into());
    let created = string(source, "/process_created")?;
    let title = string(source, "/title")?;
    if handle.is_none_or(|h| h == 0)
        || pid.is_none()
        || (!created.is_empty() && created.parse::<u64>().is_err())
        || title.trim().is_empty()
        || title.len() > 4096
        || title.contains('\0')
    {
        return Err(bad("source"));
    }
    Ok(format!("window:{hwnd}:{}:{created}", pid.unwrap()))
}
fn windows(sources: &Value) -> Result<&[Value], String> {
    let windows = array(sources, "/windows")?;
    let mut seen = HashSet::new();
    for window in windows {
        if !seen.insert(source_key(window)?) {
            return Err(bad("duplicate source identity"));
        }
    }
    Ok(windows)
}
fn descriptors(shaders: &Value) -> Result<&[Value], String> {
    let items = array(shaders, "/items")?;
    if items.len() > 128 {
        return Err(bad("shader count"));
    }
    let mut seen = HashSet::new();
    for item in items {
        let id = string(item, "/id")?;
        if !hash_id(id) || !seen.insert(id) || item["version"].as_u64() != Some(1) {
            return Err(bad("shader identity"));
        }
        let name = string(item, "/name")?;
        if name.trim().is_empty() || name.chars().count() > 80 {
            return Err(bad("shader name"));
        }
        enumeration(item, "/coordinates", &["preserve", "warp"])?;
        let params = array(item, "/parameters")?;
        if params.len() > 8
            || params.iter().any(|p| {
                p["default"]
                    .as_f64()
                    .is_none_or(|n| !n.is_finite() || n.abs() > 1e6)
            })
        {
            return Err(bad("shader parameters"));
        }
    }
    Ok(items)
}
fn presets(snapshot: &Value) -> Result<&[Value], String> {
    let values = array(snapshot, "/presets")?;
    let mut seen = HashSet::new();
    for preset in values {
        let name = string(preset, "/name")?;
        if !one_of(
            name,
            &[
                "Subtle CRT",
                "CRT Classic",
                "Soft TV",
                "VHS Light",
                "VHS Tape",
                "Custom",
            ],
        ) || !seen.insert(name)
        {
            return Err(bad("preset name"));
        }
        effect_fields(&preset["effects"])?;
    }
    Ok(values)
}
fn backend_check(c: &Value, snapshot: &Value) -> Result<(), String> {
    if c["mode"] != "full" {
        return Ok(());
    }
    let gpu = snapshot["runtime"]["gpu"]["state"] == "unavailable";
    let cpu = snapshot["runtime"]["compatibility"]["state"] == "unavailable";
    match c["capture"]["transfer"].as_str() {
        Some("gpu") if gpu => Err(text(
            "Захват через GPU недоступен. Выберите «Захват окна Windows» или «Захват окна · CPU».",
            "GPU capture is unavailable. Choose Windows capture or Window capture · CPU.",
        )
        .into()),
        Some("compatibility") if cpu => Err(text(
            "Режим совместимости CPU недоступен.",
            "CPU compatibility mode is unavailable.",
        )
        .into()),
        Some("auto") if gpu && cpu => Err(text(
            "Захват окна недоступен. Выберите «В игре» или лёгкий режим.",
            "Window capture is unavailable. Choose In-game or Lightweight.",
        )
        .into()),
        _ => Ok(()),
    }
}
pub fn window_capture(c: &Value) -> bool {
    c["mode"] == "full"
        && c["capture"]["allow_window_capture"] == true
        && matches!(
            c["capture"]["transfer"].as_str(),
            Some("auto" | "gpu" | "compatibility")
        )
}

pub fn capture_hint() -> &'static str {
    text(
        "На вкладке «Производительность» выберите «Захват окна Windows».",
        "Choose Windows capture on the Performance tab.",
    )
}

fn direct_ready(c: &Value) -> Result<(), String> {
    if c["aspect"]["enabled"] == true {
        return Err(text(
            "Сначала восстановите размер окна или разрешение Windows.",
            "Restore the window size or Windows resolution first.",
        )
        .into());
    }
    let dar = c["aspect"]["source_dar"].as_f64();
    if dar != Some(0.) && dar != Some(4. / 3.) {
        return Err(text(
            "Для режима «В игре» выберите исходные пропорции или 4:3.",
            "Choose the original aspect ratio or 4:3 for In-game mode.",
        )
        .into());
    }
    let screen = &c["screen"];
    if screen["shape"] != "flat"
        && (screen["corner_radius"].as_f64() != Some(0.04)
            || screen["glass"].as_f64() != Some(0.15)
            || screen["shape"] == "convex" && screen["curvature"].as_f64() != Some(0.18))
    {
        return Err(text(
            "Выберите форму экрана заново, чтобы вернуть стандартные настройки для режима «В игре».",
            "Select the screen shape again to restore the In-game defaults.",
        )
        .into());
    }
    if c["preset"] == "Custom" || c["shader"]["id"] != "" {
        return Err(text(
            "Для режима «В игре» выберите встроенный эффект.",
            "Choose a built-in effect for In-game mode.",
        )
        .into());
    }
    Ok(())
}

pub fn check_vulkan(c: &Value) -> Result<(), String> {
    if c["mode"] != "full"
        || c["capture"]["transfer"] != "direct"
        || c["capture"]["allow_window_capture"] != false
        || c["auto_window"] != true
    {
        return Err(text(
            "Для запуска через Vulkan выберите «В игре» на вкладке «Производительность» и включите автоматический выбор окна.",
            "To launch with Vulkan, select In-game on the Performance tab and enable automatic window selection.",
        ).into());
    }
    // The launcher reads a fresh engine snapshot without going through build().
    validate_config(c)?;
    combinations(c)?;
    direct_ready(c)
}

/// Call with a fresh snapshot only after checking its sequence against the
/// clicked menu's sequence. Never retry a rejected CAS against a newer config.
/// `Off` intentionally works even when the read model is unavailable.
pub fn plan(
    action: &Action,
    snapshot: &Value,
    sources: &Value,
    shaders: &Value,
) -> Result<Mutation, String> {
    if *action == Action::Off {
        return Ok(Mutation {
            kind: "emergency",
            payload: json!({"session_only":true}),
        });
    }
    if parse_action(&action.id()).as_ref() != Some(action) {
        return Err(text("Неизвестная команда меню.", "Unknown menu command.").into());
    }
    let available = windows(sources)?;
    let state = Snapshot::read(snapshot, available)?;
    if *action == Action::Power && state.should_stop {
        return plan(&Action::Off, snapshot, sources, shaders);
    }
    if state.recovery || state.confirmation && *action != Action::Format("off".into()) {
        return Err(text(
            "Сначала завершите восстановление или подтвердите видеорежим.",
            "Complete restoration or confirm the display mode first.",
        )
        .into());
    }
    let mut config = state.config.clone();
    let direct = config["capture"]["transfer"] == "direct";
    if matches!(action, Action::Shader(_)) && !window_capture(&config)
        || direct
            && match action {
                Action::Preset(name) => name == "Custom",
                Action::Format(method) => method != "off",
                _ => false,
            }
    {
        return Err(capture_hint().into());
    }
    if *action == Action::Power {
        if direct {
            direct_ready(&config)?;
        } else if config["mode"] == "full" && !window_capture(&config) {
            // resume_auto returns before the normal apply preflight below.
            return Err(capture_hint().into());
        }
    }
    let mut source = snapshot.get("source").filter(|s| !s.is_null()).cloned();
    match action {
        Action::Off => unreachable!(),
        Action::Follow => {
            if state.fullscreen_owned
                || config["aspect"]["enabled"] == true
                || (config["target"]["kind"] == "monitor" && config["enabled"] == true)
            {
                return Err(text(
                    "Сначала восстановите окно или выключите эффект.",
                    "Restore the window or turn the effect off first.",
                )
                .into());
            }
            config["auto_window"] = json!(true);
        }
        Action::Power => {
            if config["auto_window"] == true && !state.live_window && config["enabled"] == false {
                return Ok(Mutation {
                    kind: "resume_auto",
                    payload: json!({"expected_emergency_sequence":state.sequence}),
                });
            }
            if config["target"]["kind"] != "window" {
                return Err(text(
                    "Выберите окно игры. Захват всего монитора не поддерживается.",
                    "Select a game window. Whole-monitor capture is not supported.",
                )
                .into());
            }
            config["enabled"] = json!(true);
            config["effects"]["intensity"] = json!(1);
        }
        Action::Source(key) => {
            config["auto_window"] = json!(false);
            let chosen = window_by_key(available, key)
                .ok_or(text(
                    "Окно закрыто или изменилось. Подождите немного, снова откройте меню «Игра» и выберите окно.",
                    "The window closed or changed. Wait a moment, reopen the Game menu, and select a window again.",
                ))?;
            // A switch authorizes a new capture target, never a new resize
            // or display mode. Treat a closed old source as a different one.
            if changes_os_geometry(&config)
                && source.as_ref().map(source_key).transpose()?.as_ref() != Some(key)
            {
                config["aspect"]["enabled"] = json!(false);
            }
            config["target"] = json!({"kind":"window","monitor":0,"window_title":chosen["title"]});
            source = Some(chosen.clone());
        }
        Action::Monitor(index) => {
            config["auto_window"] = json!(false);
            let monitor = array(sources, "/monitors")?
                .iter()
                .any(|m| m["index"].as_u64() == Some((*index).into()));
            if !monitor {
                return Err(text(
                    "Монитор больше недоступен.",
                    "The display is no longer available.",
                )
                .into());
            }
            config["target"] = json!({"kind":"monitor","monitor":index,"window_title":""});
            source = None;
        }
        Action::Preset(name) => {
            let preset = presets(snapshot)?
                .iter()
                .find(|p| p["name"].as_str() == Some(name))
                .ok_or(text(
                    "Этот встроенный эффект недоступен.",
                    "This built-in effect is unavailable.",
                ))?;
            if direct {
                // In-game hosts expose the built-in preset as a unit.
                config["effects"] = preset["effects"].clone();
            } else if name != "Custom" {
                config["effects"]["crt"] = preset["effects"]["crt"].clone();
                config["effects"]["vhs"] = preset["effects"]["vhs"].clone();
            }
            config["preset"] = json!(name);
            config["shader"] = json!({"id":"","params":[0,0,0,0,0,0,0,0]});
            config["effects"]["intensity"] = json!(1);
        }
        Action::Shader(id) => {
            if config["target"]["kind"] != "window" {
                return Err(text(
                    "Для своего эффекта выберите окно игры.",
                    "Select a game window to use a custom effect.",
                )
                .into());
            }
            let shader = descriptors(shaders)?
                .iter()
                .find(|s| s["id"] == *id)
                .ok_or(text(
                    "Эффект больше недоступен. Импортируйте файл заново.",
                    "The effect is no longer available. Import the file again.",
                ))?;
            if shader["coordinates"] == "warp" && config["input_mode"] != "keyboard-gamepad" {
                let reason = text(
                    "Этот шейдер смещает изображение.",
                    "This shader moves the image.",
                );
                return Err(format!("{reason} {}", distortion_hint()));
            }
            // Re-selecting the current immutable asset must preserve saved values.
            if config["shader"]["id"] != *id {
                let mut params = vec![json!(0); 8];
                for (i, parameter) in array(shader, "/parameters")?.iter().enumerate() {
                    params[i] = parameter["default"].clone();
                }
                config["shader"] = json!({"id":id,"params":params});
            }
            config["effects"]["intensity"] = json!(1);
        }
        Action::Shape(shape) => {
            if !direct && shape == "convex" && config["auto_window"] == true {
                if !state.live_window {
                    return Err(text(
                        "Сначала выберите одно окно для выпуклого экрана.",
                        "Choose one window for the convex screen first.",
                    )
                    .into());
                }
                config["auto_window"] = json!(false);
            }
            if direct && matches!(shape.as_str(), "rounded" | "convex") {
                config["screen"]["corner_radius"] = json!(0.04);
                config["screen"]["glass"] = json!(0.15);
                if shape == "convex" {
                    config["screen"]["curvature"] = json!(0.18);
                }
            }
            config["screen"]["shape"] = json!(shape);
        }
        Action::Fullscreen(enable) => {
            if !state.fullscreen_supported || !state.live_window {
                return Err(
                    text("Сначала выберите окно игры.", "Select a game window first.").into(),
                );
            }
            if *enable
                && (config["aspect"]["enabled"] == true
                    || snapshot["runtime"]["format_active"] == true)
            {
                return Err(text(
                    "Сначала восстановите исходный формат окна.",
                    "Restore the original aspect ratio first.",
                )
                .into());
            }
            // A second click must never undo a newer change. Only restore
            // frames that the engine itself removed from this source.
            if *enable == state.fullscreen_owned || (*enable && state.fullscreen_active) {
                return Err(text(
                    "Режим окна изменился. Проверьте его и повторите команду.",
                    "The window mode changed. Check it and try again.",
                )
                .into());
            }
            let key = source_key(&snapshot["source"])?;
            let live = window_by_key(available, &key).ok_or_else(|| bad("source"))?;
            // The engine requires a process timestamp and matching source ID
            // before it changes a window's frame. Mirror that precondition.
            if live["process_created"] == "" || live["id"] != key {
                return Err(text(
                    "Не удалось проверить окно игры. Обновите список окон.",
                    "Could not verify the game window. Refresh the window list.",
                )
                .into());
            }
            return Ok(Mutation {
                kind: "apply",
                payload: json!({"config":state.config, "expected_config":state.config,
                    "source":live, "expected_emergency_sequence":state.sequence,
                    "fullscreen_window":enable}),
            });
        }
        Action::Format(method) => {
            if state.fullscreen_owned {
                return Err(text(
                    "Сначала верните окно из полноэкранного режима.",
                    "Restore the window before changing the aspect ratio.",
                )
                .into());
            }
            if method == "system" && config["target"]["kind"] != "window" {
                return Err(
                    text("Сначала выберите окно игры.", "Select a game window first.").into(),
                );
            }
            config["aspect"]["enabled"] = json!(method != "off");
            if method != "off" {
                config["aspect"]["method"] = json!(method);
            }
        }
        Action::Framing(frame) => {
            // An in-game frame transform never changes the window or display.
            // Reject stale commands after switching to Windows capture.
            if !direct {
                return Err(text(
                    "Для этой настройки выберите режим «В игре».",
                    "Select In-game mode for this setting.",
                )
                .into());
            }
            if frame != "native" {
                config["input_mode"] = json!("keyboard-gamepad");
            }
            config["aspect"]["source_dar"] = if frame == "native" {
                json!(0)
            } else {
                json!(4. / 3.)
            };
            config["aspect"]["scale"] = json!(if frame == "crop43" { "crop" } else { "fit" });
        }
        Action::InputMode(mode) => config["input_mode"] = json!(mode),
        Action::Scale(scale) => config["aspect"]["scale"] = json!(scale),
        Action::Dar(dar) => {
            config["aspect"]["source_dar"] = if dar == "auto" {
                json!(0)
            } else {
                json!(4. / 3.)
            }
        }
        Action::Backend(backend) => {
            config["mode"] = json!(if backend == "overlay" {
                "overlay"
            } else {
                "full"
            });
            // This is the only command that can consent to Windows capture.
            config["capture"]["allow_window_capture"] = json!(matches!(
                backend.as_str(),
                "full-auto" | "full-gpu" | "full-compatibility"
            ));
            config["capture"]["transfer"] = json!(match backend.as_str() {
                "full-direct" => "direct",
                "full-auto" => "auto",
                "full-compatibility" => "compatibility",
                _ => "gpu",
            });
        }
        Action::Hotkeys(profile) => {
            config["hotkeys"] = if profile == "compact" {
                json!({"toggle":"Ctrl+Shift+9","emergency":"Ctrl+Shift+0"})
            } else {
                json!({"toggle":"Ctrl+Alt+F9","emergency":"Ctrl+Alt+F10"})
            };
        }
    }
    if (*action == Action::Power || matches!(action, Action::Shape(shape) if shape == "convex"))
        && config["mode"] == "overlay"
        && config["target"]["kind"] == "window"
        && config["capture"]["transfer"] == "auto"
        && config["capture"]["allow_window_capture"] == true
    {
        config["mode"] = json!("full");
    }
    if config["capture"]["transfer"] == "direct"
        && (config["enabled"] == true || config["aspect"]["enabled"] == true)
    {
        direct_ready(&config)?;
    }
    if config["mode"] == "full"
        && config["capture"]["transfer"] != "direct"
        && !window_capture(&config)
    {
        return Err(capture_hint().into());
    }
    if window_capture(&config)
        && config["auto_window"] == true
        && config["screen"]["shape"] == "convex"
    {
        return Err(text(
            "Для захвата с выпуклым CRT сначала выберите одно окно игры.",
            "Choose one game window before using Windows capture with Curved CRT.",
        )
        .into());
    }
    validate_config(&config)?;
    combinations(&config)?;
    // An unavailable capture backend must not prevent repairing hotkeys or
    // saving unrelated preferences. Match the engine's preflight boundary:
    // selecting/starting capture and activating window/display geometry.
    let activating_format = config["aspect"]["enabled"] == true
        && (state.config["aspect"]["enabled"] != true
            || config["aspect"]["method"] != state.config["aspect"]["method"]);
    let needs_backend = matches!(
        action,
        Action::Power | Action::Backend(_) | Action::Source(_) | Action::Monitor(_)
    ) || config["mode"] != state.config["mode"]
        || config["capture"] != state.config["capture"]
        || config["target"] != state.config["target"]
        || activating_format;
    if needs_backend {
        backend_check(&config, snapshot)?;
    }
    // Warp assets must not become exact-mouse merely by changing another menu.
    if !config["shader"]["id"]
        .as_str()
        .unwrap_or_default()
        .is_empty()
        && config["input_mode"] == "mouse-exact"
    {
        let current = descriptors(shaders)?
            .iter()
            .find(|s| s["id"] == config["shader"]["id"])
            .ok_or(text(
                "Сведения о текущем шейдере недоступны. Выберите другой эффект.",
                "Current shader details are unavailable. Choose another effect.",
            ))?;
        if current["coordinates"] == "warp" {
            return Err(
                text("Текущий шейдер смещает изображение. Для режима «Точные клики» сначала выберите эффект без произвольных искажений.", "The current shader moves the image. To use Accurate clicks, first choose an effect without arbitrary distortion.").into(),
            );
        }
    }
    let restoring_format = *action == Action::Format("off".into());
    // A profile may refer to a GPU that the current driver cannot use and
    // a game that has already closed. Allow an explicit backend preference
    // while idle. The engine must defer capture until a live window is chosen.
    let idle_backend = matches!(action, Action::Backend(_))
        && config["enabled"] == false
        && config["aspect"]["enabled"] == false
        && snapshot["runtime"]["enabled"] == false
        && snapshot["runtime"]["format_active"] == false
        && snapshot["runtime"]["surface_visible"] == false;
    let needs_live_source = !restoring_format
        && !idle_backend
        && (*action == Action::Power
            || matches!(action, Action::Source(_))
            || config["enabled"] == true
            || config["aspect"]["enabled"] == true
            || config["mode"] != state.config["mode"]
            || config["capture"] != state.config["capture"]);
    if config["target"]["kind"] == "window" {
        if let Some(selected) = &source {
            let key = source_key(selected)?;
            let live = window_by_key(available, &key);
            if let Some(live) = live {
                source = Some(live.clone());
            } else if needs_live_source {
                return Err(text(
                    "Выбранное окно закрыто. Выберите новое окно игры.",
                    "The selected window closed. Select another game window.",
                )
                .into());
            } else {
                source = None;
            }
        } else if needs_live_source {
            return Err(text(
                "Выберите окно игры в меню «Игра».",
                "Select a game window in the Game menu.",
            )
            .into());
        }
    } else {
        source = None;
    }
    let mut payload = json!({"config":config,"expected_config":state.config,"expected_emergency_sequence":state.sequence});
    if matches!(action, Action::Format(method) if method == "window") {
        payload["reapply_window_format"] = json!(true);
    }
    if let Some(source) = source {
        payload["source"] = source;
    }
    Ok(Mutation {
        kind: "apply",
        payload,
    })
}

pub fn build(snapshot: &Value, sources: &Value, shaders: &Value) -> Result<MenuModel, String> {
    let available = windows(sources)?;
    let state = Snapshot::read(snapshot, available)?;
    let c = state.config;
    let packs = descriptors(shaders)?;
    let builtins = presets(snapshot)?;
    let make = |action: Action, label: &str, checked: Option<bool>| Entry {
        id: action.id(),
        label: menu_label(label),
        enabled: plan(&action, snapshot, sources, shaders).is_ok(),
        checked,
    };
    let selected = snapshot
        .get("source")
        .filter(|s| !s.is_null())
        .map(source_key)
        .transpose()?;
    let source_entries = available
        .iter()
        .map(|source| {
            let key = source_key(source).expect("validated source");
            let title = source["title"].as_str().unwrap();
            let duplicates = available
                .iter()
                .filter(|s| s["title"] == source["title"])
                .count();
            let label = if duplicates > 1 {
                format!(
                    "{title} · PID {} · {}",
                    source["pid"],
                    source["hwnd"].as_str().unwrap()
                )
            } else {
                title.into()
            };
            make(
                Action::Source(key.clone()),
                &label,
                Some(selected.as_ref() == Some(&key)),
            )
        })
        .collect();
    let custom_active = !c["shader"]["id"].as_str().unwrap().is_empty();
    let mut effects: Vec<Entry> = builtins
        .iter()
        .filter(|p| p["name"] != "Custom" || c["preset"] == "Custom" && !custom_active)
        .map(|p| {
            let name = p["name"].as_str().unwrap();
            make(
                Action::Preset(name.into()),
                if name == "Custom" {
                    text("Сохранённый эффект", "Saved effect")
                } else {
                    name
                },
                Some(!custom_active && c["preset"] == name),
            )
        })
        .collect();
    for shader in packs {
        let id = shader["id"].as_str().unwrap();
        let name = shader["name"].as_str().unwrap();
        let duplicate = packs.iter().filter(|p| p["name"] == name).count() > 1
            || builtins.iter().any(|p| p["name"] == name);
        let label = if duplicate {
            format!("{name} · {}", &id[..8])
        } else {
            name.into()
        };
        effects.push(make(
            Action::Shader(id.into()),
            &label,
            Some(c["shader"]["id"] == id),
        ));
    }
    if custom_active && !packs.iter().any(|s| s["id"] == c["shader"]["id"]) {
        effects.push(Entry {
            id: "model:missing-effect".into(),
            label: text("Текущий эффект недоступен", "Current effect unavailable").into(),
            enabled: false,
            checked: Some(true),
        });
    }
    let group = |label: &str, entries: Vec<Entry>| Group {
        label: label.into(),
        entries,
    };
    let choices = |items: &[(&str, &str)], to_action: fn(String) -> Action, current: &str| {
        items
            .iter()
            .map(|(id, label)| make(to_action((*id).into()), label, Some(current == *id)))
            .collect::<Vec<Entry>>()
    };
    let dar = c["aspect"]["source_dar"].as_f64().unwrap();
    let mut dar_entries = choices(
        &[
            ("auto", text("Как в окне", "As in the window")),
            ("4:3", text("4:3 · например 320×200", "4:3 · e.g. 320×200")),
        ],
        Action::Dar,
        if dar == 0. {
            "auto"
        } else if dar == 4. / 3. {
            "4:3"
        } else {
            "custom"
        },
    );
    if dar != 0. && dar != 4. / 3. {
        dar_entries.push(Entry {
            id: "model:dar-profile".into(),
            label: crate::localized!("Из профиля · {dar:.4}", "From profile · {dar:.4}"),
            enabled: false,
            checked: Some(true),
        });
    }
    // A legacy overlay+auto profile is staged Windows capture only when
    // the desktop user explicitly opted in. New profiles use full+direct.
    let backend = if c["mode"] == "full"
        || (c["capture"]["transfer"] == "auto" && c["capture"]["allow_window_capture"] == true)
    {
        format!("full-{}", c["capture"]["transfer"].as_str().unwrap())
    } else {
        "overlay".into()
    };
    let standard = c["hotkeys"] == json!({"toggle":"Ctrl+Alt+F9","emergency":"Ctrl+Alt+F10"});
    let compact = c["hotkeys"] == json!({"toggle":"Ctrl+Shift+9","emergency":"Ctrl+Shift+0"});
    let mut hotkeys = choices(
        &[
            ("standard", "Ctrl+Alt+F9 / Ctrl+Alt+F10"),
            ("compact", "Ctrl+Shift+9 / Ctrl+Shift+0"),
        ],
        Action::Hotkeys,
        if standard {
            "standard"
        } else if compact {
            "compact"
        } else {
            "custom"
        },
    );
    if !standard && !compact {
        hotkeys.insert(
            0,
            Entry {
                id: "model:hotkeys-current".into(),
                label: menu_label(&format!(
                    "{} / {}",
                    c["hotkeys"]["toggle"].as_str().unwrap(),
                    c["hotkeys"]["emergency"].as_str().unwrap()
                )),
                enabled: false,
                checked: Some(true),
            },
        );
    }
    // Describe the user's saved bindings, including custom profiles. These
    // rows are informational; selecting a profile below still uses normal CAS.
    hotkeys.splice(
        0..0,
        [
            (
                "toggle",
                text("Включить / выключить эффект", "Toggle effect"),
            ),
            (
                "emergency",
                text(
                    "Аварийно отключить и восстановить",
                    "Emergency off and restore",
                ),
            ),
        ]
        .map(|(key, action)| Entry {
            id: format!("model:hotkey-help-{key}"),
            label: menu_label(&format!(
                "{} — {action}",
                c["hotkeys"][key].as_str().unwrap()
            )),
            enabled: false,
            checked: None,
        }),
    );
    let mut format_entries = choices(
        &[
            ("off", text("Исходный формат", "Original aspect ratio")),
            ("window", text("Окно игры 4:3", "4:3 game window")),
            ("system", text("Разрешение Windows…", "Windows resolution…")),
        ],
        Action::Format,
        if c["aspect"]["enabled"] == true {
            c["aspect"]["method"].as_str().unwrap()
        } else {
            "off"
        },
    );
    if c["aspect"]["enabled"] == true
        && c["aspect"]["method"] == "window"
        && snapshot["runtime"]["format_active"] != true
    {
        if let Some(entry) = format_entries
            .iter_mut()
            .find(|entry| entry.id == "model:format:window")
        {
            entry.checked = Some(false);
        }
    }
    // Retired formats remain readable/restorable in legacy profiles. Show the
    // actual preference without offering to activate it or migrating on read.
    let retired_format = match c["aspect"]["method"].as_str() {
        Some("mask") => Some((
            "mask",
            text("Маска 4:3 · из профиля", "4:3 mask · from profile"),
        )),
        _ => None,
    };
    if let Some((method, label)) = retired_format.filter(|_| c["aspect"]["enabled"] == true) {
        format_entries.insert(
            0,
            Entry {
                id: format!("model:format-profile-{method}"),
                label: label.into(),
                enabled: false,
                checked: Some(true),
            },
        );
    }
    let direct = c["capture"]["transfer"] == "direct";
    let mut distortion_entries = choices(
        &[
            (
                "mouse-exact",
                if direct {
                    text("Без обрезки и растяжения", "No cropping or stretching")
                } else {
                    text("Точные клики", "Accurate clicks")
                },
            ),
            (
                "keyboard-gamepad",
                text(
                    "Разрешить произвольные искажения",
                    "Allow arbitrary distortion",
                ),
            ),
        ],
        Action::InputMode,
        c["input_mode"].as_str().unwrap(),
    );
    distortion_entries.extend([
        Entry {
            id: "model:distortion-help-devices".into(),
            label: text(
                "Клавиатура и мышь работают в обоих режимах",
                "Keyboard and mouse work in both modes",
            )
            .into(),
            enabled: false,
            checked: None,
        },
        Entry {
            id: "model:distortion-help-clicks".into(),
            label: if direct {
                text(
                    "При выпуклости или смене пропорций системный курсор может не совпадать с кнопками",
                    "Curvature or aspect changes can move buttons away from the system cursor",
                )
            } else {
                text(
                    "При произвольных искажениях клики могут смещаться",
                    "Arbitrary distortion may misalign clicks",
                )
            }.into(),
            enabled: false,
            checked: None,
        },
    ]);
    let mut settings = vec![
        group(
            text("Форма экрана", "Screen shape"),
            choices(
                &[
                    ("flat", text("Плоский", "Flat")),
                    ("rounded", text("Скруглённый CRT", "Rounded CRT")),
                    ("convex", text("Выпуклый CRT", "Curved CRT")),
                ],
                Action::Shape,
                c["screen"]["shape"].as_str().unwrap(),
            ),
        ),
        group(text("Формат 4:3", "4:3 format"), format_entries),
        group(
            text("Искажения изображения", "Image distortion"),
            distortion_entries,
        ),
        group(
            text("Масштаб", "Scaling"),
            choices(
                &[
                    ("fit", text("Вписать целиком", "Fit entire image")),
                    ("crop", text("Заполнить с обрезкой", "Fill and crop")),
                    ("stretch", text("Растянуть", "Stretch")),
                ],
                Action::Scale,
                c["aspect"]["scale"].as_str().unwrap(),
            ),
        ),
        group(
            text("Пропорции старых игр", "Legacy game aspect ratio"),
            dar_entries,
        ),
        group(
            text("Обработка", "Processing"),
            choices(
                &[
                    ("full-direct", text("В игре", "In-game")),
                    ("full-auto", text("Захват окна Windows", "Windows capture")),
                    (
                        "full-gpu",
                        text("Захват окна · GPU", "Window capture · GPU"),
                    ),
                    (
                        "full-compatibility",
                        text("Захват окна · CPU", "Window capture · CPU"),
                    ),
                    (
                        "overlay",
                        text(
                            "Лёгкий режим · без цветовых шейдеров",
                            "Lightweight · no color shaders",
                        ),
                    ),
                ],
                Action::Backend,
                &backend,
            ),
        ),
        group(text("Горячие клавиши", "Hotkeys"), hotkeys),
    ];
    if direct {
        let current = match c["aspect"]["scale"].as_str() {
            Some("fit") if dar == 0. => "native",
            Some("fit") if dar == 4. / 3. => "fit43",
            Some("crop") if dar == 4. / 3. => "crop43",
            _ => "custom",
        };
        settings.push(group(
            text("Кадр", "Framing"),
            choices(
                &[
                    ("native", text("Исходный", "Original")),
                    ("fit43", text("Вписать 4:3", "Fit 4:3")),
                    ("crop43", text("4:3 с обрезкой", "Crop 4:3")),
                ],
                Action::Framing,
                current,
            ),
        ));
    }
    let phase = snapshot["runtime"]["phase"].as_str().unwrap();
    let status = match phase {
        "active"
            if snapshot["runtime"]["effect_active"] == true
                && snapshot["runtime"]["surface_visible"] == true =>
        {
            match snapshot["runtime"]["backend"].as_str().unwrap() {
                "d3d9" => text("Работает · Direct3D 9", "Active · Direct3D 9"),
                "d3d9-fullscreen" => text(
                    "Работает · D3D9, полноэкранный режим",
                    "Active · D3D9 fullscreen",
                ),
                "d3d11" => text("Работает · Direct3D 11", "Active · Direct3D 11"),
                "d3d12" => text("Работает · Direct3D 12", "Active · Direct3D 12"),
                "d3d12-fullscreen" => text(
                    "Работает · D3D12, полноэкранный режим",
                    "Active · D3D12 fullscreen",
                ),
                "vulkan" => text("Работает · Vulkan", "Active · Vulkan"),
                "opengl" => text("Работает · OpenGL", "Active · OpenGL"),
                "d3d11-fullscreen" => text(
                    "Работает · D3D11, полноэкранный режим",
                    "Active · D3D11 fullscreen",
                ),
                "full-gpu" => text("Захват окна · GPU", "Window capture · GPU"),
                "full-compatibility" => text("Захват окна · CPU", "Window capture · CPU"),
                "lightweight" => text("Работает · лёгкий режим", "Active · Lightweight"),
                _ => text("Ожидает изображения", "Waiting for image"),
            }
        }
        "active" => text("Ожидает изображения", "Waiting for image"),
        "disabled" => text("Эффект выключен", "Effect off"),
        "bypass" => text(
            "Исходное изображение · интенсивность 0%",
            "Original image · intensity 0%",
        ),
        "starting" => text("Подготовка", "Starting"),
        "ready" => text("Готов", "Ready"),
        "paused-settings" => text("Пауза · вернитесь в игру", "Paused · return to the game"),
        "paused-stale" => text("Захват приостановлен", "Capture paused"),
        "waiting-source" if c["capture"]["transfer"] == "direct" => {
            text("Ждём совместимую игру", "Waiting for a compatible game")
        }
        "waiting-source" if c["auto_window"] == true => {
            text("Жду активное окно", "Waiting for an active window")
        }
        "waiting-source" => text("Ожидает окно игры", "Waiting for game window"),
        "paused-focus" => text("Вернитесь в игру", "Return to the game"),
        "paused-moving" => text("Пауза при движении", "Paused while moving"),
        "paused-offscreen" => text("Верните окно на экран", "Move the window fully on screen"),
        "waiting-frame" => text("Ожидает свежий кадр", "Waiting for a fresh frame"),
        "source-closed" => text("Окно игры закрыто", "Game window closed"),
        "error" => text("Ошибка", "Error"),
        "recovery-error" => text("Нужно восстановление", "Restoration required"),
        _ => unreachable!(),
    };
    let mut status = status.to_owned();
    if snapshot["runtime"]["format_active"] == true {
        status.push_str(text(" · формат 4:3 работает", " · 4:3 format active"));
    } else if c["aspect"]["enabled"] == true {
        status.push_str(text(
            " · формат 4:3 ожидает применения",
            " · 4:3 format pending",
        ));
    }
    if state.recovery && phase != "recovery-error" {
        status.push_str(text(" · нужно восстановление", " · restoration required"));
    }
    if snapshot["runtime"]["unsaved"] == true {
        status.push_str(text(" · настройки не сохранены", " · settings not saved"));
    }
    if state.confirmation {
        status.push_str(text(" · подтвердите видеорежим", " · confirm display mode"));
    }
    Ok(MenuModel {
        emergency_sequence: state.sequence,
        status,
        testcard_label: if direct {
            text("Тестовая сцена · без эффекта", "Test scene · no effect")
        } else {
            text("Тестовая сцена", "Test scene")
        }
        .into(),
        wants_off: state.should_stop,
        fullscreen: state.fullscreen_supported.then(|| {
            make(
                Action::Fullscreen(!state.fullscreen_owned),
                if state.fullscreen_owned {
                    text("Вернуть окно", "Restore window")
                } else {
                    text("На весь экран", "Go fullscreen")
                },
                Some(state.fullscreen_active),
            )
        }),
        power: make(
            Action::Power,
            if phase == "waiting-source"
                && c["auto_window"] == true
                && !state.fullscreen_owned
                && !state.recovery
                && !state.confirmation
            {
                text("Пауза", "Pause")
            } else if state.should_stop {
                text("Выключить", "Turn off")
            } else {
                text("Включить", "Turn on")
            },
            None,
        ),
        automatic: make(
            Action::Follow,
            text("Активное окно", "Active window"),
            Some(c["auto_window"] == true),
        ),
        sources: source_entries,
        effects,
        settings,
        confirmation_pending: state.confirmation,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    fn fixture() -> (Value, Value, Value) {
        let source = json!({"id":"window:0x1234:7:99","hwnd":"0x1234","pid":7,"process_created":"99","title":"Game"});
        let effects = json!({"intensity":0.3,"noise_seed":17,"freeze_noise":true,"crt":{"scanlines":0.12,"mask":0.04,"bloom":0.06,"softness":0.08,"vignette":0.10,"curvature":0.0},"vhs":{"chroma_bleed":0.0,"noise":0.0,"jitter":0.0,"tracking":0.0}});
        let config = json!({"version":1,"mode":"overlay","enabled":false,"capture":{"transfer":"gpu","allow_window_capture":false},"target":{"kind":"window","monitor":0,"window_title":"Game"},"preset":"Subtle CRT","shader":{"id":"","params":[0,0,0,0,0,0,0,0]},"effects":effects,"screen":{"shape":"rounded","corner_radius":0.077,"curvature":0.18,"glass":0.21},"aspect":{"enabled":false,"method":"mask","scale":"fit","source_dar":0},"input_mode":"mouse-exact","hotkeys":{"toggle":"Ctrl+F8","emergency":"Ctrl+F10"}});
        let mut tape = effects.clone();
        tape["vhs"]["noise"] = json!(0.62);
        let snapshot = json!({"config":config,"source":source,"emergency_sequence":12,"confirmation_deadline":null,"presets":[{"name":"Subtle CRT","effects":effects},{"name":"VHS Tape","effects":tape},{"name":"Custom","effects":effects}],"runtime":{"phase":"disabled","backend":"","enabled":false,"effect_active":false,"surface_visible":false,"format_active":false,"recovery_pending":false,"unsaved":false,"gpu":{"state":"unavailable"},"compatibility":{"state":"unknown"}}});
        let sources = json!({"windows":[source],"monitors":[{"index":0}]});
        (snapshot, sources, json!({"items":[]}))
    }
    fn pack(id: char, name: &str, coordinates: &str) -> Value {
        json!({"id":id.to_string().repeat(64),"version":1,"name":name,"coordinates":coordinates,"parameters":[{"default":0.65}]})
    }
    fn direct_fixture() -> (Value, Value, Value) {
        let (mut s, sources, shaders) = fixture();
        s["config"]["mode"] = json!("full");
        s["config"]["auto_window"] = json!(true);
        s["config"]["capture"] = json!({"transfer":"direct","allow_window_capture":false});
        s["config"]["screen"]["shape"] = json!("flat");
        s["config"]["effects"]["intensity"] = json!(1);
        s["config"]["effects"]["noise_seed"] = json!(1);
        s["config"]["effects"]["freeze_noise"] = json!(false);
        s["presets"][0]["effects"] = s["config"]["effects"].clone();
        s["presets"][1]["effects"]["intensity"] = json!(1);
        s["presets"][1]["effects"]["freeze_noise"] = json!(false);
        s["presets"][1]["effects"]["noise_seed"] = json!(1);
        (s, sources, shaders)
    }

    #[test]
    fn only_explicit_windows_backend_choices_grant_capture_and_leaving_revokes_it() {
        let (mut s, sources, shaders) = direct_fixture();
        s["runtime"]["gpu"]["state"] = json!("available");
        let model = build(&s, &sources, &shaders).unwrap();
        let mut granted = Vec::new();
        for entry in all_entries(&model).into_iter().chain([&model.automatic]) {
            if !entry.enabled {
                continue;
            }
            let action = parse_action(&entry.id).unwrap();
            let m = plan(&action, &s, &sources, &shaders).unwrap();
            let cfg = &m.payload["config"];
            if window_capture(cfg) {
                granted.push(entry.id.as_str());
                assert_eq!(cfg["capture"]["allow_window_capture"], true);
                assert!(check_vulkan(cfg).is_err());
                let mut live = s.clone();
                live["config"] = cfg.clone();
                for back in ["overlay", "full-direct"] {
                    let reset =
                        plan(&Action::Backend(back.into()), &live, &sources, &shaders).unwrap();
                    assert_eq!(
                        reset.payload["config"]["capture"]["allow_window_capture"],
                        false
                    );
                    assert!(!window_capture(&reset.payload["config"]));
                }
            } else {
                assert_ne!(cfg["capture"]["allow_window_capture"], true, "{}", entry.id);
            }
        }
        assert_eq!(
            granted,
            [
                "model:backend:full-auto",
                "model:backend:full-gpu",
                "model:backend:full-compatibility"
            ]
        );
    }

    #[test]
    fn waiting_direct_is_cancellable_and_can_change_transfer_without_a_source() {
        let (mut s, sources, shaders) = direct_fixture();
        s["source"] = Value::Null;
        s["config"]["target"]["window_title"] = json!("");
        s["runtime"]["phase"] = json!("waiting-source");
        let model = build(&s, &sources, &shaders).unwrap();
        assert_eq!(
            model.status,
            text("Ждём совместимую игру", "Waiting for a compatible game")
        );
        assert!(model.wants_off && model.power.enabled);
        assert_eq!(model.power.label, text("Пауза", "Pause"));
        let checked: Vec<_> = all_entries(&model)
            .into_iter()
            .filter(|e| e.id.starts_with("model:backend:") && e.checked == Some(true))
            .collect();
        assert_eq!(checked.len(), 1);
        assert_eq!(checked[0].id, "model:backend:full-direct");
        assert_eq!(checked[0].label, text("В игре", "In-game"));
        assert_eq!(
            plan(&Action::Power, &s, &sources, &shaders).unwrap().kind,
            "emergency"
        );
        let capture = plan(&Action::Backend("full-auto".into()), &s, &sources, &shaders).unwrap();
        assert!(window_capture(&capture.payload["config"]));
        assert!(capture.payload.get("source").is_none());
        s["runtime"]["phase"] = json!("disabled");
        assert_eq!(
            plan(&Action::Power, &s, &sources, &shaders).unwrap().kind,
            "resume_auto"
        );
        s["config"]["capture"]["transfer"] = json!("auto");
        assert!(plan(&Action::Power, &s, &sources, &shaders).is_err());
        s["config"]["capture"] = json!({"transfer":"direct","allow_window_capture":true});
        assert!(build(&s, &sources, &shaders).is_err());
        assert_eq!(
            plan(&Action::Off, &s, &sources, &shaders).unwrap().kind,
            "emergency"
        );
    }

    #[test]
    fn direct_framing_applies_as_one_change_even_while_waiting_for_a_game() {
        let (mut s, mut sources, shaders) = direct_fixture();
        s["source"] = Value::Null;
        s["config"]["target"]["window_title"] = json!("");
        s["runtime"]["phase"] = json!("waiting-source");
        sources["windows"] = json!([]);
        for input in ["mouse-exact", "keyboard-gamepad"] {
            for (frame, scale, dar) in [
                ("native", "fit", 0.),
                ("fit43", "fit", 4. / 3.),
                ("crop43", "crop", 4. / 3.),
            ] {
                let mut live = s.clone();
                live["config"]["input_mode"] = json!(input);
                let action = Action::Framing(frame.into());
                assert_eq!(parse_action(&action.id()), Some(action.clone()));
                let next = plan(&action, &live, &sources, &shaders).unwrap();
                assert_eq!(next.kind, "apply");
                assert_eq!(next.payload["expected_config"], live["config"]);
                assert_eq!(next.payload["expected_emergency_sequence"], 12);
                for key in ["source", "reapply_window_format", "fullscreen_window"] {
                    assert!(next.payload.get(key).is_none());
                }
                let c = &next.payload["config"];
                assert!(check_vulkan(c).is_ok());
                let wire: Value = serde_json::from_str(&c.to_string()).unwrap();
                assert!(check_vulkan(&wire).is_ok());
                assert_eq!(wire["aspect"], c["aspect"]);
                assert_eq!(
                    c["input_mode"],
                    if frame == "native" {
                        input
                    } else {
                        "keyboard-gamepad"
                    }
                );
                assert_eq!(c["aspect"]["scale"], scale);
                assert_eq!(c["aspect"]["source_dar"].as_f64(), Some(dar));
                assert_eq!(c["aspect"]["enabled"], false);
                for key in [
                    "capture",
                    "target",
                    "auto_window",
                    "screen",
                    "enabled",
                    "effects",
                ] {
                    assert_eq!(c[key], live["config"][key]);
                }
                live["config"] = c.clone();
                let repeat = plan(&action, &live, &sources, &shaders).unwrap();
                assert_eq!(repeat.payload["config"], *c);
                let original =
                    plan(&Action::Framing("native".into()), &live, &sources, &shaders).unwrap();
                assert_eq!(original.payload["config"]["input_mode"], c["input_mode"]);
                assert_eq!(original.payload["config"]["aspect"], s["config"]["aspect"]);
            }
        }
    }

    #[test]
    fn direct_shape_scale_and_aspect_obey_input_mode_and_never_switch_backend() {
        let (mut s, sources, shaders) = direct_fixture();
        for enabled in [false, true] {
            s["config"]["enabled"] = json!(enabled);
            for input in ["mouse-exact", "keyboard-gamepad"] {
                s["config"]["input_mode"] = json!(input);
                for shape in ["flat", "rounded", "convex"] {
                    let mut live = s.clone();
                    live["config"]["screen"]["curvature"] = json!(0.7);
                    live["config"] = plan(&Action::Shape(shape.into()), &live, &sources, &shaders)
                        .unwrap()
                        .payload["config"]
                        .clone();
                    assert_eq!(live["config"]["screen"]["shape"], shape);
                    assert_eq!(live["config"]["auto_window"], true);
                    assert_eq!(live["config"]["input_mode"], input);
                    assert!(check_vulkan(&live["config"]).is_ok());
                    for scale in ["fit", "crop", "stretch"] {
                        for dar in ["auto", "4:3"] {
                            let mut candidate = live.clone();
                            let allowed =
                                input != "mouse-exact" || (scale == "fit" && dar == "auto");
                            let result = [Action::Scale(scale.into()), Action::Dar(dar.into())]
                                .into_iter()
                                .try_for_each(|action| {
                                    candidate["config"] =
                                        plan(&action, &candidate, &sources, &shaders)?.payload
                                            ["config"]
                                            .clone();
                                    Ok::<_, String>(())
                                });
                            assert_eq!(result.is_ok(), allowed, "{input} {shape} {scale} {dar}");
                            if !allowed {
                                continue;
                            }
                            let c = &candidate["config"];
                            assert!(check_vulkan(c).is_ok());
                            assert_eq!(c["capture"], s["config"]["capture"]);
                            assert_eq!(c["screen"], live["config"]["screen"]);
                            assert_eq!(c["enabled"], enabled);
                            assert_eq!(c["input_mode"], input);
                            let model = build(&candidate, &sources, &shaders).unwrap();
                            let checked = all_entries(&model)
                                .into_iter()
                                .filter(|e| {
                                    e.id.starts_with("model:framing:") && e.checked == Some(true)
                                })
                                .map(|e| e.id.as_str())
                                .collect::<Vec<_>>();
                            match (scale, dar) {
                                ("fit", "auto") => assert_eq!(checked, ["model:framing:native"]),
                                ("fit", "4:3") => assert_eq!(checked, ["model:framing:fit43"]),
                                ("crop", "4:3") => assert_eq!(checked, ["model:framing:crop43"]),
                                _ => assert!(checked.is_empty()),
                            }
                        }
                    }
                }
            }
        }
    }

    #[test]
    fn convex_capture_requires_pinning_a_window_and_keeps_screen_and_framing() {
        let (mut s, sources, shaders) = direct_fixture();
        s["runtime"]["gpu"]["state"] = json!("available");
        for action in [
            Action::Shape("convex".into()),
            Action::Framing("crop43".into()),
            Action::Follow,
        ] {
            s["config"] = plan(&action, &s, &sources, &shaders).unwrap().payload["config"].clone();
        }
        assert_eq!(s["config"]["screen"]["shape"], "convex");
        assert_eq!(s["config"]["auto_window"], true);
        for backend in ["full-auto", "full-gpu", "full-compatibility"] {
            let action = Action::Backend(backend.into());
            assert!(plan(&action, &s, &sources, &shaders).is_err());
            let mut pinned = s.clone();
            let choose = Action::Source(source_key(&s["source"]).unwrap());
            pinned["config"] =
                plan(&choose, &s, &sources, &shaders).unwrap().payload["config"].clone();
            pinned["config"] =
                plan(&action, &pinned, &sources, &shaders).unwrap().payload["config"].clone();
            assert!(window_capture(&pinned["config"]));
            for key in ["screen", "aspect", "input_mode"] {
                assert_eq!(pinned["config"][key], s["config"][key]);
            }
            assert!(plan(&Action::Follow, &pinned, &sources, &shaders).is_err());
            for frame in ["native", "fit43", "crop43"] {
                assert!(plan(&Action::Framing(frame.into()), &pinned, &sources, &shaders).is_err());
            }
            let model = build(&pinned, &sources, &shaders).unwrap();
            assert!(!all_entries(&model)
                .iter()
                .any(|e| e.id.starts_with("model:framing:")));
            let back = plan(
                &Action::Backend("full-direct".into()),
                &pinned,
                &sources,
                &shaders,
            )
            .unwrap();
            assert_eq!(back.payload["config"]["screen"], s["config"]["screen"]);
            assert_eq!(back.payload["config"]["aspect"], s["config"]["aspect"]);
            assert!(!window_capture(&back.payload["config"]));
        }
    }

    #[test]
    fn pause_and_test_scene_labels_follow_the_selected_mode_in_both_languages() {
        use crate::i18n::{with_language, Language};
        for language in [Language::Ru, Language::En] {
            with_language(language, || {
                let (mut s, sources, shaders) = direct_fixture();
                s["runtime"]["phase"] = json!("waiting-source");
                s["source"] = Value::Null;
                for backend in ["full-direct", "full-auto", "full-compatibility", "overlay"] {
                    s["config"] = plan(&Action::Backend(backend.into()), &s, &sources, &shaders)
                        .unwrap()
                        .payload["config"]
                        .clone();
                    let model = build(&s, &sources, &shaders).unwrap();
                    assert!(model.wants_off && model.power.enabled);
                    assert_eq!(model.power.label, text("Пауза", "Pause"));
                    assert_eq!(
                        model.testcard_label,
                        if backend == "full-direct" {
                            text("Тестовая сцена · без эффекта", "Test scene · no effect")
                        } else {
                            text("Тестовая сцена", "Test scene")
                        }
                    );
                }
            });
        }
    }

    #[test]
    fn direct_never_switches_for_an_unsupported_action() {
        let (mut s, sources, _) = direct_fixture();
        let shaders = json!({"items":[pack('b', "Color", "preserve")]});
        assert!(check_vulkan(&s["config"]).is_ok());
        s["config"]["input_mode"] = json!("keyboard-gamepad");
        for enabled in [false, true] {
            s["config"]["enabled"] = json!(enabled);
            for rejected in [
                Action::Preset("Custom".into()),
                Action::Shader("b".repeat(64)),
                Action::Format("window".into()),
                Action::Format("mask".into()),
                Action::Format("system".into()),
            ] {
                assert_eq!(
                    plan(&rejected, &s, &sources, &shaders).unwrap_err(),
                    capture_hint()
                );
            }
            let preset = plan(&Action::Preset("VHS Tape".into()), &s, &sources, &shaders).unwrap();
            assert_eq!(
                preset.payload["config"]["effects"],
                s["presets"][1]["effects"]
            );
            assert_eq!(preset.payload["config"]["capture"], s["config"]["capture"]);
            let rounded = plan(&Action::Shape("rounded".into()), &s, &sources, &shaders).unwrap();
            assert_eq!(rounded.payload["config"]["screen"]["corner_radius"], 0.04);
            assert_eq!(rounded.payload["config"]["screen"]["glass"], 0.15);
        }
        s["config"]["auto_window"] = json!(false);
        assert!(check_vulkan(&s["config"]).is_err());
        s["config"]["auto_window"] = json!(true);
        s["config"]["screen"]["shape"] = json!("convex");
        assert!(check_vulkan(&s["config"]).is_err());
        let valid = plan(&Action::Shape("convex".into()), &s, &sources, &shaders)
            .unwrap()
            .payload["config"]
            .clone();
        assert!(check_vulkan(&valid).is_ok());
        for (field, invalid) in [
            ("/aspect/scale", json!("unknown")),
            ("/aspect/source_dar", json!(1.6)),
            ("/aspect/enabled", json!(true)),
            ("/screen/shape", json!("unknown")),
            ("/screen/curvature", json!(0.7)),
            ("/screen/glass", json!(0.05)),
            ("/screen/corner_radius", json!(0.2)),
        ] {
            let mut cfg = valid.clone();
            *cfg.pointer_mut(field).unwrap() = invalid;
            assert!(check_vulkan(&cfg).is_err(), "{field}");
        }
    }

    #[test]
    fn encoded_ids_round_trip_without_titles_becoming_commands() {
        for name in [
            "Game",
            "A&B\tQuit\n",
            "🌈: model:off",
            "русское окно",
            "model:power",
        ] {
            let a = Action::Source(name.into());
            assert_eq!(parse_action(&a.id()), Some(a));
            let p = Action::Preset(name.into());
            assert_eq!(parse_action(&p.id()), Some(p));
        }
        for id in [
            "model:source:ff",
            "model:source:1",
            "model:source:AA",
            "model:source:",
            "model:monitor:01",
            "model:monitor:4294967296",
            "model:shader:abc",
            "model:format:delete",
            "model:framing:crop",
            "model:framing:4:3",
            "power",
            "model:power:extra",
        ] {
            assert!(parse_action(id).is_none(), "{id}");
        }
        assert_eq!(
            menu_label("A&B\tFake shortcut\n\u{0}End"),
            "A&&B Fake shortcut  End"
        );
    }
    #[test]
    fn following_can_stop_resume_and_pin_the_current_window() {
        let (mut s, windows, shaders) = fixture();
        s["config"]["auto_window"] = json!(true);
        let menu = build(&s, &windows, &shaders).unwrap();
        assert_eq!(parse_action(&menu.automatic.id), Some(Action::Follow));
        assert_eq!(menu.automatic.checked, Some(true));
        let pin = parse_action(&menu.sources[0].id).unwrap();
        let mutation = plan(&pin, &s, &windows, &shaders).unwrap();
        assert_eq!(mutation.payload["config"]["auto_window"], false);
        assert_eq!(mutation.payload["source"], s["source"]);
        s["config"]["target"]["window_title"] = json!("");
        s["source"] = Value::Null;
        s["runtime"]["phase"] = json!("waiting-source");
        let menu = build(&s, &windows, &shaders).unwrap();
        assert!(menu.wants_off && menu.power.enabled);
        let stop = plan(&Action::Power, &s, &windows, &shaders).unwrap();
        assert_eq!(stop.kind, "emergency");
        assert_eq!(stop.payload, json!({"session_only":true}));
        s["runtime"]["phase"] = json!("disabled");
        let menu = build(&s, &windows, &shaders).unwrap();
        assert!(menu.power.enabled && !menu.wants_off);
        let resume = plan(&Action::Power, &s, &windows, &shaders).unwrap();
        assert_eq!(resume.kind, "resume_auto");
        assert_eq!(resume.payload, json!({"expected_emergency_sequence":12}));
    }

    #[test]
    fn preset_changes_only_signal_and_never_promotes_to_capture() {
        let (s, windows, shaders) = fixture();
        let before = s.clone();
        let m = plan(&Action::Preset("VHS Tape".into()), &s, &windows, &shaders).unwrap();
        assert_eq!(m.kind, "apply");
        assert_eq!(m.payload["expected_config"], s["config"]);
        assert_eq!(m.payload["expected_emergency_sequence"], 12);
        assert_eq!(m.payload["source"], s["source"]);
        let c = &m.payload["config"];
        for key in [
            "enabled",
            "target",
            "screen",
            "aspect",
            "input_mode",
            "hotkeys",
        ] {
            assert_eq!(c[key], s["config"][key], "unexpected changed {key}");
        }
        assert_eq!(c["mode"], "overlay");
        assert_eq!(c["capture"], s["config"]["capture"]);
        assert_eq!(c["effects"]["intensity"], 1);
        assert_eq!(c["effects"]["noise_seed"], 17);
        assert_eq!(c["effects"]["freeze_noise"], true);
        assert_eq!(s, before, "planning must not mutate the supplied snapshot");
    }
    #[test]
    fn source_selection_uses_identity_and_keeps_existing_preferences() {
        let (s, mut windows, shaders) = fixture();
        let other = json!({"id":"different","hwnd":"0xabcd","pid":8,"process_created":"100","title":"Game"});
        windows["windows"]
            .as_array_mut()
            .unwrap()
            .insert(0, other.clone());
        let menu = build(&s, &windows, &shaders).unwrap();
        assert_ne!(menu.sources[0].id, menu.sources[1].id);
        assert!(menu.sources[0].label.contains("PID 8"));
        assert_eq!(menu.sources[1].checked, Some(true));
        let action = parse_action(&menu.sources[0].id).unwrap();
        windows["windows"].as_array_mut().unwrap().reverse();
        let m = plan(&action, &s, &windows, &shaders).unwrap();
        assert_eq!(m.payload["source"], other);
        for key in [
            "enabled", "mode", "capture", "screen", "aspect", "effects", "hotkeys",
        ] {
            assert_eq!(m.payload["config"][key], s["config"][key]);
        }
        windows["windows"][1]["process_created"] = json!("101");
        assert!(plan(&action, &s, &windows, &shaders).is_err());
    }
    #[test]
    fn fullscreen_uses_exact_live_window_without_overwriting_preferences() {
        let (mut s, mut windows, shaders) = fixture();
        let enter = Action::Fullscreen(true);
        let restore = Action::Fullscreen(false);
        assert!(build(&s, &windows, &shaders).unwrap().fullscreen.is_none());
        assert!(plan(&enter, &s, &windows, &shaders).is_err());
        s["runtime"]["fullscreen_active"] = json!(false);
        assert!(build(&s, &windows, &shaders).is_err());
        s["runtime"]["fullscreen_owned"] = json!(false);
        windows["windows"][0]["title"] = json!("Next level");
        let before = s["config"].clone();
        let menu = build(&s, &windows, &shaders).unwrap();
        let entry = menu.fullscreen.unwrap();
        assert!(entry.enabled);
        assert_eq!(parse_action(&entry.id), Some(enter.clone()));
        assert!(plan(&restore, &s, &windows, &shaders).is_err());
        let mut payload = plan(&enter, &s, &windows, &shaders).unwrap().payload;
        assert_eq!(
            payload,
            json!({"config":before,"expected_config":before,"source":windows["windows"][0],
            "expected_emergency_sequence":12,"fullscreen_window":true})
        );
        s["runtime"]["fullscreen_active"] = json!(true);
        // A game that was already fullscreen belongs to the game.
        assert!(
            !build(&s, &windows, &shaders)
                .unwrap()
                .fullscreen
                .unwrap()
                .enabled
        );
        assert!(plan(&enter, &s, &windows, &shaders).is_err());
        assert!(plan(&restore, &s, &windows, &shaders).is_err());
        s["runtime"]["fullscreen_owned"] = json!(true);
        payload["fullscreen_window"] = json!(false);
        for active in [true, false] {
            s["runtime"]["fullscreen_active"] = json!(active);
            let menu = build(&s, &windows, &shaders).unwrap();
            let entry = menu.fullscreen.unwrap();
            assert!(entry.enabled);
            assert_eq!(entry.checked, Some(active));
            assert_eq!(parse_action(&entry.id), Some(restore.clone()));
            assert!(!menu.wants_off);
            assert!(plan(&enter, &s, &windows, &shaders).is_err());
            assert_eq!(
                plan(&restore, &s, &windows, &shaders).unwrap().payload,
                payload
            );
            assert_eq!(
                plan(&Action::Power, &s, &windows, &shaders)
                    .unwrap()
                    .payload["config"]["enabled"],
                true
            );
            for format in ["window", "mask", "system"] {
                assert!(plan(&Action::Format(format.into()), &s, &windows, &shaders).is_err());
            }
        }
        assert_eq!(before, s["config"]);
        s["config"]["enabled"] = json!(true);
        assert_eq!(
            plan(&Action::Power, &s, &windows, &shaders).unwrap().kind,
            "emergency"
        );
        s["config"]["enabled"] = json!(false);
        windows["windows"][0]["process_created"] = json!("101");
        assert!(plan(&restore, &s, &windows, &shaders).is_err());
        assert_eq!(
            plan(&Action::Power, &s, &windows, &shaders).unwrap().kind,
            "emergency"
        );
    }

    #[test]
    fn fullscreen_disables_a_window_without_verified_process_identity() {
        for field in ["process_created", "id"] {
            let (mut s, mut windows, shaders) = fixture();
            s["runtime"]["fullscreen_active"] = json!(false);
            s["runtime"]["fullscreen_owned"] = json!(false);
            windows["windows"][0][field] = json!("");
            s["source"] = windows["windows"][0].clone();
            assert!(
                plan(&Action::Fullscreen(true), &s, &windows, &shaders).is_err(),
                "{field}"
            );
            assert!(
                !build(&s, &windows, &shaders)
                    .unwrap()
                    .fullscreen
                    .unwrap()
                    .enabled
            );
        }
    }
    #[test]
    fn fullscreen_cannot_overwrite_a_format_or_pending_change() {
        let (mut s, windows, shaders) = fixture();
        s["runtime"]["fullscreen_owned"] = json!(false);
        s["runtime"]["fullscreen_active"] = json!(false);
        for (path, value) in [
            ("/runtime/format_active", json!(true)),
            ("/config/aspect/enabled", json!(true)),
            ("/runtime/recovery_pending", json!(true)),
            ("/confirmation_deadline", json!("2026-10-11T00:00:15Z")),
            ("/source", Value::Null),
        ] {
            let mut unstable = s.clone();
            *unstable.pointer_mut(path).unwrap() = value;
            assert!(
                plan(&Action::Fullscreen(true), &unstable, &windows, &shaders).is_err(),
                "{path}"
            );
        }
    }

    #[test]
    fn power_preserves_confirmed_window_and_system_formats_until_explicit_off() {
        for method in ["window", "system"] {
            let (mut s, sources, shaders) = fixture();
            s["config"]["capture"] = json!({"transfer":"auto","allow_window_capture":true});
            s["config"]["aspect"]["enabled"] = json!(true);
            s["config"]["aspect"]["method"] = json!(method);
            s["runtime"]["format_active"] = json!(true);
            s["runtime"]["phase"] = json!("paused-settings");
            let menu = build(&s, &sources, &shaders).unwrap();
            assert!(!menu.wants_off, "{method}");
            assert!(menu.power.enabled);
            assert_eq!(menu.power.label, text("Включить", "Turn on"));
            let on = plan(&Action::Power, &s, &sources, &shaders).unwrap();
            assert_eq!(on.kind, "apply");
            assert_eq!(on.payload["config"]["enabled"], true);
            assert_eq!(on.payload["config"]["mode"], "full");
            assert_eq!(on.payload["config"]["aspect"], s["config"]["aspect"]);
            assert_eq!(on.payload["source"], s["source"]);
            assert!(on.payload.get("reapply_window_format").is_none());
            assert_eq!(
                plan(&Action::Off, &s, &sources, &shaders).unwrap().kind,
                "emergency"
            );
            s["config"] = on.payload["config"].clone();
            assert_eq!(
                plan(&Action::Power, &s, &sources, &shaders).unwrap().kind,
                "emergency"
            );
        }
    }

    #[test]
    fn system_resolution_requires_selecting_a_window_even_on_first_launch() {
        let (mut s, sources, shaders) = fixture();
        s["source"] = Value::Null;
        s["config"]["target"] = json!({"kind":"monitor","monitor":0,"window_title":""});
        s["config"]["capture"] = json!({"transfer":"auto","allow_window_capture":true});
        let menu = build(&s, &sources, &shaders).unwrap();
        let checked = menu
            .settings
            .iter()
            .flat_map(|group| &group.entries)
            .find(|e| e.id.starts_with("model:backend:") && e.checked == Some(true))
            .unwrap();
        assert_eq!(checked.id, "model:backend:full-auto");
        assert!(!menu.power.enabled);
        let change = Action::Format("system".into());
        assert!(plan(&change, &s, &sources, &shaders).is_err());
        let select = Action::Source(source_key(&sources["windows"][0]).unwrap());
        let chosen = plan(&select, &s, &sources, &shaders).unwrap().payload;
        s["config"] = chosen["config"].clone();
        s["source"] = chosen["source"].clone();
        assert!(plan(&change, &s, &sources, &shaders).is_ok());
    }

    #[test]
    fn owned_geometry_always_has_an_exit_after_source_loss_or_failure() {
        let (mut base, sources, shaders) = fixture();
        base["config"]["aspect"]["enabled"] = json!(true);
        base["config"]["aspect"]["method"] = json!("system");
        base["runtime"]["format_active"] = json!(true);
        for (field, value) in [
            ("/runtime/phase", json!("error")),
            ("/runtime/recovery_pending", json!(true)),
            ("/runtime/unsaved", json!(true)),
            ("/source", Value::Null),
            ("/source/process_created", json!("101")),
            ("/confirmation_deadline", json!("2026-10-11T00:00:15Z")),
        ] {
            let mut s = base.clone();
            *s.pointer_mut(field).unwrap() = value;
            let menu = build(&s, &sources, &shaders).unwrap();
            assert!(menu.wants_off && menu.power.enabled, "{field}");
            assert_eq!(
                plan(&Action::Power, &s, &sources, &shaders).unwrap().kind,
                "emergency"
            );
        }
    }

    #[test]
    fn owned_geometry_follows_identity_not_captions() {
        for method in ["window", "system"] {
            let (mut s, mut sources, shaders) = fixture();
            s["config"]["aspect"]["enabled"] = json!(true);
            s["config"]["aspect"]["method"] = json!(method);
            s["runtime"]["format_active"] = json!(true);
            let choose = |s: &Value, sources: &Value| {
                let action = Action::Source(source_key(&sources["windows"][0]).unwrap());
                plan(&action, s, sources, &shaders).unwrap().payload
            };
            sources["windows"][0]["title"] = json!("Game — level 2");
            let renamed = choose(&s, &sources);
            assert_eq!(renamed["config"]["aspect"], s["config"]["aspect"]);
            assert!(renamed.get("reapply_window_format").is_none());
            sources["windows"][0] = s["source"].clone();
            sources["windows"][0]["process_created"] = json!("101");
            for old_source in [s["source"].clone(), Value::Null] {
                s["source"] = old_source;
                let changed = choose(&s, &sources);
                assert_eq!(changed["config"]["aspect"]["enabled"], false, "{method}");
                assert_eq!(changed["config"]["aspect"]["method"], method);
                assert_eq!(changed["expected_config"], s["config"]);
                assert_eq!(changed["source"], sources["windows"][0]);
                assert!(changed.get("reapply_window_format").is_none());
            }
        }
    }

    #[test]
    fn convex_before_power_resolves_window_auto_but_respects_explicit_lightweight() {
        let (mut s, sources, shaders) = fixture();
        let action = Action::Shape("convex".into());
        assert!(plan(&action, &s, &sources, &shaders).is_err());
        s["config"]["capture"] = json!({"transfer":"auto","allow_window_capture":true});
        let next = plan(&action, &s, &sources, &shaders).unwrap();
        assert_eq!(next.payload["config"]["mode"], "full");
        assert_eq!(next.payload["config"]["screen"]["shape"], "convex");
        for field in ["enabled", "input_mode", "effects", "target", "capture"] {
            assert_eq!(next.payload["config"][field], s["config"][field]);
        }
        s["runtime"]["compatibility"]["state"] = json!("unavailable");
        assert!(plan(&action, &s, &sources, &shaders).is_err());
    }

    #[test]
    fn stop_restores_for_filter_format_recovery_unsaved_and_confirmation() {
        let (s, windows, shaders) = fixture();
        for pointer in [
            "/config/enabled",
            "/config/aspect/enabled",
            "/runtime/enabled",
            "/runtime/format_active",
            "/runtime/recovery_pending",
            "/runtime/unsaved",
        ] {
            let mut changed = s.clone();
            *changed.pointer_mut(pointer).unwrap() = json!(true);
            let menu = build(&changed, &windows, &shaders).unwrap();
            assert_eq!(menu.power.label, text("Выключить", "Turn off"), "{pointer}");
            assert!(menu.wants_off, "{pointer}");
            assert!(menu.power.enabled);
            let stop = plan(&Action::Power, &changed, &windows, &shaders).unwrap();
            assert_eq!(
                stop,
                Mutation {
                    kind: "emergency",
                    payload: json!({"session_only":true})
                }
            );
        }
        let mut pending = s.clone();
        pending["confirmation_deadline"] = json!("2026-10-07T14:00:00Z");
        assert_eq!(
            plan(&Action::Power, &pending, &windows, &shaders)
                .unwrap()
                .kind,
            "emergency"
        );
        assert!(!build(&pending, &windows, &shaders).unwrap().settings[0].entries[0].enabled);
        assert_eq!(
            plan(&Action::Off, &Value::Null, &Value::Null, &Value::Null)
                .unwrap()
                .kind,
            "emergency"
        );
        let mut off = build(&s, &windows, &shaders).unwrap();
        assert!(!off.wants_off);
        off.power.label = "Turn on".into();
        assert!(!off.wants_off, "dispatch must not parse translated labels");
        let mut on = build(&pending, &windows, &shaders).unwrap();
        on.power.label = "Restore".into();
        assert!(on.wants_off, "dispatch must not parse translated labels");
    }
    #[test]
    fn source_is_never_replaced_by_another_same_title_window() {
        let (mut s, mut windows, shaders) = fixture();
        s["config"]["mode"] = json!("full");
        s["config"]["capture"] = json!({"transfer":"auto","allow_window_capture":true});
        windows["windows"][0]["hwnd"] = json!("0x5678");
        windows["windows"][0]["process_created"] = json!("999");
        let menu = build(&s, &windows, &shaders).unwrap();
        assert_eq!(menu.sources[0].checked, Some(false));
        assert!(!menu.power.enabled);
        assert!(plan(&Action::Power, &s, &windows, &shaders).is_err());
        s["source"] = Value::Null;
        assert!(plan(&Action::Power, &s, &windows, &shaders).is_err());
        let benign = plan(&Action::Hotkeys("compact".into()), &s, &windows, &shaders).unwrap();
        assert!(benign.payload.get("source").is_none());
        assert_eq!(benign.payload["config"]["target"], s["config"]["target"]);
    }
    #[test]
    fn invalid_or_unknown_snapshots_never_enable_menu_mutations() {
        let (s, windows, shaders) = fixture();
        for (pointer, value) in [
            ("/emergency_sequence", Value::Null),
            ("/emergency_sequence", json!(-1)),
            ("/runtime/phase", json!("future-phase")),
            ("/runtime/backend", json!("hardware")),
            ("/runtime/effect_active", Value::Null),
            ("/runtime/surface_visible", json!("true")),
            ("/config/enabled", json!("false")),
            ("/runtime/recovery_pending", Value::Null),
            ("/config/shader/params", json!([])),
            ("/runtime/gpu/state", json!("maybe")),
        ] {
            let mut bad = s.clone();
            *bad.pointer_mut(pointer).unwrap() = value;
            assert!(build(&bad, &windows, &shaders).is_err(), "{pointer}");
            assert!(
                plan(&Action::Power, &bad, &windows, &shaders).is_err(),
                "{pointer}"
            );
        }
    }
    #[test]
    fn custom_shader_names_are_disambiguated_and_reselection_preserves_values() {
        let (mut s, windows, _) = fixture();
        s["config"]["mode"] = json!("full");
        s["config"]["capture"] = json!({"transfer":"auto","allow_window_capture":true});
        let shaders = json!({"items":[pack('a', "Game & glow\tBad", "preserve"),pack('b', "Game & glow\tBad", "preserve")]});
        let menu = build(&s, &windows, &shaders).unwrap();
        let custom: Vec<_> = menu
            .effects
            .iter()
            .filter(|e| e.id.starts_with("model:shader:"))
            .collect();
        assert_eq!(custom.len(), 2);
        assert_ne!(custom[0].id, custom[1].id);
        assert_ne!(custom[0].label, custom[1].label);
        assert!(custom[0].label.contains("&&"));
        let a = Action::Shader("a".repeat(64));
        let m = plan(&a, &s, &windows, &shaders).unwrap();
        assert_eq!(m.payload["config"]["shader"]["params"][0], 0.65);
        s["config"] = m.payload["config"].clone();
        s["config"]["shader"]["params"][0] = json!(0.42);
        assert_eq!(
            plan(&a, &s, &windows, &shaders).unwrap().payload["config"]["shader"]["params"][0],
            0.42
        );
    }
    #[test]
    fn warp_never_silently_changes_input_and_cannot_switch_back_to_exact() {
        let (mut s, windows, _) = fixture();
        s["config"]["mode"] = json!("full");
        s["config"]["capture"] = json!({"transfer":"auto","allow_window_capture":true});
        let shaders = json!({"items":[pack('a', "Warp", "warp")]});
        let a = Action::Shader("a".repeat(64));
        assert!(plan(&a, &s, &windows, &shaders).is_err());
        s["config"]["input_mode"] = json!("keyboard-gamepad");
        let m = plan(&a, &s, &windows, &shaders).unwrap();
        s["config"] = m.payload["config"].clone();
        assert!(plan(
            &Action::InputMode("mouse-exact".into()),
            &s,
            &windows,
            &shaders
        )
        .is_err());
        assert!(plan(&Action::Backend("overlay".into()), &s, &windows, &shaders).is_err());
    }
    #[test]
    fn capability_and_geometry_rejections_precede_apply() {
        let (mut s, windows, shaders) = fixture();
        for action in [
            Action::Backend("full-gpu".into()),
            Action::Shape("convex".into()),
            Action::Scale("crop".into()),
            Action::Scale("stretch".into()),
            Action::Dar("4:3".into()),
        ] {
            assert!(plan(&action, &s, &windows, &shaders).is_err());
        }
        let mut c = plan(&Action::Backend("full-auto".into()), &s, &windows, &shaders)
            .unwrap()
            .payload["config"]
            .clone();
        c["input_mode"] = json!("keyboard-gamepad");
        s["config"] = c;
        assert!(plan(&Action::Shape("convex".into()), &s, &windows, &shaders).is_ok());
        assert!(plan(&Action::Dar("4:3".into()), &s, &windows, &shaders).is_ok());
        assert!(plan(&Action::Scale("crop".into()), &s, &windows, &shaders).is_ok());
    }
    #[test]
    fn unavailable_capture_does_not_block_hotkey_repair_or_preferences() {
        let (mut s, windows, shaders) = fixture();
        s["config"]["mode"] = json!("full");
        s["config"]["capture"]["allow_window_capture"] = json!(true);
        s["config"]["capture"]["transfer"] = json!("gpu");
        s["source"] = Value::Null;
        let empty = json!({"windows":[],"monitors":[]});
        for action in [
            Action::Hotkeys("compact".into()),
            Action::Shape("flat".into()),
            Action::Preset("VHS Tape".into()),
        ] {
            let mutation = plan(&action, &s, &empty, &shaders).unwrap();
            assert_eq!(mutation.payload["config"]["enabled"], false);
            assert_eq!(
                mutation.payload["config"]["capture"],
                s["config"]["capture"]
            );
            assert_eq!(mutation.payload["expected_config"], s["config"]);
        }
        assert!(plan(&Action::Backend("full-gpu".into()), &s, &windows, &shaders).is_err());
        assert!(plan(&Action::Format("mask".into()), &s, &windows, &shaders).is_err());
        assert!(plan(&Action::Power, &s, &windows, &shaders).is_err());
    }
    #[test]
    fn unavailable_gpu_and_closed_window_do_not_lock_backend_and_source_together() {
        let (mut s, mut sources, shaders) = fixture();
        s["config"]["mode"] = json!("full");
        s["config"]["capture"]["allow_window_capture"] = json!(true);
        let choose_auto = Action::Backend("full-auto".into());
        // A different window reused the title. No retargeting until an
        // explicit source action, even if the old descriptor is still cached.
        sources["windows"][0]["hwnd"] = json!("0xabcd");
        let choose_window = Action::Source(source_key(&sources["windows"][0]).unwrap());
        for old_source in [s["source"].clone(), Value::Null] {
            s["source"] = old_source;
            assert!(plan(&choose_window, &s, &sources, &shaders).is_err());
            let menu = build(&s, &sources, &shaders).unwrap();
            let entries = all_entries(&menu);
            assert!(entries
                .iter()
                .any(|e| e.id == choose_auto.id() && e.enabled));
            assert!(!entries
                .iter()
                .any(|e| e.id == "model:backend:full-gpu" && e.enabled));
            let deferred = plan(&choose_auto, &s, &sources, &shaders).unwrap();
            assert!(deferred.payload.get("source").is_none());
            assert_eq!(deferred.payload["config"]["target"], s["config"]["target"]);
            let mut repaired = s.clone();
            repaired["config"] = deferred.payload["config"].clone();
            assert!(plan(&Action::Power, &repaired, &sources, &shaders).is_err());
            let explicit = plan(&choose_window, &repaired, &sources, &shaders).unwrap();
            assert_eq!(explicit.payload["source"], sources["windows"][0]);
            assert_eq!(explicit.payload["config"]["enabled"], false);
        }
        for path in [
            "/config/enabled",
            "/config/aspect/enabled",
            "/runtime/enabled",
            "/runtime/format_active",
        ] {
            let mut active = s.clone();
            *active.pointer_mut(path).unwrap() = json!(true);
            assert!(
                plan(&choose_auto, &active, &sources, &shaders).is_err(),
                "{path}"
            );
        }
    }

    #[test]
    fn every_apply_keeps_cas_and_non_power_actions_do_not_reenable() {
        let (s, windows, shaders) = fixture();
        let menu = build(&s, &windows, &shaders).unwrap();
        let entries = menu
            .sources
            .iter()
            .chain(menu.effects.iter())
            .chain(menu.settings.iter().flat_map(|g| &g.entries));
        for entry in entries.filter(|e| e.enabled) {
            let action = parse_action(&entry.id).unwrap();
            let m = plan(&action, &s, &windows, &shaders).unwrap();
            assert_eq!(m.kind, "apply");
            assert_eq!(
                m.payload["expected_emergency_sequence"],
                s["emergency_sequence"]
            );
            assert_eq!(m.payload["expected_config"], s["config"]);
            assert_eq!(
                m.payload["config"]["enabled"], false,
                "{} must not enable filter",
                entry.id
            );
            if !matches!(action, Action::Hotkeys(_)) {
                assert_eq!(m.payload["config"]["hotkeys"], s["config"]["hotkeys"]);
            }
        }
        let mut after_emergency = s.clone();
        after_emergency["emergency_sequence"] = json!(13);
        let m = plan(
            &Action::Format("mask".into()),
            &after_emergency,
            &windows,
            &shaders,
        )
        .unwrap();
        assert_eq!(m.payload["expected_emergency_sequence"], 13);
        assert_eq!(m.payload["config"]["enabled"], false);
    }

    #[test]
    fn explicit_window_format_reapplies_but_preset_does_not() {
        let (mut s, sources, shaders) = fixture();
        s["config"]["aspect"]["method"] = json!("window");
        s["config"]["aspect"]["enabled"] = json!(true);
        let action = plan(&Action::Format("window".into()), &s, &sources, &shaders).unwrap();
        assert_eq!(action.payload["reapply_window_format"], true);
        let preset = plan(&Action::Preset("VHS Tape".into()), &s, &sources, &shaders).unwrap();
        assert!(preset.payload.get("reapply_window_format").is_none());
        let model = build(&s, &sources, &shaders).unwrap();
        let entry = model
            .settings
            .iter()
            .flat_map(|g| &g.entries)
            .find(|e| e.id == "model:format:window")
            .unwrap();
        assert_eq!(
            entry.checked,
            Some(false),
            "requested format is not applied geometry"
        );
    }

    #[test]
    fn pending_display_can_revert_even_after_source_closes() {
        let (mut s, mut sources, shaders) = fixture();
        s["config"]["enabled"] = json!(true);
        s["config"]["aspect"]["enabled"] = json!(true);
        s["config"]["aspect"]["method"] = json!("system");
        s["confirmation_deadline"] = json!("2026-10-11T00:00:15Z");
        sources["windows"] = json!([]);
        let result = plan(&Action::Format("off".into()), &s, &sources, &shaders).unwrap();
        assert_eq!(result.payload["config"]["aspect"]["enabled"], false);
        assert_eq!(result.payload["config"]["enabled"], true);
        assert!(result.payload.get("source").is_none());
        assert!(plan(&Action::Format("window".into()), &s, &sources, &shaders).is_err());
    }

    #[test]
    fn retired_formats_are_not_choices_but_legacy_profiles_can_be_restored() {
        for (method, label) in [(
            "mask",
            text("Маска 4:3 · из профиля", "4:3 mask · from profile"),
        )] {
            let (mut snapshot, sources, shaders) = fixture();
            let format = |model: MenuModel| {
                model
                    .settings
                    .into_iter()
                    .find(|group| group.label == text("Формат 4:3", "4:3 format"))
                    .unwrap()
            };
            let fresh = format(build(&snapshot, &sources, &shaders).unwrap());
            assert!(fresh.entries.iter().all(|entry| {
                entry.id != Action::Format(method.into()).id()
                    && entry.id != format!("model:format-profile-{method}")
            }));
            snapshot["config"]["aspect"]["enabled"] = json!(true);
            snapshot["config"]["aspect"]["method"] = json!(method);
            let before = snapshot.clone();
            let legacy = format(build(&snapshot, &sources, &shaders).unwrap());
            let selected: Vec<_> = legacy
                .entries
                .iter()
                .filter(|entry| entry.checked == Some(true))
                .collect();
            assert_eq!(selected.len(), 1);
            assert_eq!(selected[0].label, label);
            assert!(!selected[0].enabled);
            assert!(parse_action(&selected[0].id).is_none());
            assert!(legacy
                .entries
                .iter()
                .any(|entry| { entry.id == Action::Format("off".into()).id() && entry.enabled }));
            let off = plan(&Action::Format("off".into()), &snapshot, &sources, &shaders).unwrap();
            assert_eq!(off.payload["config"]["aspect"]["enabled"], false);
            assert_eq!(off.payload["config"]["aspect"]["method"], method);
            assert_eq!(snapshot, before, "viewing a profile must never migrate it");
            // Retiring a menu item must not remove the existing config contract.
            assert_eq!(
                parse_action(&Action::Format(method.into()).id()),
                Some(Action::Format(method.into()))
            );
        }
    }

    #[test]
    fn clearer_geometry_labels_retain_exact_mouse_restrictions() {
        let (mut snapshot, sources, shaders) = fixture();
        let model = build(&snapshot, &sources, &shaders).unwrap();
        assert_eq!(model.settings.len(), 7);
        let entry = |action: Action| {
            model
                .settings
                .iter()
                .flat_map(|group| &group.entries)
                .find(|entry| entry.id == action.id())
                .unwrap()
        };
        assert_eq!(
            entry(Action::InputMode("mouse-exact".into())).label,
            text("Точные клики", "Accurate clicks")
        );
        assert_eq!(
            entry(Action::Scale("fit".into())).label,
            text("Вписать целиком", "Fit entire image")
        );
        assert_eq!(
            entry(Action::Scale("crop".into())).label,
            text("Заполнить с обрезкой", "Fill and crop")
        );
        assert_eq!(
            entry(Action::Dar("auto".into())).label,
            text("Как в окне", "As in the window")
        );
        assert_eq!(
            entry(Action::Format("system".into())).label,
            text("Разрешение Windows…", "Windows resolution…")
        );
        assert!(model
            .settings
            .iter()
            .any(|group| group.label == text("Пропорции старых игр", "Legacy game aspect ratio")));
        assert!(entry(Action::Scale("fit".into())).enabled);
        for action in [
            Action::Scale("crop".into()),
            Action::Scale("stretch".into()),
            Action::Dar("4:3".into()),
            Action::Shape("convex".into()),
        ] {
            assert!(!entry(action.clone()).enabled);
            assert!(plan(&action, &snapshot, &sources, &shaders).is_err());
        }
        snapshot["config"]["mode"] = json!("full");
        snapshot["config"]["capture"] = json!({"transfer":"auto","allow_window_capture":true});
        snapshot["config"]["input_mode"] = json!("keyboard-gamepad");
        let crop = plan(&Action::Scale("crop".into()), &snapshot, &sources, &shaders).unwrap();
        snapshot["config"] = crop.payload["config"].clone();
        assert!(plan(
            &Action::InputMode("mouse-exact".into()),
            &snapshot,
            &sources,
            &shaders
        )
        .is_err());
    }
    #[test]
    fn builtin_convex_allows_mouse_without_changing_input_or_source() {
        let (mut snapshot, sources, shaders) = fixture();
        snapshot["config"]["mode"] = json!("full");
        snapshot["config"]["capture"] = json!({"transfer":"auto","allow_window_capture":true});
        let action = Action::Shape("convex".into());
        let model = build(&snapshot, &sources, &shaders).unwrap();
        let shape = model
            .settings
            .iter()
            .flat_map(|group| &group.entries)
            .find(|entry| entry.id == action.id())
            .unwrap();
        assert!(shape.enabled);
        assert_eq!(shape.label, text("Выпуклый CRT", "Curved CRT"));
        let next = plan(&action, &snapshot, &sources, &shaders).unwrap();
        assert_eq!(next.payload["config"]["screen"]["shape"], "convex");
        for field in ["input_mode", "target", "aspect", "hotkeys", "enabled"] {
            assert_eq!(next.payload["config"][field], snapshot["config"][field]);
        }
    }

    fn all_entries(model: &MenuModel) -> Vec<&Entry> {
        std::iter::once(&model.power)
            .chain(&model.sources)
            .chain(&model.effects)
            .chain(model.settings.iter().flat_map(|group| &group.entries))
            .collect()
    }

    #[test]
    fn whole_menu_translation_preserves_identity_state_external_names_and_profile() {
        use crate::i18n::{with_language, Language};

        let (base, mut sources, _) = fixture();
        let title = "Эффект выключен & Game\tWindow";
        sources["windows"][0]["title"] = json!(title);
        let shaders = json!({"items":[
            pack('a', "Точные клики & Glow", "preserve"),
            pack('b', "Turn off", "warp")
        ]});
        for scenario in 0..4 {
            let mut snapshot = base.clone();
            snapshot["source"]["title"] = json!(title);
            snapshot["config"]["target"]["window_title"] = json!(title);
            if scenario > 0 {
                snapshot["config"]["mode"] = json!("full");
                snapshot["config"]["capture"] =
                    json!({"transfer":"auto","allow_window_capture":true});
                snapshot["config"]["input_mode"] = json!("keyboard-gamepad");
                snapshot["config"]["aspect"]["enabled"] = json!(true);
                snapshot["config"]["aspect"]["source_dar"] = json!(1.25);
                snapshot["runtime"]["phase"] = json!("active");
                snapshot["runtime"]["backend"] = json!("full-compatibility");
                snapshot["runtime"]["effect_active"] = json!(true);
                snapshot["runtime"]["surface_visible"] = json!(true);
                snapshot["runtime"]["format_active"] = json!(scenario == 1);
                snapshot["config"]["preset"] = json!("Custom");
            }
            if scenario == 2 {
                snapshot["config"]["shader"]["id"] = json!("a".repeat(64));
                snapshot["confirmation_deadline"] = json!("2026-10-08T14:00:00Z");
                snapshot["runtime"]["recovery_pending"] = json!(true);
                snapshot["runtime"]["unsaved"] = json!(true);
            }
            if scenario == 3 {
                // An unavailable saved asset is a translated system message,
                // unlike a shader author's unchanged display name.
                snapshot["config"]["shader"]["id"] = json!("c".repeat(64));
                snapshot["config"]["aspect"]["method"] = json!("window");
            }
            let before = (snapshot.clone(), sources.clone(), shaders.clone());
            let ru = with_language(Language::Ru, || {
                build(&snapshot, &sources, &shaders).unwrap()
            });
            let en = with_language(Language::En, || {
                build(&snapshot, &sources, &shaders).unwrap()
            });
            assert_eq!(ru.emergency_sequence, en.emergency_sequence);
            assert_eq!(ru.wants_off, en.wants_off);
            assert_eq!(ru.confirmation_pending, en.confirmation_pending);
            assert_ne!(ru.status, en.status);
            assert_ne!(ru.power.label, en.power.label);
            assert_eq!(ru.settings.len(), en.settings.len());
            for (ru_group, en_group) in ru.settings.iter().zip(&en.settings) {
                assert_ne!(ru_group.label, en_group.label);
                assert_eq!(ru_group.entries.len(), en_group.entries.len());
                assert!(!en_group
                    .label
                    .chars()
                    .any(|c| ('\u{0400}'..='\u{04ff}').contains(&c)));
            }
            assert_eq!(
                ru.sources, en.sources,
                "window titles must not be translated"
            );
            assert_eq!(en.sources[0].label, menu_label(title));
            let ru_entries = all_entries(&ru);
            let en_entries = all_entries(&en);
            assert_eq!(ru_entries.len(), en_entries.len());
            for (r, e) in ru_entries.into_iter().zip(en_entries) {
                assert_eq!((&r.id, r.enabled, r.checked), (&e.id, e.enabled, e.checked));
                let action = parse_action(&e.id);
                let external_name = matches!(
                    action.as_ref(),
                    Some(Action::Source(_) | Action::Shader(_))
                ) || matches!(action.as_ref(), Some(Action::Preset(name)) if name != "Custom");
                let binding = e.id.starts_with("model:hotkeys:") || e.id == "model:hotkeys-current";
                if external_name || binding {
                    assert_eq!(
                        r.label, e.label,
                        "external name or saved binding changed: {}",
                        e.id
                    );
                } else {
                    assert_ne!(
                        r.label, e.label,
                        "system label was not translated: {}",
                        e.id
                    );
                    assert!(
                        !e.label
                            .chars()
                            .any(|c| ('\u{0400}'..='\u{04ff}').contains(&c)),
                        "Russian leaked into English system label: {}",
                        e.label
                    );
                }
                if let Some(action) = action {
                    let ru_plan = with_language(Language::Ru, || {
                        plan(&action, &snapshot, &sources, &shaders)
                    });
                    let en_plan = with_language(Language::En, || {
                        plan(&action, &snapshot, &sources, &shaders)
                    });
                    assert_eq!(ru_plan.is_ok(), en_plan.is_ok());
                    if let (Ok(a), Ok(b)) = (ru_plan, en_plan) {
                        assert_eq!(a, b, "language changed the mutation or CAS: {}", e.id);
                    }
                }
            }
            for id in [
                "model:distortion-help-devices",
                "model:distortion-help-clicks",
            ] {
                let entry = all_entries(&en)
                    .into_iter()
                    .find(|entry| entry.id == id)
                    .unwrap();
                assert!(!entry.enabled);
                assert_eq!(entry.checked, None);
                assert!(parse_action(id).is_none());
            }
            assert_eq!(
                (snapshot, sources.clone(), shaders.clone()),
                before,
                "reading either language must not migrate a profile or rename an asset"
            );
        }
    }

    #[test]
    fn enabled_request_without_source_waits_and_can_be_cancelled() {
        for language in [crate::i18n::Language::Ru, crate::i18n::Language::En] {
            crate::i18n::with_language(language, || {
                let (mut snapshot, mut sources, shaders) = fixture();
                snapshot["config"]["enabled"] = json!(true);
                snapshot["runtime"]["enabled"] = json!(true);
                snapshot["runtime"]["phase"] = json!("waiting-source");
                snapshot["source"] = Value::Null;
                sources["windows"] = json!([]);

                let menu = build(&snapshot, &sources, &shaders).unwrap();
                assert_eq!(
                    menu.status,
                    text("Ожидает окно игры", "Waiting for game window")
                );
                assert!(menu.sources.is_empty());
                assert!(menu.wants_off);
                assert!(menu.power.enabled);
                assert_eq!(menu.power.label, text("Выключить", "Turn off"));

                let power = parse_action(&menu.power.id).unwrap();
                let mutation = plan(&power, &snapshot, &sources, &shaders).unwrap();
                assert_eq!(mutation.kind, "emergency");
                assert_eq!(mutation.payload, json!({"session_only":true}));
                assert_eq!(snapshot["config"]["enabled"], true);
            });
        }
    }

    #[test]
    fn active_label_requires_a_visible_effect_not_just_an_enabled_request() {
        for language in [crate::i18n::Language::Ru, crate::i18n::Language::En] {
            crate::i18n::with_language(language, || {
                let (mut snapshot, sources, shaders) = fixture();
                snapshot["config"]["enabled"] = json!(true);
                snapshot["runtime"]["enabled"] = json!(true);
                snapshot["runtime"]["phase"] = json!("active");
                snapshot["runtime"]["backend"] = json!("full-compatibility");
                for (effect, visible) in [(false, false), (false, true), (true, false)] {
                    snapshot["runtime"]["effect_active"] = json!(effect);
                    snapshot["runtime"]["surface_visible"] = json!(visible);
                    let menu = build(&snapshot, &sources, &shaders).unwrap();
                    assert_eq!(
                        menu.status,
                        text("Ожидает изображения", "Waiting for image")
                    );
                    assert!(menu.wants_off, "Off must still cancel the enabled request");
                }
                snapshot["runtime"]["effect_active"] = json!(true);
                snapshot["runtime"]["surface_visible"] = json!(true);
                assert_eq!(
                    build(&snapshot, &sources, &shaders).unwrap().status,
                    text("Захват окна · CPU", "Window capture · CPU")
                );
                for phase in [
                    "disabled",
                    "bypass",
                    "paused-settings",
                    "paused-focus",
                    "waiting-frame",
                    "error",
                ] {
                    snapshot["runtime"]["phase"] = json!(phase);
                    let menu = build(&snapshot, &sources, &shaders).unwrap();
                    assert!(
                        !menu.status.starts_with(text("Работает", "Active")),
                        "{phase}"
                    );
                    assert!(menu.wants_off, "{phase}");
                }
            });
        }
    }

    #[test]
    fn every_runtime_phase_and_backend_has_english_status() {
        use crate::i18n::{with_language, Language};

        let (base, sources, shaders) = fixture();
        for (phase, backend) in [
            ("active", "vulkan"),
            ("active", "opengl"),
            ("active", "d3d9"),
            ("active", "d3d9-fullscreen"),
            ("active", "d3d11"),
            ("active", "d3d12"),
            ("active", "d3d12-fullscreen"),
            ("active", "d3d11-fullscreen"),
            ("active", "full-gpu"),
            ("active", "full-compatibility"),
            ("active", "lightweight"),
            ("active", ""),
            ("disabled", ""),
            ("bypass", ""),
            ("starting", ""),
            ("ready", ""),
            ("paused-settings", ""),
            ("paused-stale", ""),
            ("waiting-source", ""),
            ("paused-focus", ""),
            ("paused-moving", ""),
            ("paused-offscreen", ""),
            ("waiting-frame", ""),
            ("source-closed", ""),
            ("error", ""),
            ("recovery-error", ""),
        ] {
            let mut snapshot = base.clone();
            snapshot["runtime"]["phase"] = json!(phase);
            snapshot["runtime"]["backend"] = json!(backend);
            snapshot["runtime"]["effect_active"] = json!(phase == "active");
            snapshot["runtime"]["surface_visible"] = json!(phase == "active");
            let ru = with_language(Language::Ru, || {
                build(&snapshot, &sources, &shaders).unwrap()
            });
            let en = with_language(Language::En, || {
                build(&snapshot, &sources, &shaders).unwrap()
            });
            assert_ne!(ru.status, en.status, "{phase}/{backend}");
            if backend == "vulkan" {
                assert!(ru.status.contains("Vulkan") && en.status.contains("Vulkan"));
            }
            if backend == "opengl" {
                assert_eq!(ru.status, "Работает · OpenGL");
                assert_eq!(en.status, "Active · OpenGL");
            }
            if backend == "d3d9" {
                assert_eq!(ru.status, "Работает · Direct3D 9");
                assert_eq!(en.status, "Active · Direct3D 9");
            }
            if let Some(api) = backend.strip_suffix("-fullscreen") {
                let api = api.to_ascii_uppercase();
                assert_eq!(ru.status, format!("Работает · {api}, полноэкранный режим"));
                assert_eq!(en.status, format!("Active · {api} fullscreen"));
            }
            assert!(!en.status.is_empty());
            assert!(
                !en.status
                    .chars()
                    .any(|c| ('\u{0400}'..='\u{04ff}').contains(&c)),
                "{}",
                en.status
            );
            assert_eq!(ru.wants_off, en.wants_off);
        }
    }

    #[test]
    fn localized_rejections_keep_field_details_and_never_change_config() {
        use crate::i18n::{with_language, Language};

        let (snapshot, sources, shaders) = fixture();
        let before = snapshot.clone();
        let action = Action::Scale("crop".into());
        let ru = with_language(Language::Ru, || {
            plan(&action, &snapshot, &sources, &shaders).unwrap_err()
        });
        let en = with_language(Language::En, || {
            plan(&action, &snapshot, &sources, &shaders).unwrap_err()
        });
        assert!(ru.contains("«Экран» раскройте «Масштаб и пропорции»"));
        assert!(en.contains("Screen tab, expand Scaling and aspect ratio"));
        assert!(ru.contains("Разрешить произвольные искажения"));
        assert!(en.contains("Allow arbitrary distortion"));
        assert_eq!(snapshot, before);
        let field = "/runtime/phase";
        let ru_bad = with_language(Language::Ru, || bad(field));
        let en_bad = with_language(Language::En, || bad(field));
        assert_ne!(ru_bad, en_bad);
        assert!(ru_bad.contains(field));
        assert!(en_bad.contains(field));
        assert!(en_bad.contains("Wait a moment and reopen the menu."));
    }
}
