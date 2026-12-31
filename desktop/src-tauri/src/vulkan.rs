//! Native tray only. The game inherits the Vulkan settings on launch, with
//! no change to the host process, registry or subsequent independent launches.
use crate::i18n::text;
use std::path::Path;

pub const ACTION: &str = "launch-vulkan";

pub fn available(engine: &Path) -> bool {
    let dir = engine.join("vulkan");
    dir.join("lumatape_vulkan.dll").is_file() && dir.join("VkLayer_lumatape.json").is_file()
}

#[cfg(any(windows, test))]
mod game {
    use super::*;
    use std::{
        ffi::{OsStr, OsString},
        io::{Read, Seek, SeekFrom},
        process::{Command, Stdio},
    };

    const LAYER: &str = "VK_LAYER_LUMATAPE_signal";

    #[derive(Debug, Clone, Copy, PartialEq, Eq)]
    pub(super) enum Route {
        Default,
        Unity,
        Unreal,
        Dxvk,
    }

    // A filename alone also matches unrelated graphics libraries. Inspect
    // only regular local files, never load a game's libraries in the tray.
    // This is a compatibility hint, not a way of authenticating the game.
    fn dxvk(path: &Path) -> bool {
        let Ok(meta) = path.symlink_metadata() else {
            return false;
        };
        if !meta.is_file() || meta.len() > 32 * 1024 * 1024 {
            return false;
        }
        #[cfg(windows)]
        {
            use std::os::windows::fs::MetadataExt;
            if meta.file_attributes() & 0x400 != 0 {
                return false;
            }
        }
        let Ok(file) = std::fs::File::open(path) else {
            return false;
        };
        let mut bytes = Vec::new();
        if file.take(32 * 1024 * 1024).read_to_end(&mut bytes).is_err() {
            return false;
        }
        let contains = |needle: &[u8]| bytes.windows(needle.len()).any(|w| w == needle);
        bytes.starts_with(b"MZ") && contains(b"DXVK_CONFIG\0") && contains(b"dxvk.allowFse\0")
    }

    pub(super) fn detect(exe: &Path) -> Route {
        let Some(dir) = exe.parent() else {
            return Route::Default;
        };
        if dxvk(&dir.join("d3d9.dll"))
            || (dxvk(&dir.join("d3d11.dll")) && dxvk(&dir.join("dxgi.dll")))
        {
            return Route::Dxvk;
        }
        if let Some(stem) = exe.file_stem() {
            let mut data = stem.to_os_string();
            data.push("_Data");
            if dir.join("UnityPlayer.dll").is_file() && dir.join(data).is_dir() {
                return Route::Unity;
            }
        }
        let named =
            |p: &Path, name: &str| p.file_name().is_some_and(|x| x.eq_ignore_ascii_case(name));
        if named(dir, "Win64")
            && dir.parent().is_some_and(|p| named(p, "Binaries"))
            && exe
                .file_name()
                .and_then(OsStr::to_str)
                .is_some_and(|s| s.to_ascii_lowercase().ends_with("-win64-shipping.exe"))
        {
            return Route::Unreal;
        }
        Route::Default
    }

    // An explicit player setting always wins. No persistent configuration
    // changes, driver installation, or files written by LumaTape to a game.
    pub(super) fn configure(
        cmd: &mut Command,
        route: Route,
        config: Option<OsString>,
        custom_file: bool,
    ) {
        match route {
            Route::Unity => {
                cmd.arg("-force-vulkan");
            }
            Route::Unreal => {
                cmd.arg("-vulkan");
            }
            Route::Dxvk if !custom_file => {
                let mut value = config.unwrap_or_default();
                let Some(raw) = value.to_str() else { return };
                if raw.split(';').any(|pair| {
                    pair.split('=')
                        .next()
                        .unwrap_or("")
                        .trim()
                        .eq_ignore_ascii_case("dxvk.allowFse")
                }) {
                    return;
                }
                if !raw.is_empty() && !raw.ends_with(';') {
                    value.push(";");
                }
                value.push("dxvk.allowFse=True");
                cmd.env("DXVK_CONFIG", value);
            }
            _ => {}
        }
    }

    // Reject 32-bit launchers and DLLs early. The OS loader still performs
    // normal executable validation. This is not a trust or signature check.
    pub(super) fn amd64_exe(mut file: impl Read + Seek) -> bool {
        let mut dos = [0; 64];
        if file.read_exact(&mut dos).is_err() || &dos[..2] != b"MZ" {
            return false;
        }
        let offset = u32::from_le_bytes(dos[60..64].try_into().unwrap());
        let mut pe = [0; 26];
        if offset < 64
            || file.seek(SeekFrom::Start(offset.into())).is_err()
            || file.read_exact(&mut pe).is_err()
        {
            return false;
        }
        let flags = u16::from_le_bytes([pe[22], pe[23]]);
        &pe[..4] == b"PE\0\0"
            && u16::from_le_bytes([pe[4], pe[5]]) == 0x8664 // IMAGE_FILE_MACHINE_AMD64
            && flags & (0x0002 | 0x2000) == 0x0002 // executable, not a DLL
            && u16::from_le_bytes([pe[24], pe[25]]) == 0x20b // PE32+
    }

    fn append(current: Option<OsString>, extra: &OsStr) -> OsString {
        let mut value = current.unwrap_or_default();
        let bytes = value.as_encoded_bytes();
        if bytes
            .split(|&b| b == b';')
            .any(|item| item == extra.as_encoded_bytes())
        {
            return value;
        }
        if !bytes.is_empty() && !bytes.ends_with(b";") {
            value.push(";");
        }
        value.push(extra);
        value
    }

    // Tauri can resolve resources using a Win32 verbatim path. The Vulkan
    // loader treats '?' as a wildcard and fails to discover the manifest.
    // Only unwrap local drive paths. Check the directory identity before use.
    pub(super) fn loader_directory(dir: &Path) -> Result<std::path::PathBuf, String> {
        if let Some(raw) = dir.to_str().and_then(|v| v.strip_prefix(r"\\?\")) {
            let b = raw.as_bytes();
            if b.len() > 3 && b[0].is_ascii_alphabetic() && b[1..3] == *b":\\" {
                let plain = Path::new(raw);
                #[cfg(windows)]
                if !matches!((dir.canonicalize(), plain.canonicalize()), (Ok(a), Ok(b)) if a == b) {
                    return Err(text(
                        "Проверьте путь к модулю Vulkan.",
                        "Check the Vulkan layer path.",
                    )
                    .into());
                }
                return Ok(plain.to_owned());
            }
            return Err(text(
                "Запустите LumaTape с локального диска.",
                "Start LumaTape from a local drive.",
            )
            .into());
        }
        Ok(dir.to_owned())
    }

    pub(super) fn command(
        engine: &Path,
        exe: &Path,
        inherited: impl Fn(&str) -> Option<OsString>,
    ) -> Result<Command, String> {
        let dir = loader_directory(&engine.join("vulkan"))?;
        if !dir.is_absolute() || dir.as_os_str().as_encoded_bytes().contains(&b';') {
            return Err(text(
                "Установите LumaTape в папку без точки с запятой в пути.",
                "Choose a LumaTape installation path without semicolons.",
            )
            .into());
        }
        if !exe.is_absolute()
            || !exe
                .extension()
                .is_some_and(|ext| ext.eq_ignore_ascii_case("exe"))
        {
            return Err(text("Выберите .exe игры.", "Choose the game's .exe file.").into());
        }
        let mut cmd = Command::new(exe);
        cmd.current_dir(exe.parent().unwrap())
            .env(
                "VK_ADD_LAYER_PATH",
                append(inherited("VK_ADD_LAYER_PATH"), dir.as_os_str()),
            )
            .env(
                "VK_INSTANCE_LAYERS",
                append(inherited("VK_INSTANCE_LAYERS"), OsStr::new(LAYER)),
            )
            .env("LUMATAPE_VK_GAME", exe)
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::null());
        // An existing loader override takes precedence over VK_ADD_LAYER_PATH.
        // Never introduce an override on systems that use standard discovery.
        if let Some(paths) = inherited("VK_LAYER_PATH") {
            cmd.env("VK_LAYER_PATH", append(Some(paths), dir.as_os_str()));
        }
        Ok(cmd)
    }
}

#[cfg(windows)]
fn local_disk(path: &Path) -> bool {
    use std::path::{Component, Prefix};
    #[link(name = "kernel32")]
    extern "system" {
        fn GetDriveTypeW(root: *const u16) -> u32;
    }
    let Some(Component::Prefix(prefix)) = path.components().next() else {
        return false;
    };
    let (Prefix::Disk(drive) | Prefix::VerbatimDisk(drive)) = prefix.kind() else {
        return false;
    };
    let root = [drive as u16, b':' as u16, b'\\' as u16, 0];
    // Removable, fixed, optical and RAM disks. Exclude mapped network shares.
    path.is_absolute() && matches!(unsafe { GetDriveTypeW(root.as_ptr()) }, 2 | 3 | 5 | 6)
}

#[cfg(windows)]
fn standard_user() -> bool {
    #[link(name = "advapi32")]
    extern "system" {
        fn GetTokenInformation(
            token: isize,
            class: u32,
            result: *mut u32,
            size: u32,
            len: *mut u32,
        ) -> i32;
    }
    // Win8+ GetCurrentProcessToken() pseudo-handle, TokenElevation, TOKEN_ELEVATION.
    let mut elevated = 1;
    let mut size = 0;
    let ok = unsafe { GetTokenInformation(-4, 20, &mut elevated, 4, &mut size) };
    ok != 0 && size == 4 && elevated == 0
}

#[cfg(windows)]
pub fn launch(
    engine: &Path,
    exe: &Path,
    admitted: impl FnOnce() -> Result<(), String>,
) -> Result<(), String> {
    use std::{fs::OpenOptions, os::windows::fs::OpenOptionsExt};
    if !standard_user() {
        return Err(text(
            "Перезапустите LumaTape без прав администратора.",
            "Restart LumaTape without administrator privileges.",
        )
        .into());
    }
    if !local_disk(exe) || !exe.canonicalize().is_ok_and(|p| local_disk(&p)) {
        return Err(text(
            "Выберите игру на локальном диске.",
            "Choose a game on a local drive.",
        )
        .into());
    }
    if !available(engine) {
        return Err(text(
            "В комплекте нет модуля Vulkan.",
            "The Vulkan module is missing.",
        )
        .into());
    }
    let mut cmd = game::command(engine, exe, |key| std::env::var_os(key))?;
    // Keep the selected file open for reading through CreateProcess.
    let file = OpenOptions::new()
        .read(true)
        .share_mode(1)
        .open(exe)
        .map_err(|e| {
            crate::localized!(
                "Не удалось открыть файл игры. {e}",
                "Could not read the game file. {e}"
            )
        })?;
    if !game::amd64_exe(&file) {
        return Err(text(
            "Выберите .exe игры для Windows x64.",
            "Select the game's Windows x64 executable.",
        )
        .into());
    }
    let route = game::detect(exe);
    if matches!(route, game::Route::Unity | game::Route::Unreal) {
        let engine_name = if route == game::Route::Unity {
            "Unity"
        } else {
            "Unreal Engine"
        };
        let prompt = crate::localized!(
            "Запросить Vulkan у игры на {engine_name} для этого запуска?\n\nЕсли игра его не поддерживает, она может не открыться. В этом случае запустите её обычным способом. Только для одиночных игр без античита, которые разрешают графические слои.",
            "Request Vulkan for this run of the {engine_name} game?\n\nIf the game cannot start with Vulkan, launch it normally. Only use this with offline games that allow graphics layers and have no anti-cheat."
        );
        if !crate::native_dialog::confirm("LumaTape", &prompt)? {
            return Ok(());
        }
    }
    game::configure(
        &mut cmd,
        route,
        std::env::var_os("DXVK_CONFIG"),
        std::env::var_os("DXVK_CONFIG_FILE").is_some()
            || exe
                .parent()
                .is_some_and(|p| p.join("dxvk.conf").try_exists().unwrap_or(true)),
    );
    // Check quit and emergency cancellation again after potentially slow disk I/O.
    admitted()?;
    // The game owns its lifetime. Dropping Child closes our handle on Windows.
    let child = cmd.spawn().map_err(|e| {
        crate::localized!(
            "Не удалось запустить игру. {e}",
            "Could not launch the game. {e}"
        )
    })?;
    drop(child);
    Ok(())
}

#[cfg(not(windows))]
pub fn launch(_: &Path, _: &Path, _: impl FnOnce() -> Result<(), String>) -> Result<(), String> {
    Err(text(
        "Запуск игры доступен только в Windows.",
        "Game launch is available on Windows only.",
    )
    .into())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{collections::HashMap, ffi::OsStr, io::Cursor};

    #[test]
    fn route_is_local_and_never_uses_an_arbitrary_argument() {
        use game::Route::*;
        let dir = std::env::temp_dir().join(format!("lt-route-{}", std::process::id()));
        std::fs::create_dir(&dir).unwrap();
        let exe = dir.join("Demo & game.exe");
        assert_eq!(game::detect(&exe), Default);
        std::fs::write(dir.join("UnityPlayer.dll"), []).unwrap();
        assert_eq!(game::detect(&exe), Default);
        std::fs::create_dir(dir.join("Demo & game_Data")).unwrap();
        assert_eq!(game::detect(&exe), Unity);
        std::fs::write(dir.join("d3d9.dll"), b"MZother library").unwrap();
        assert_eq!(game::detect(&exe), Unity);
        for name in ["d3d11.dll", "dxgi.dll", "d3d9.dll"] {
            std::fs::write(dir.join(name), b"MZtest\0DXVK_CONFIG\0dxvk.allowFse\0").unwrap();
            assert_eq!(
                game::detect(&exe),
                if name == "d3d11.dll" { Unity } else { Dxvk }
            );
        }
        std::fs::remove_file(dir.join("dxgi.dll")).unwrap();
        assert_eq!(game::detect(&exe), Dxvk);
        assert_eq!(
            game::detect(&dir.join("Binaries/Win64/demo-Win64-Shipping.exe")),
            Unreal
        );
        assert_eq!(
            game::detect(&dir.join("Win64/demo-Win64-Shipping.exe")),
            Default
        );
        for (route, arg) in [(Unity, "-force-vulkan"), (Unreal, "-vulkan")] {
            let mut cmd = std::process::Command::new(&exe);
            game::configure(&mut cmd, route, None, false);
            assert_eq!(cmd.get_args().collect::<Vec<_>>(), [OsStr::new(arg)]);
            assert_eq!(cmd.get_envs().count(), 0);
        }
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn dxvk_respects_existing_display_choices() {
        for (existing, custom, expected) in [
            (None, false, Some("dxvk.allowFse=True")),
            (
                Some("dxgi.syncInterval=1"),
                false,
                Some("dxgi.syncInterval=1;dxvk.allowFse=True"),
            ),
            (Some("foo=1; dxvk.allowFse = False"), false, None),
            (None, true, None),
        ] {
            let mut cmd = std::process::Command::new("example.exe");
            game::configure(
                &mut cmd,
                game::Route::Dxvk,
                existing.map(Into::into),
                custom,
            );
            assert_eq!(cmd.get_args().count(), 0);
            let envs = cmd.get_envs().collect::<Vec<_>>();
            assert_eq!(
                envs,
                expected
                    .map(|v| (OsStr::new("DXVK_CONFIG"), Some(OsStr::new(v))))
                    .into_iter()
                    .collect::<Vec<_>>()
            );
        }
    }

    #[test]
    fn only_a_complete_package_offers_launch() {
        let engine =
            std::env::temp_dir().join(format!("lumatape-vulkan-test-{}", std::process::id()));
        let dir = engine.join("vulkan");
        std::fs::create_dir(&engine).unwrap();
        std::fs::create_dir(&dir).unwrap();
        let dll = dir.join("lumatape_vulkan.dll");
        let manifest = dir.join("VkLayer_lumatape.json");
        assert!(!available(&engine));
        std::fs::write(&dll, []).unwrap();
        assert!(!available(&engine));
        std::fs::write(&manifest, []).unwrap();
        assert!(available(&engine));
        std::fs::remove_file(dll).unwrap();
        assert!(!available(&engine));
        std::fs::remove_file(manifest).unwrap();
        std::fs::remove_dir(dir).unwrap();
        std::fs::remove_dir(engine).unwrap();
    }

    #[test]
    fn child_uses_exact_path_no_arguments_and_preserves_layer_lists() {
        let root = std::env::temp_dir();
        let exe = root.join("Игры & Games").join("Demo 1.EXE");
        let engine = root.join("App Engine");
        let cmd = game::command(&engine, &exe, |key| match key {
            "VK_ADD_LAYER_PATH" => Some("C:\\Existing layers;".into()),
            "VK_INSTANCE_LAYERS" => Some("VK_LAYER_KHRONOS_validation".into()),
            "VK_LAYER_PATH" => None,
            _ => panic!("unexpected inherited variable"),
        })
        .unwrap();
        assert_eq!(cmd.get_program(), exe.as_os_str());
        assert_eq!(cmd.get_current_dir(), exe.parent());
        assert_eq!(cmd.get_args().len(), 0);
        let vars = cmd
            .get_envs()
            .map(|(k, v)| (k, v.unwrap()))
            .collect::<HashMap<_, _>>();
        assert_eq!(vars.len(), 3);
        assert_eq!(vars[OsStr::new("LUMATAPE_VK_GAME")], exe.as_os_str());
        assert_eq!(
            vars[OsStr::new("VK_INSTANCE_LAYERS")],
            "VK_LAYER_KHRONOS_validation;VK_LAYER_LUMATAPE_signal"
        );
        let mut path = std::ffi::OsString::from("C:\\Existing layers;");
        path.push(engine.join("vulkan"));
        assert_eq!(vars[OsStr::new("VK_ADD_LAYER_PATH")], path);
        let cmd = game::command(&engine, &exe, |k| {
            vars.get(OsStr::new(k)).map(|v| v.to_os_string())
        })
        .unwrap();
        for (k, v) in cmd.get_envs() {
            assert_eq!(vars[k], v.unwrap());
        }
    }

    #[test]
    fn existing_loader_override_keeps_its_layers_and_finds_the_new_manifest() {
        let root = std::env::temp_dir();
        let cmd = game::command(&root, &root.join("Game.exe"), |k| {
            (k == "VK_LAYER_PATH").then(|| r"D:\sdk".into())
        })
        .unwrap();
        let mut expected = std::ffi::OsString::from(r"D:\sdk;");
        expected.push(root.join("vulkan"));
        assert!(cmd
            .get_envs()
            .any(|(key, value)| key == "VK_LAYER_PATH" && value == Some(expected.as_os_str())));
    }

    #[test]
    fn missing_lists_and_invalid_program_paths() {
        let root = std::env::temp_dir();
        let exe = root.join("Game.exe");
        let cmd = game::command(&root, &exe, |_| None).unwrap();
        let vars = cmd
            .get_envs()
            .map(|(k, v)| (k, v.unwrap()))
            .collect::<HashMap<_, _>>();
        assert_eq!(
            vars[OsStr::new("VK_ADD_LAYER_PATH")],
            root.join("vulkan").as_os_str()
        );
        assert_eq!(
            vars[OsStr::new("VK_INSTANCE_LAYERS")],
            "VK_LAYER_LUMATAPE_signal"
        );
        for bad in [
            Path::new("relative.exe").to_owned(),
            root.join("game.exe.cmd"),
            root.join("not.exe.lnk"),
        ] {
            assert!(game::command(&root, &bad, |_| None).is_err());
        }
        assert!(game::command(&root.join("one;two"), &exe, |_| None).is_err());
    }

    #[test]
    fn loader_uses_normal_drive_syntax() {
        #[cfg(not(windows))]
        assert_eq!(
            game::loader_directory(Path::new(r"\\?\C:\Игры и тесты\vulkan")).unwrap(),
            Path::new(r"C:\Игры и тесты\vulkan")
        );
        #[cfg(windows)]
        {
            let dir = std::env::temp_dir().canonicalize().unwrap();
            let plain = game::loader_directory(&dir).unwrap();
            assert!(!plain.to_string_lossy().starts_with(r"\\?\"));
            assert_eq!(dir, plain.canonicalize().unwrap());
        }
        assert!(game::loader_directory(Path::new(r"\\?\UNC\host\vulkan")).is_err());
    }

    #[test]
    fn pe_header_rejects_dll_32bit_other_architecture_and_short_reads() {
        let mut bytes = [0u8; 90];
        bytes[..2].copy_from_slice(b"MZ");
        bytes[60] = 64;
        bytes[64..70].copy_from_slice(b"PE\0\0\x64\x86");
        bytes[86] = 2;
        bytes[88..].copy_from_slice(&[0x0b, 2]);
        assert!(game::amd64_exe(Cursor::new(&bytes)));
        for len in 0..bytes.len() {
            assert!(!game::amd64_exe(Cursor::new(&bytes[..len])));
        }
        for (index, value) in [
            (0, 0),
            (60, 0),
            (64, 0),
            (68, 0x4c),
            (69, 0xaa),
            (86, 0),
            (87, 0x20),
            (89, 1),
        ] {
            let mut bad = bytes;
            bad[index] = value;
            assert!(!game::amd64_exe(Cursor::new(bad)));
        }
    }

    #[cfg(windows)]
    #[test]
    fn unc_device_and_relative_targets_never_count_as_local() {
        for path in [
            r"\\host\share\game.exe",
            r"\\?\UNC\host\share\game.exe",
            r"\\.\pipe\game.exe",
            r"C:game.exe",
        ] {
            assert!(!local_disk(Path::new(path)));
        }
    }
}
