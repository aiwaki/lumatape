//! Native quick actions and the shared admission boundary for settings commands.
#[path = "tray_refresh.rs"]
mod refresh_state;

use crate::{
    native_dialog,
    protocol::Request,
    tray_model::{self, Action, Entry, MenuModel},
    Host,
};
use serde_json::{json, Value};
use std::{
    collections::HashMap,
    io::Read,
    sync::{
        atomic::{AtomicBool, AtomicU64, Ordering},
        Arc, Mutex,
    },
    time::Duration,
};
use tauri::{
    menu::{CheckMenuItem, Menu, MenuItem, PredefinedMenuItem, Submenu},
    tray::{MouseButton, MouseButtonState, TrayIcon, TrayIconBuilder, TrayIconEvent},
    AppHandle, Manager,
};

const ID: &str = "lumatape-desktop";
const SERVICE_ID: &str = "service";
const SETTINGS_ID: &str = "settings-window";
const TRAY_POWER_ID: &str = "tray-power";
fn cancelled() -> &'static str {
    crate::i18n::text(
        "Действие отменено отключением эффекта. Повторите выбор, если он ещё нужен.",
        "Turning off the effect cancelled this action. Select it again if needed.",
    )
}

struct Catalogues {
    order: u64,
    sources: Value,
    shaders: Value,
}

// Settings can explicitly refresh before the next tray poll. Keep validated
// catalogues separate from the model actually published to the native menu.
#[derive(Default)]
struct CatalogueCache {
    next: AtomicU64,
    current: Mutex<Option<Arc<Catalogues>>>,
}

impl CatalogueCache {
    fn begin(&self) -> u64 {
        self.next.fetch_add(1, Ordering::Relaxed) + 1
    }

    fn publish(&self, value: &Arc<Catalogues>) {
        let mut current = self.current.lock().unwrap();
        if current.as_ref().is_none_or(|old| old.order < value.order) {
            *current = Some(Arc::clone(value));
        }
    }

    fn latest(&self) -> Option<Arc<Catalogues>> {
        self.current.lock().unwrap().clone()
    }
}

struct Data {
    snapshot: Value,
    catalogues: Arc<Catalogues>,
    model: MenuModel,
}
impl Data {
    fn build(snapshot: Value, catalogues: Arc<Catalogues>) -> Result<Self, String> {
        let model = tray_model::build(&snapshot, &catalogues.sources, &catalogues.shaders)?;
        Ok(Self {
            snapshot,
            catalogues,
            model,
        })
    }
}
enum NativeItem {
    Plain(MenuItem<tauri::Wry>),
    Check(CheckMenuItem<tauri::Wry>),
}
impl NativeItem {
    fn update(&self, entry: &Entry, busy: bool) -> tauri::Result<()> {
        match self {
            Self::Plain(item) => {
                item.set_text(&entry.label)?;
                item.set_enabled(entry.enabled && !busy)
            }
            Self::Check(item) => {
                item.set_text(&entry.label)?;
                item.set_checked(entry.checked.unwrap_or(false))?;
                item.set_enabled(entry.enabled && !busy)
            }
        }
    }
}
struct Section {
    menu: Submenu<tauri::Wry>,
    ids: Vec<String>,
    items: HashMap<String, NativeItem>,
}
impl Section {
    fn new(app: &AppHandle, label: &str) -> Result<Self, String> {
        Ok(Self {
            menu: Submenu::new(app, label, true).map_err(|e| e.to_string())?,
            ids: vec![],
            items: HashMap::new(),
        })
    }
    fn sync(&mut self, app: &AppHandle, entries: &[Entry], busy: bool) -> Result<(), String> {
        let ids: Vec<_> = entries.iter().map(|e| e.id.clone()).collect();
        if self.ids != ids {
            for old in self.menu.items().map_err(|e| e.to_string())? {
                self.menu.remove(&old).map_err(|e| e.to_string())?;
            }
            self.items.clear();
            for entry in entries {
                let item = match entry.checked {
                    Some(checked) => {
                        let item = CheckMenuItem::with_id(
                            app,
                            &entry.id,
                            &entry.label,
                            entry.enabled && !busy,
                            checked,
                            None::<&str>,
                        )
                        .map_err(|e| e.to_string())?;
                        self.menu.append(&item).map_err(|e| e.to_string())?;
                        NativeItem::Check(item)
                    }
                    None => {
                        let item = MenuItem::with_id(
                            app,
                            &entry.id,
                            &entry.label,
                            entry.enabled && !busy,
                            None::<&str>,
                        )
                        .map_err(|e| e.to_string())?;
                        self.menu.append(&item).map_err(|e| e.to_string())?;
                        NativeItem::Plain(item)
                    }
                };
                self.items.insert(entry.id.clone(), item);
            }
            self.ids = ids;
        } else {
            for entry in entries {
                if let Some(item) = self.items.get(&entry.id) {
                    item.update(entry, busy).map_err(|e| e.to_string())?;
                }
            }
        }
        Ok(())
    }
}
struct Handles {
    icon: TrayIcon,
    menu: Menu<tauri::Wry>,
    status: MenuItem<tauri::Wry>,
    testcard: MenuItem<tauri::Wry>,
    power: MenuItem<tauri::Wry>,
    power_wants_off: bool,
    error: MenuItem<tauri::Wry>,
    confirm: MenuItem<tauri::Wry>,
    updates: MenuItem<tauri::Wry>,
    autostart: CheckMenuItem<tauri::Wry>,
    sources: Section,
    effects: Section,
}
impl Handles {
    // Keep the command paired with the label actually published on the UI
    // thread. The engine can finish an operation before the next menu refresh.
    fn sync_power(&mut self, model: Option<&MenuModel>) -> tauri::Result<()> {
        let (label, wants_off, enabled) = match model {
            Some(m) => (m.power.label.as_str(), m.wants_off, m.power.enabled),
            None => (crate::i18n::text("Выключить", "Turn off"), true, true),
        };
        self.power.set_text(label)?;
        self.power_wants_off = wants_off;
        self.power.set_enabled(enabled)
    }

    fn sync_status(&self, status: &str) -> Result<(), String> {
        // Attempt both updates even if one native surface fails. In particular,
        // an unavailable engine must never leave an old Active tooltip behind.
        let menu = self.status.set_text(status);
        let tooltip = self
            .icon
            .set_tooltip(Some(format!("LumaTape — {}", status.replace("&&", "&"))));
        menu.and(tooltip).map_err(|e| e.to_string())
    }

    /// Called only on the main thread. Query real membership so retries after
    /// a failed native update cannot insert a duplicate confirmation item.
    fn sync_confirmation(&self, pending: bool, busy: bool) -> Result<(), String> {
        self.confirm
            .set_enabled(pending && !busy)
            .map_err(|e| e.to_string())?;
        let items = self.menu.items().map_err(|e| e.to_string())?;
        let present = items.iter().any(|item| item.id() == self.confirm.id());
        if pending && !present {
            let position = items
                .iter()
                .position(|item| item.id().as_ref() == SERVICE_ID)
                .ok_or(crate::i18n::text(
                    "Не найден раздел сервисных команд",
                    "The tools menu could not be found",
                ))?;
            self.menu
                .insert(&self.confirm, position)
                .map_err(|e| e.to_string())?;
        } else if !pending && present {
            self.menu.remove(&self.confirm).map_err(|e| e.to_string())?;
        }
        Ok(())
    }
}
pub struct Controller {
    handles: Mutex<Option<Handles>>,
    data: Mutex<Option<Data>>,
    catalogues: CatalogueCache,
    last_error: Mutex<Option<String>>,
    refresh_state: refresh_state::RefreshState,
    cancel_epoch: AtomicU64,
    emergency_floor: AtomicU64,
    busy: AtomicBool,
    emergency_busy: AtomicBool,
    refreshing: AtomicBool,
    dialog_busy: AtomicBool,
    pub display_change: crate::display_change::DisplayChange,
}
impl Controller {
    pub fn new() -> Self {
        Self {
            handles: Mutex::new(None),
            data: Mutex::new(None),
            catalogues: CatalogueCache::default(),
            last_error: Mutex::new(None),
            refresh_state: refresh_state::RefreshState::default(),
            cancel_epoch: AtomicU64::new(0),
            emergency_floor: AtomicU64::new(0),
            busy: AtomicBool::new(false),
            emergency_busy: AtomicBool::new(false),
            refreshing: AtomicBool::new(false),
            dialog_busy: AtomicBool::new(false),
            display_change: crate::display_change::DisplayChange::default(),
        }
    }
    pub fn invalidate(&self) {
        self.refresh_state.invalidate();
    }
    pub fn cancel_epoch(&self) -> &AtomicU64 {
        &self.cancel_epoch
    }

    fn action_busy(&self) -> bool {
        self.busy.load(Ordering::Acquire) || self.emergency_busy.load(Ordering::Acquire)
    }

    fn admit_action(&self, epoch: u64) -> Result<(), String> {
        if self.busy.swap(true, Ordering::AcqRel) {
            return Err(crate::i18n::text(
                "Дождитесь завершения предыдущего действия.",
                "Wait for the previous action to finish.",
            )
            .into());
        }
        // Off has its own slot so it can interrupt work. Check its ownership
        // after ordinary admission, including commands carrying the new epoch
        // while the engine is still restoring a window or display.
        if self.emergency_busy.load(Ordering::Acquire)
            || epoch != self.cancel_epoch.load(Ordering::Acquire)
        {
            self.busy.store(false, Ordering::Release);
            return Err(cancelled().into());
        }
        Ok(())
    }

    // Sample ownership before reading the engine. A snapshot taken during
    // preparation may precede the actual switch and have no deadline yet.
    fn idle_display_ticket(&self) -> u64 {
        let ticket = self.display_change.ticket();
        if self.action_busy() {
            0
        } else {
            ticket
        }
    }

    fn reconcile_display(&self, ticket: u64, pending: bool) {
        if !pending && !self.action_busy() {
            self.display_change.clear(ticket);
        }
    }
}

pub(crate) fn cancel_pending_actions(state: &Host) {
    state.tray.cancel_epoch.fetch_add(1, Ordering::AcqRel);
    // 4 keeps update ownership while a cancelled download/cleanup unwinds.
    // 3 is the irreversible installer handoff; it cannot be cancelled here.
    let _ = state
        .terminal
        .compare_exchange(2, 4, Ordering::AcqRel, Ordering::Acquire);
}
fn item(
    app: &AppHandle,
    id: &str,
    label: &str,
    enabled: bool,
) -> Result<MenuItem<tauri::Wry>, String> {
    MenuItem::with_id(app, id, label, enabled, None::<&str>).map_err(|e| e.to_string())
}
fn build(app: &AppHandle) -> Result<Handles, String> {
    let status = item(
        app,
        "status",
        crate::i18n::text("LumaTape — подключение…", "LumaTape — connecting…"),
        false,
    )?;
    let power = item(
        app,
        TRAY_POWER_ID,
        crate::i18n::text("Включить", "Turn on"),
        false,
    )?;
    let error = item(
        app,
        "details",
        crate::i18n::text("Последняя ошибка…", "Last error…"),
        false,
    )?;
    let sources = Section::new(app, crate::i18n::text("Игра", "Game"))?;
    let effects = Section::new(app, crate::i18n::text("Эффект", "Effect"))?;
    let confirm = item(
        app,
        "confirm",
        crate::i18n::text("Подтвердить видеорежим", "Keep display mode"),
        false,
    )?;
    let import = item(
        app,
        "import",
        crate::i18n::text("Добавить эффект из файла…", "Add effect from file…"),
        true,
    )?;
    let service = Submenu::with_id(app, SERVICE_ID, crate::i18n::text("Сервис", "Tools"), true)
        .map_err(|e| e.to_string())?;
    let updates = item(
        app,
        "updates",
        crate::i18n::text("Обновления…", "Updates…"),
        true,
    )?;
    let autostart = CheckMenuItem::with_id(
        app,
        "autostart",
        crate::i18n::text("Запускать при входе в Windows", "Start with Windows"),
        true,
        false,
        None::<&str>,
    )
    .map_err(|e| e.to_string())?;
    let testcard = item(
        app,
        "testcard",
        crate::i18n::text("Тестовая сцена", "Test scene"),
        true,
    )?;
    service
        .append_items(&[
            &autostart,
            &PredefinedMenuItem::separator(app).map_err(|e| e.to_string())?,
            &testcard,
            &item(
                app,
                "hotkey-test",
                crate::i18n::text("Проверить горячие клавиши…", "Test keyboard shortcuts…"),
                true,
            )?,
            &item(
                app,
                "diagnostics",
                crate::i18n::text("Скопировать диагностику", "Copy diagnostics"),
                true,
            )?,
            &item(
                app,
                "effects-folder",
                crate::i18n::text("Открыть папку эффектов", "Open effects folder"),
                true,
            )?,
            &updates,
            &item(
                app,
                "about",
                crate::i18n::text("О LumaTape", "About LumaTape"),
                true,
            )?,
            &error,
        ])
        .map_err(|e| e.to_string())?;
    let sep = || PredefinedMenuItem::separator(app).map_err(|e| e.to_string());
    let menu = Menu::with_items(
        app,
        &[
            &status,
            &power,
            &sep()?,
            &sources.menu,
            &effects.menu,
            &import,
            &sep()?,
            &item(
                app,
                SETTINGS_ID,
                crate::i18n::text("Настройки…", "Settings…"),
                true,
            )?,
            &service,
            &sep()?,
            &item(
                app,
                "version",
                concat!("LumaTape ", env!("CARGO_PKG_VERSION")),
                false,
            )?,
            &item(app, "quit", crate::i18n::text("Выход", "Quit"), true)?,
        ],
    )
    .map_err(|e| e.to_string())?;
    if crate::vulkan::available(&app.state::<Host>().engine_directory) {
        let launch = item(
            app,
            crate::vulkan::ACTION,
            crate::i18n::text("Запустить через Vulkan…", "Launch with Vulkan…"),
            true,
        )?;
        service.insert(&launch, 3).map_err(|e| e.to_string())?;
    }
    let icon = TrayIconBuilder::with_id(ID)
        .icon(
            app.default_window_icon()
                .ok_or(crate::i18n::text(
                    "Нет иконки приложения",
                    "The application icon is missing",
                ))?
                .clone(),
        )
        .tooltip(crate::i18n::text(
            "LumaTape — подключение…",
            "LumaTape — connecting…",
        ))
        .menu(&menu)
        .show_menu_on_left_click(false)
        .on_tray_icon_event(|tray, event| {
            if let TrayIconEvent::Click {
                button: MouseButton::Left,
                button_state: MouseButtonState::Up,
                ..
            } = event
            {
                dispatch(tray.app_handle(), SETTINGS_ID);
            }
        })
        .on_menu_event(|app, event| dispatch(app, event.id.as_ref()))
        .build(app)
        .map_err(|e| e.to_string())?;
    Ok(Handles {
        icon,
        menu,
        status,
        testcard,
        power,
        power_wants_off: false,
        error,
        confirm,
        updates,
        autostart,
        sources,
        effects,
    })
}
fn update_menu(status: &crate::updater::Status) -> (String, bool) {
    let label = match status.state.as_str() {
        "checking" => crate::i18n::text("Проверка обновлений…", "Checking for updates…").into(),
        "downloading" => {
            let downloaded = status.downloaded_bytes as f64 / 1_048_576.0;
            match status.total_bytes.filter(|total| *total > 0) {
                Some(total) => {
                    let total = total as f64 / 1_048_576.0;
                    crate::localized!(
                        "Загрузка: {downloaded:.1} / {total:.1} МиБ",
                        "Downloading: {downloaded:.1} / {total:.1} MiB"
                    )
                }
                None => crate::localized!(
                    "Загрузка: {downloaded:.1} МиБ",
                    "Downloading: {downloaded:.1} MiB"
                ),
            }
        }
        "installing" => crate::i18n::text("Установка обновления…", "Installing update…").into(),
        "available" => match status.available_version.as_deref() {
            Some(version) if status.can_install => {
                crate::localized!("Установить версию {version}…", "Install version {version}…")
            }
            Some(version) => {
                crate::localized!("Доступна версия {version}…", "Version {version} available…")
            }
            None => crate::i18n::text("Проверить обновления…", "Check for updates…").into(),
        },
        "error" => {
            crate::i18n::text("Повторить проверку обновлений…", "Retry update check…").into()
        }
        _ => crate::i18n::text("Проверить обновления…", "Check for updates…").into(),
    };
    let enabled = !matches!(
        status.state.as_str(),
        "checking" | "downloading" | "installing"
    );
    (label, enabled)
}

pub fn updater_event(app: &AppHandle) {
    let target = app.clone();
    let _ = app.run_on_main_thread(move || {
        let Some(state) = target.try_state::<Host>() else {
            return;
        };
        // Read on the UI thread: queued progress events must not overwrite a
        // newer terminal/error state with an older snapshot.
        let (label, enabled) = update_menu(&state.updates.status());
        if let Some(handles) = state.tray.handles.lock().unwrap().as_ref() {
            let _ = handles.updates.set_text(label);
            let _ = handles
                .updates
                .set_enabled(enabled && state.terminal.load(Ordering::Acquire) == 0);
        };
    });
}

pub fn engine_event(app: &AppHandle, event: &Value) {
    let Some(state) = app.try_state::<Host>() else {
        return;
    };
    let mut emergency_advanced = false;
    if let Some(sequence) = event["data"]["emergency_sequence"].as_u64() {
        if sequence
            > state
                .tray
                .emergency_floor
                .fetch_max(sequence, Ordering::AcqRel)
        {
            cancel_pending_actions(&state);
            emergency_advanced = true;
        }
    }
    if emergency_advanced
        || matches!(
            event["event"].as_str(),
            Some("state_changed" | "fatal" | "stopped")
        )
    {
        state.tray.invalidate();
    }
}
pub fn install(app: &AppHandle) {
    match build(app) {
        Ok(handles) => *app.state::<Host>().tray.handles.lock().unwrap() = Some(handles),
        Err(error) => {
            let app = app.clone();
            tauri::async_runtime::spawn(async move {
                finish_without_tray(
                    &app,
                    &crate::localized!(
                        "Не удалось создать значок. {error}",
                        "Could not create the tray icon. {error}"
                    ),
                )
                .await;
            });
            return;
        }
    }
    let status_app = app.clone();
    tauri::async_runtime::spawn(async move {
        loop {
            let state = status_app.state::<Host>();
            state.tray.refresh_state.changed().await;
            if state.allow_exit.load(Ordering::Acquire) {
                break;
            }
            refresh_status(&status_app).await;
        }
    });
    let app = app.clone();
    tauri::async_runtime::spawn(async move {
        let mut misses = 0u8;
        loop {
            if app.state::<Host>().allow_exit.load(Ordering::Acquire) {
                break;
            }
            refresh(&app).await;
            let icon = app
                .state::<Host>()
                .tray
                .handles
                .lock()
                .unwrap()
                .as_ref()
                .map(|h| h.icon.clone());
            #[cfg(windows)]
            let reachable = icon.is_some_and(|icon| icon.rect().ok().flatten().is_some());
            #[cfg(not(windows))]
            let reachable = icon.is_some();
            if reachable {
                misses = 0;
            } else {
                misses = misses.saturating_add(1);
                // Explorer recreates the same tray icon via TaskbarCreated. A
                // lost icon never leaves an inaccessible overlay running.
                if misses == 1 {
                    let _ = engine_call(&app, "emergency", Value::Null).await;
                }
                if misses == 4 {
                    finish_without_tray(&app,crate::i18n::text("Значок в области уведомлений не восстановился после перезапуска панели задач.", "The tray icon did not return after the taskbar restarted.")).await;
                }
            }
            tokio::time::sleep(Duration::from_secs(2)).await;
        }
    });
}
async fn engine_call(app: &AppHandle, kind: &str, payload: Value) -> Result<Value, String> {
    crate::request_engine(
        app,
        Request {
            kind: kind.into(),
            payload,
        },
    )
    .await
}
async fn read_data(app: &AppHandle) -> Result<Data, String> {
    let state = app.state::<Host>();
    let engine = state.engine()?;
    let read = |kind: &str| {
        engine.internal(
            Request {
                kind: kind.into(),
                payload: Value::Null,
            },
            Duration::from_secs(3),
        )
    };
    let order = state.tray.catalogues.begin();
    let sources = read("sources").await?;
    let shaders = read("shaders").await?;
    // Enumeration can be slow. The state shown beside those choices must be
    // captured after the catalogues rather than before them.
    let snapshot = read("snapshot").await?;
    let data = Data::build(
        snapshot,
        Arc::new(Catalogues {
            order,
            sources,
            shaders,
        }),
    )?;
    state.tray.catalogues.publish(&data.catalogues);
    Ok(data)
}
fn autostart_event(app: &AppHandle) {
    let target = app.clone();
    let _ = app.run_on_main_thread(move || {
        let Some(state) = target.try_state::<Host>() else {
            return;
        };
        // Read at application time so a queued refresh cannot overwrite a toggle.
        let status = state.autostart.status(&target);
        if let Some(handles) = state.tray.handles.lock().unwrap().as_ref() {
            let _ = handles.autostart.set_checked(status.enabled);
            // Unavailable copies retain a clickable explanation; no writes occur.
            let _ = handles.autostart.set_enabled(
                state.terminal.load(Ordering::Acquire) == 0 && !state.tray.action_busy(),
            );
        };
    });
}

async fn refresh(app: &AppHandle) {
    updater_event(app);
    autostart_event(app);
    let state = app.state::<Host>();
    if state.tray.refreshing.swap(true, Ordering::AcqRel) {
        return;
    }
    let ticket = state.tray.refresh_state.begin();
    let display_ticket = state.tray.idle_display_ticket();
    let result = read_data(app).await;
    state.tray.refreshing.store(false, Ordering::Release);
    // A rejected result may re-arm the event worker immediately on the UI
    // thread. Release the catalogue reader before allowing that retry.
    publish_refresh(app, ticket, display_ticket, result);
}

async fn refresh_status(app: &AppHandle) {
    let state = app.state::<Host>();
    let Some(cached) = state.tray.catalogues.latest() else {
        // Startup / recovery needs the first catalogues before enabling actions.
        refresh(app).await;
        return;
    };
    let ticket = state.tray.refresh_state.begin();
    let display_ticket = state.tray.idle_display_ticket();
    let result = async {
        let snapshot = state
            .engine()?
            .internal(
                Request {
                    kind: "snapshot".into(),
                    payload: Value::Null,
                },
                Duration::from_secs(3),
            )
            .await?;
        Data::build(snapshot, cached)
    }
    .await;
    publish_refresh(app, ticket, display_ticket, result);
}

fn publish_refresh(
    app: &AppHandle,
    ticket: refresh_state::Ticket,
    display_ticket: u64,
    result: Result<Data, String>,
) {
    let target = app.clone();
    let _ = app.run_on_main_thread(move || {
        let state = target.state::<Host>();
        if !state.tray.refresh_state.accept(ticket) {
            return;
        }
        match result {
            Ok(data) => {
                if data.model.emergency_sequence
                    < state.tray.emergency_floor.load(Ordering::Acquire)
                {
                    return;
                }
                state
                    .tray
                    .emergency_floor
                    .fetch_max(data.model.emergency_sequence, Ordering::AcqRel);
                // The watchdog may have reverted the display while the
                // settings window was minimized and its polling suspended.
                state
                    .tray
                    .reconcile_display(display_ticket, data.model.confirmation_pending);
                if matches!(
                    data.snapshot["runtime"]["phase"].as_str(),
                    Some("error" | "recovery-error")
                ) {
                    let message = data.snapshot["runtime"]["last_error"]
                        .as_str()
                        .filter(|s| !s.is_empty())
                        .or_else(|| data.snapshot["runtime"]["reason"].as_str())
                        .unwrap_or(
                            crate::i18n::text("Ошибка обработки. Выключите эффект и выберите доступное окно игры.", "Processing failed. Turn off the effect and select an available game window."),
                        );
                    *state.tray.last_error.lock().unwrap() = Some(message.into());
                }
                let mut handles = state.tray.handles.lock().unwrap();
                if let Some(h) = handles.as_mut() {
                    let busy = state.tray.action_busy();
                    let update = (|| -> Result<(), String> {
                        h.sync_status(&data.model.status)?;
                        h.sync_power((!busy).then_some(&data.model))
                            .map_err(|e| e.to_string())?;
                        h.sync_confirmation(data.model.confirmation_pending, busy)?;
                        h.testcard.set_text(data.model.testcard_label.as_str())
                            .map_err(|e| e.to_string())?;
                        h.sources
                            .menu
                            .set_enabled(true)
                            .map_err(|e| e.to_string())?;
                        h.effects
                            .menu
                            .set_enabled(true)
                            .map_err(|e| e.to_string())?;
                        let mut sources=data.model.sources.clone();
                        if data.model.automatic.checked == Some(true) {
                            for entry in &mut sources {entry.checked=Some(false);}
                        }
                        sources.insert(0,data.model.automatic.clone());
                        h.sources.sync(&target, &sources, busy)?;
                        h.effects.sync(&target, &data.model.effects, busy)?;
                        h.error
                            .set_enabled(state.tray.last_error.lock().unwrap().is_some())
                            .map_err(|e| e.to_string())?;
                        Ok(())
                    })();
                    if let Err(error) = update {
                        *state.tray.last_error.lock().unwrap() = Some(error);
                    }
                }
                *state.tray.data.lock().unwrap() = Some(data);
            }
            Err(error) => {
                *state.tray.last_error.lock().unwrap() = Some(friendly_error(&error));
                *state.tray.data.lock().unwrap() = None;
                if let Some(h) = state.tray.handles.lock().unwrap().as_mut() {
                    let _ = h.sync_status(crate::i18n::text("Движок недоступен — Сервис → Последняя ошибка", "Engine unavailable — Tools → Last error"));
                    let _ = h.error.set_enabled(true);
                    let _ = h.sources.menu.set_enabled(false);
                    let _ = h.effects.menu.set_enabled(false);
                    let _ = h.sync_confirmation(false, false);
                    let _ = h.sync_power(None);
                }
            }
        }
    });
}
fn friendly_error(error: &str) -> String {
    serde_json::from_str::<Value>(error)
        .ok()
        .and_then(|v| v["error"]["message"].as_str().map(str::to_owned))
        .unwrap_or_else(|| error.into())
}
pub fn report_error(app: &AppHandle, action: &str, error: &str) {
    let message = format!("{action}\n\n{}", friendly_error(error));
    if let Some(state) = app.try_state::<Host>() {
        *state.tray.last_error.lock().unwrap() = Some(message.clone());
    }
    notify(app, message, true);
}
fn notify(app: &AppHandle, message: String, error: bool) {
    let Some(state) = app.try_state::<Host>() else {
        return;
    };
    if state.tray.dialog_busy.swap(true, Ordering::AcqRel) {
        return;
    }
    let app = app.clone();
    tauri::async_runtime::spawn(async move {
        let _ = tauri::async_runtime::spawn_blocking(move || {
            if error {
                native_dialog::show_error("LumaTape", &message)
            } else {
                native_dialog::show_message("LumaTape", &message)
            }
        })
        .await;
        app.state::<Host>()
            .tray
            .dialog_busy
            .store(false, Ordering::Release);
    });
}
async fn finish_without_tray(app: &AppHandle, reason: &str) {
    // Never force-kill: failure to restore remains visible and retryable even
    // when the tray itself is unavailable. A second launch reopens this path.
    let emergency = engine_call(app, "emergency", Value::Null).await;
    let stopped = if emergency.is_ok() {
        crate::i18n::text(
            "Эффект отключён; выполнено восстановление.",
            "The effect is off; restoration completed.",
        )
        .to_owned()
    } else {
        crate::localized!(
            "Восстановление не подтверждено: {}",
            "Restoration was not confirmed: {}",
            friendly_error(&emergency.unwrap_err())
        )
    };
    let _ = show(crate::localized!(
        "{reason}\n\n{stopped}\nLumaTape попробует безопасно завершиться.",
        "{reason}\n\n{stopped}\nLumaTape will try to shut down safely."
    ))
    .await;
    loop {
        match crate::quit_host(app).await {
            Ok(()) => return,
            Err(error) => {
                *app.state::<Host>().tray.last_error.lock().unwrap() = Some(friendly_error(&error));
                if !confirm(crate::localized!("Не удалось подтвердить восстановление и завершение.\n\n{}\n\nПовторить? Если отменить, следующий запуск LumaTape снова предложит восстановление.", "Restoration and shutdown were not confirmed.\n\n{}\n\nTry again? If you cancel, LumaTape will offer recovery on its next launch.",friendly_error(&error))).await.unwrap_or(false){return}
            }
        }
    }
}
pub fn show_existing(app: &AppHandle) {
    let icon = app.try_state::<Host>().and_then(|s| {
        s.tray
            .handles
            .lock()
            .unwrap()
            .as_ref()
            .map(|h| h.icon.clone())
    });
    #[cfg(windows)]
    let available = icon.is_some_and(|i| i.rect().ok().flatten().is_some());
    #[cfg(not(windows))]
    let available = icon.is_some();
    if available {
        let target = app.clone();
        tauri::async_runtime::spawn(async move {
            if let Err(error) = crate::settings::open(&target).await {
                report_error(&target, "LumaTape", &error);
            }
        });
    } else if let Some(state) = app.try_state::<Host>() {
        if state.tray.busy.swap(true, Ordering::AcqRel) {
            return;
        }
        let app = app.clone();
        tauri::async_runtime::spawn(async move {
            finish_without_tray(
                &app,
                crate::i18n::text(
                    "Значок LumaTape недоступен.",
                    "The LumaTape tray icon is unavailable.",
                ),
            )
            .await;
            app.state::<Host>()
                .tray
                .busy
                .store(false, Ordering::Release);
        });
    }
}

fn check_intent(
    app: &AppHandle,
    epoch: u64,
    sequence: Option<u64>,
    current_sequence: u64,
) -> Result<(), String> {
    if epoch
        != app
            .state::<Host>()
            .tray
            .cancel_epoch
            .load(Ordering::Acquire)
        || sequence.is_some_and(|seq| seq != current_sequence)
    {
        Err(cancelled().into())
    } else {
        Ok(())
    }
}

fn confirmation_payload(token: Option<&str>, snapshot: &Value) -> Result<Value, String> {
    let Some(token) = token.filter(|token| {
        !token.is_empty() && snapshot["confirmation_deadline"].as_str() == Some(*token)
    }) else {
        return Err(crate::i18n::text(
            "Видеорежим уже изменился. Обновите состояние.",
            "The display mode changed. Refresh the state.",
        )
        .into());
    };
    // The engine compares again on its render thread before calling the watchdog.
    Ok(json!({"confirmation_deadline": token}))
}

// Both the countdown's Revert and an ordinary Restore use format:off.
// A delayed click must not revert a newer change, or a mode already kept.
fn check_restore_intent(
    action: &Action,
    expected: &str,
    token: Option<&str>,
    snapshot: &Value,
) -> Result<(), String> {
    if !matches!(action, Action::Format(method) if method == "off") {
        return Ok(());
    }
    if token.is_some() || !snapshot["confirmation_deadline"].is_null() {
        confirmation_payload(token, snapshot)?;
        if expected.is_empty() {
            return Ok(());
        }
    }
    // A window can disappear from the catalogue while staying selected
    // (for example during Alt+Tab). Check the engine's exact selection too.
    if !snapshot["source"].is_null() {
        let live = Action::Source(tray_model::source_key(&snapshot["source"])?).id();
        if live != expected {
            return Err(crate::i18n::text(
                "Окно игры изменилось. Проверьте выбор и повторите команду.",
                "The game window changed. Check the selected window and try again.",
            )
            .into());
        }
    }
    Ok(())
}

// Only the native menu has a toggle. The settings window already sends an
// explicit Start or Off based on its own (possibly newer) snapshot.
fn clicked_action(id: &str, tray_wants_off: bool, busy: bool) -> &str {
    match (id, tray_wants_off || busy) {
        (TRAY_POWER_ID, true) => "model:off",
        (TRAY_POWER_ID, false) => "model:power",
        _ => id,
    }
}

fn check_power_intent(action: &Action, wants_off: bool) -> Result<(), String> {
    // The shared planner treats Power as a toggle. A Start click must never
    // reach that planner if the game has since switched to an On state.
    if *action == Action::Power && wants_off {
        return Err(crate::i18n::text(
            "Состояние изменилось. Проверьте его и повторите команду.",
            "The state changed. Check the current status and try again.",
        )
        .into());
    }
    Ok(())
}

fn selected_source(entries: &[Entry]) -> &str {
    entries
        .iter()
        .find(|entry| entry.checked == Some(true))
        .map_or("", |entry| entry.id.as_str())
}

// A tray selection can change between a WebView poll and a click (and vice
// versa) without advancing the emergency counter. The engine's config CAS is
// built from a later read, so also bind the click to the displayed window ID.
fn check_click_source(action: &Action, expected: &str, model: &MenuModel) -> Result<(), String> {
    // Power may arm the active-window policy without a current source. A
    // regular Power request remains bound to its original live window.
    if *action == Action::Power
        && model.automatic.checked == Some(true)
        && expected.is_empty()
        && selected_source(&model.sources).is_empty()
    {
        return Ok(());
    }
    check_source_intent(action, expected, &model.sources)
}

fn check_source_intent(action: &Action, expected: &str, entries: &[Entry]) -> Result<(), String> {
    match action {
        Action::Off
        | Action::Follow
        | Action::Source(_)
        | Action::Monitor(_)
        | Action::Hotkeys(_) => return Ok(()),
        // An absent window must not strand its recovery. With another
        // selection, however, an old Restore button has no authority over it.
        Action::Format(method) if method == "off" && selected_source(entries).is_empty() => {
            return Ok(())
        }
        _ => {}
    }
    let requires_window = matches!(
        action,
        Action::Power | Action::Format(_) | Action::Fullscreen(_)
    );
    if expected != selected_source(entries) || (requires_window && expected.is_empty()) {
        return Err(crate::i18n::text(
            "Окно игры изменилось. Проверьте выбор и повторите команду.",
            "The game window changed. Check the selected window and try again.",
        )
        .into());
    }
    Ok(())
}

fn dispatch(app: &AppHandle, id: &str) {
    if id == SETTINGS_ID {
        let target = app.clone();
        tauri::async_runtime::spawn(async move {
            if let Err(error) = crate::settings::open(&target).await {
                report_error(&target, "LumaTape", &error);
            }
        });
        return;
    }
    // Capture the click before spawning: a delayed task must not acquire a
    // newer intent after emergency cancellation.
    let state = app.state::<Host>();
    let epoch = state.tray.cancel_epoch.load(Ordering::Acquire);
    let id = clicked_action(
        id,
        state
            .tray
            .handles
            .lock()
            .unwrap()
            .as_ref()
            .is_none_or(|h| h.power_wants_off),
        state.tray.action_busy(),
    );
    let (sequence, expected_source, confirmation_token) = state
        .tray
        .data
        .lock()
        .unwrap()
        .as_ref()
        .map(|data| {
            (
                Some(data.model.emergency_sequence),
                selected_source(&data.model.sources).to_owned(),
                data.snapshot["confirmation_deadline"]
                    .as_str()
                    .map(str::to_owned),
            )
        })
        .unwrap_or_default();
    let app = app.clone();
    let id = id.to_owned();
    tauri::async_runtime::spawn(async move {
        if let Err(error) = execute(
            &app,
            &id,
            sequence,
            confirmation_token.as_deref(),
            Some(epoch),
            &expected_source,
        )
        .await
        {
            report_error(
                &app,
                crate::i18n::text("Действие не выполнено", "Action failed"),
                &error,
            );
        }
    });
}

// Native menu and bundled settings use the same lock, cancel epoch and CAS.
// Off deliberately bypasses ordinary admission, including when the model failed.
pub async fn execute(
    app: &AppHandle,
    id: &str,
    sequence: Option<u64>,
    confirmation_token: Option<&str>,
    intent_epoch: Option<u64>,
    expected_source: &str,
) -> Result<(), String> {
    let state = app.state::<Host>();
    let epoch = intent_epoch.unwrap_or_else(|| state.tray.cancel_epoch.load(Ordering::Acquire));
    let off = id == "model:off";
    if off || id == "quit" {
        if off && state.tray.emergency_busy.swap(true, Ordering::AcqRel) {
            return Err(crate::i18n::text(
                "Отключение уже выполняется.",
                "Turning off is already in progress.",
            )
            .into());
        }
        cancel_pending_actions(&state);
        let display_ticket = state.tray.display_change.ticket();
        let result = if id == "quit" {
            crate::quit_host(app).await
        } else {
            engine_call(app, "emergency", json!({"session_only":true}))
                .await
                .map(|_| ())
        };
        if result.is_ok() {
            state.tray.display_change.clear(display_ticket);
        }
        if off {
            state.tray.emergency_busy.store(false, Ordering::Release);
            state.tray.invalidate();
            refresh(app).await;
        }
        return result;
    }
    if state.terminal.load(Ordering::Acquire) != 0 {
        return Err(crate::i18n::text(
            "LumaTape закрывается или обновляется.",
            "LumaTape is closing or updating.",
        )
        .into());
    }
    if epoch != state.tray.cancel_epoch.load(Ordering::Acquire) {
        return Err(cancelled().into());
    }
    state.tray.admit_action(epoch)?;
    // Check after acquiring the shared slot: another display action may have
    // completed between our first state read and admission. This includes
    // preparation before the UI has received a confirmation snapshot. Off/quit
    // already crossed the emergency path above.
    if state.tray.display_change.pending() && !crate::display_change::allowed_while_pending(id) {
        state.tray.busy.store(false, Ordering::Release);
        return Err(crate::i18n::text(
            "Сначала оставьте новое разрешение или верните прежнее.",
            "Keep the new resolution or revert it first.",
        )
        .into());
    }
    // Tauri menu setters synchronously wait for the UI thread. A worker
    // holding handles while calling them could deadlock a queued refresh.
    let target = app.clone();
    let _ = app.run_on_main_thread(move || {
        let state = target.state::<Host>();
        if state.tray.action_busy() {
            if let Some(h) = state.tray.handles.lock().unwrap().as_mut() {
                let _ = h.sync_power(None);
                let _ = h.confirm.set_enabled(false);
            }
        }
    });
    let display_ticket = state.tray.display_change.ticket();
    let result = perform(
        app,
        id,
        epoch,
        sequence,
        confirmation_token,
        expected_source,
    )
    .await;
    if result.is_ok() && matches!(id, "confirm" | "model:format:off") {
        state.tray.display_change.clear(display_ticket);
    }
    state.tray.busy.store(false, Ordering::Release);
    if matches!(id, "model:format:system" | "confirm") || display_ticket != 0 {
        // The confirmation clock is already running. The status worker can
        // update the tray independently, without delaying the WebView reply.
        state.tray.invalidate();
    } else {
        refresh(app).await;
    }
    result.map_err(|error| friendly_error(&error))
}

pub async fn settings_data(app: &AppHandle, catalogues: bool) -> Result<Value, String> {
    let state = app.state::<Host>();
    let display_ticket = state.tray.idle_display_ticket();
    let epoch = state.tray.cancel_epoch.load(Ordering::Acquire);
    // Applying a system mode has already enumerated both catalogues. Display
    // the deadline immediately without blocking on another window scan.
    let cached = state.tray.catalogues.latest();
    let data = if let Some(cached) =
        cached.filter(|_| !catalogues || state.tray.display_change.pending())
    {
        let snapshot = engine_call(app, "snapshot", Value::Null).await?;
        Data::build(snapshot, cached)?
    } else {
        read_data(app).await?
    };
    state
        .tray
        .reconcile_display(display_ticket, data.model.confirmation_pending);
    let autostart = state.autostart.status(app);
    let bundled_addon = state
        .engine_directory
        .parent()
        .is_some_and(|root| root.join("add-ons/LumaTape.addon64").is_file());
    Ok(
        json!({"language":crate::i18n::language().code(), "version":env!("CARGO_PKG_VERSION"),
        "model":data.model, "snapshot":data.snapshot, "intent_epoch":epoch, "bundled_addon":bundled_addon,
        "busy":state.tray.action_busy(), "updates":state.updates.status(),
        "autostart":{"enabled":autostart.enabled,"can_toggle":autostart.can_toggle,"reason":autostart.reason}}),
    )
}

async fn confirm(message: String) -> Result<bool, String> {
    tauri::async_runtime::spawn_blocking(move || native_dialog::confirm("LumaTape", &message))
        .await
        .map_err(|e| e.to_string())?
}
async fn show(message: String) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || native_dialog::show_message("LumaTape", &message))
        .await
        .map_err(|e| e.to_string())?
}
async fn copy(text: String) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || native_dialog::write_clipboard(&text))
        .await
        .map_err(|e| e.to_string())?
}
async fn perform(
    app: &AppHandle,
    id: &str,
    epoch: u64,
    sequence: Option<u64>,
    confirmation_token: Option<&str>,
    expected_source: &str,
) -> Result<(), String> {
    if let Some(action) = tray_model::parse_action(id) {
        let system = matches!(&action, Action::Format(method) if method == "system");
        // Arm cancellation before any await. Closing the settings window during
        // preparation must prevent a later display switch without confirmation.
        if system {
            app.state::<Host>().tray.display_change.begin();
        }
        let initial = read_data(app).await?;
        check_intent(app, epoch, sequence, initial.model.emergency_sequence)?;
        check_click_source(&action, expected_source, &initial.model)?;
        let sequence = Some(initial.model.emergency_sequence);
        if system {
            // Build and show before changing display geometry. No countdown is
            // ever hidden in a menu the user has to find after the switch.
            crate::settings::open(app).await?;
        }
        let data = read_data(app).await?;
        check_intent(app, epoch, sequence, data.model.emergency_sequence)?;
        check_click_source(&action, expected_source, &data.model)?;
        check_restore_intent(&action, expected_source, confirmation_token, &data.snapshot)?;
        check_power_intent(&action, data.model.wants_off)?;
        let mutation = tray_model::plan(
            &action,
            &data.snapshot,
            &data.catalogues.sources,
            &data.catalogues.shaders,
        )?;
        let result = engine_call(app, mutation.kind, mutation.payload).await;
        result?;
        return Ok(());
    }
    match id {
        "confirm" => {
            let snapshot = engine_call(app, "snapshot", Value::Null).await?;
            let current = snapshot["emergency_sequence"]
                .as_u64()
                .ok_or_else(cancelled)?;
            check_intent(app, epoch, sequence, current)?;
            let payload = confirmation_payload(confirmation_token, &snapshot)?;
            engine_call(app, "confirm", payload).await?;
        }
        "import" => import(app, epoch, sequence, expected_source).await?,
        crate::vulkan::ACTION => launch_vulkan(app, epoch, sequence).await?,
        "diagnostics" => {
            let data = engine_call(app, "diagnostics", Value::Null).await?;
            copy(serde_json::to_string_pretty(&data).map_err(|e| e.to_string())?).await?;
            show(
                crate::i18n::text(
                    "Диагностика скопирована. Ничего не отправлено.",
                    "Diagnostics copied. Nothing was sent.",
                )
                .into(),
            )
            .await?;
        }
        "testcard" => {
            let state = app.state::<Host>();
            let launched = state
                .testcard
                .launch(&state.engine_directory, &state.terminal)?;
            let _ = launched;
        }
        "hotkey-test" => {
            let before = engine_call(app, "snapshot", Value::Null).await?;
            show(crate::localized!("Нажмите назначенные сочетания, затем OK.\n\nПереключение: {}\nОтключение: {}\nЗарегистрированы в Windows: {}\n\nКоманды действуют по-настоящему: переключение меняет эффект, отключение восстанавливает окно.", "Press the assigned shortcuts, then OK.\n\nToggle: {}\nEmergency off: {}\nRegistered in Windows: {}\n\nThese commands are active: toggle changes the effect, emergency off restores the window.",before["config"]["hotkeys"]["toggle"].as_str().unwrap_or("?"),before["config"]["hotkeys"]["emergency"].as_str().unwrap_or("?"),if before["hotkeys"]["registered"]==true{crate::i18n::text("да", "yes")}else{crate::i18n::text("нет", "no")})).await?;
            let after = engine_call(app, "snapshot", Value::Null).await?;
            show(crate::localized!(
                "Получены команды за время проверки:\nПереключение: {}\nОтключение: {}",
                "Commands received during the test:\nToggle: {}\nEmergency off: {}",
                if before["hotkeys"]["toggle_received"] != after["hotkeys"]["toggle_received"] {
                    crate::i18n::text("да", "yes")
                } else {
                    crate::i18n::text("нет", "no")
                },
                if before["hotkeys"]["emergency_received"] != after["hotkeys"]["emergency_received"]
                {
                    crate::i18n::text("да", "yes")
                } else {
                    crate::i18n::text("нет", "no")
                }
            ))
            .await?;
        }
        "updates" => {
            let previous = app.state::<Host>().updates.status();
            let status = if previous.state == "available" {
                previous
            } else {
                app.state::<Host>().updates.check(app).await?
            };
            if let Some(version) = status.available_version {
                if !status.can_install {
                    let reason=status.reason.unwrap_or_default();
                    show(crate::localized!("Доступна версия {version}.\n\n{reason}", "Version {version} is available.\n\n{reason}")).await?;
                }else if confirm(crate::localized!("Доступна версия {version}. Установить её? Эффект будет отключён, изменения окна восстановлены, приложение завершится.", "Version {version} is available. Install it? The effect will turn off, window changes will be restored, and LumaTape will close.")).await?{
                    let data=read_data(app).await?;
                    check_intent(app,epoch,sequence,data.model.emergency_sequence)?;
                    crate::install_update_host(app,&version,epoch).await?;
                }
            } else {
                show(status.reason.unwrap_or_else(|| {
                    crate::i18n::text("Установлена актуальная версия.", "You are up to date.")
                        .into()
                }))
                .await?;
            }
        }
        "details" => {
            let message = app
                .state::<Host>()
                .tray
                .last_error
                .lock()
                .unwrap()
                .clone()
                .unwrap_or_else(|| crate::i18n::text("Ошибок нет.", "No errors.").into());
            show(message).await?;
        }
        "autostart" => {
            let target = app.clone();
            tauri::async_runtime::spawn_blocking(move || {
                let state = target.state::<Host>();
                if state.terminal.load(Ordering::Acquire) != 0 {
                    return Err(crate::i18n::text(
                        "LumaTape закрывается или обновляется.",
                        "LumaTape is closing or updating.",
                    )
                    .into());
                }
                state.autostart.toggle(&target, &state.terminal).map(|_| ())
            })
            .await
            .map_err(|error| error.to_string())??;
        }
        "about" | "effects-folder" => {
            let target = app.clone();
            let folder = id == "effects-folder";
            tauri::async_runtime::spawn_blocking(move || {
                if target.state::<Host>().terminal.load(Ordering::Acquire) != 0 {
                    return Err(crate::i18n::text(
                        "LumaTape закрывается или обновляется.",
                        "LumaTape is closing or updating.",
                    )
                    .into());
                }
                if folder {
                    crate::links::open_effects_folder(&target)
                } else {
                    crate::links::open_repository(&target)
                }
            })
            .await
            .map_err(|error| error.to_string())??;
        }
        _ => {
            return Err(
                crate::i18n::text("Неизвестная команда меню", "Unknown menu command").into(),
            )
        }
    }
    Ok(())
}
// Keep the game picker behind the native menu. The settings IPC allowlist
// excludes this action and the selected path never goes through the WebView.
async fn launch_vulkan(app: &AppHandle, epoch: u64, sequence: Option<u64>) -> Result<(), String> {
    let before = engine_call(app, "snapshot", Value::Null).await?;
    let current = before["emergency_sequence"]
        .as_u64()
        .ok_or_else(cancelled)?;
    check_intent(app, epoch, sequence, current)?;
    tray_model::check_vulkan(&before["config"])?;
    let path = tauri::async_runtime::spawn_blocking(native_dialog::pick_vulkan_game)
        .await
        .map_err(|e| e.to_string())??;
    let Some(path) = path else { return Ok(()) };
    let after = engine_call(app, "snapshot", Value::Null).await?;
    let latest = after["emergency_sequence"].as_u64().ok_or_else(cancelled)?;
    check_intent(app, epoch, Some(current), latest)?;
    tray_model::check_vulkan(&after["config"])?;
    let app = app.clone();
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<Host>();
        crate::vulkan::launch(&state.engine_directory, &path, || {
            if state.terminal.load(Ordering::Acquire) != 0 {
                return Err(crate::i18n::text(
                    "LumaTape закрывается или обновляется.",
                    "LumaTape is closing or updating.",
                )
                .into());
            }
            check_intent(&app, epoch, Some(current), latest)
        })
    })
    .await
    .map_err(|e| e.to_string())?
}

async fn import(
    app: &AppHandle,
    epoch: u64,
    sequence: Option<u64>,
    expected_source: &str,
) -> Result<(), String> {
    let initial = read_data(app).await?;
    check_intent(app, epoch, sequence, initial.model.emergency_sequence)?;
    let sequence = Some(initial.model.emergency_sequence);
    let source = tauri::async_runtime::spawn_blocking(|| -> Result<Option<String>, String> {
        let Some(path) = native_dialog::pick_shader_file()? else {
            return Ok(None);
        };
        let mut bytes = Vec::new();
        std::fs::File::open(path)
            .map_err(|e| e.to_string())?
            .take(65537)
            .read_to_end(&mut bytes)
            .map_err(|e| e.to_string())?;
        if bytes.len() > 65536 {
            return Err(crate::i18n::text(
                "Файл больше 64 КиБ. Попросите AI сократить код.",
                "The file exceeds 64 KiB. Ask your AI to shorten the code.",
            )
            .into());
        }
        String::from_utf8(bytes).map(Some).map_err(|_| {
            crate::i18n::text(
                "Файл должен быть текстом UTF-8.",
                "The file must contain UTF-8 text.",
            )
            .into()
        })
    })
    .await
    .map_err(|e| e.to_string())??;
    let Some(source) = source else { return Ok(()) };
    let before = read_data(app).await?;
    check_intent(app, epoch, sequence, before.model.emergency_sequence)?;
    let imported = engine_call(app, "shader_import", json!({"source":source})).await?;
    let data = read_data(app).await?;
    check_intent(app, epoch, sequence, data.model.emergency_sequence)?;
    // Keep an imported shader in the library if the original window went
    // away while the picker was open. Never auto-apply to its replacement.
    let needs_game =
        expected_source.is_empty() || selected_source(&data.model.sources) != expected_source;
    let needs_distortion = imported["shader"]["coordinates"] == "warp"
        && data.snapshot["config"]["input_mode"] != "keyboard-gamepad";
    let needs_capture = !tray_model::window_capture(&data.snapshot["config"]);
    if needs_game || needs_distortion || needs_capture {
        let mut message = crate::i18n::text("Эффект добавлен.", "Effect added.").to_owned();
        if needs_capture {
            message.push(' ');
            message.push_str(tray_model::capture_hint());
        }
        if needs_game {
            message.push_str(crate::i18n::text(
                " Выберите окно игры на вкладке «Игра».",
                " Select a game window on the Game tab.",
            ));
        }
        if needs_distortion {
            message.push_str("\n\n");
            message.push_str(crate::tray_model::distortion_hint());
        }
        message.push_str(crate::i18n::text(
            " Затем выберите новый эффект.",
            " Then select the new effect.",
        ));
        show(message).await?;
        return Ok(());
    }
    let shader = imported["shader"]["id"].as_str().ok_or(crate::i18n::text(
        "Движок не вернул идентификатор эффекта",
        "The engine did not return an effect identifier",
    ))?;
    let mutation = tray_model::plan(
        &Action::Shader(shader.into()),
        &data.snapshot,
        &data.catalogues.sources,
        &data.catalogues.shaders,
    )?;
    engine_call(app, mutation.kind, mutation.payload).await?;
    Ok(())
}

#[cfg(test)]
mod display_tests {
    use super::*;

    #[test]
    fn restore_requires_the_shown_display_change_even_if_the_source_is_unchanged() {
        let old = "2026-10-11T00:00:15.523456788Z";
        let new = "2026-10-11T00:00:15.523456789Z";
        let restore = Action::Format("off".into());
        let shown = Action::Source("window:0x11:22:33".into()).id();
        let mut snapshot = json!({"confirmation_deadline":new,"source":{"hwnd":"0x11","pid":22,"process_created":"33","title":"Game"}});
        assert!(check_restore_intent(&restore, &shown, Some(new), &snapshot).is_ok());
        // While Alt+Tab hides the only game, the exact countdown still
        // identifies the display change to undo.
        assert!(check_restore_intent(&restore, "", Some(new), &snapshot).is_ok());
        assert!(check_restore_intent(&restore, &shown, Some(old), &snapshot).is_err());
        assert!(check_restore_intent(&restore, &shown, None, &snapshot).is_err());
        snapshot["confirmation_deadline"] = Value::Null;
        assert!(check_restore_intent(&restore, &shown, Some(new), &snapshot).is_err());
        assert!(check_restore_intent(&restore, &shown, None, &snapshot).is_ok());
        snapshot["source"]["process_created"] = json!("34");
        assert!(check_restore_intent(&restore, &shown, None, &snapshot).is_err());
        snapshot["source"] = Value::Null;
        assert!(check_restore_intent(&restore, &shown, None, &snapshot).is_ok());
    }

    #[test]
    fn commands_during_emergency_cannot_take_the_ordinary_slot() {
        let tray = Controller::new();
        tray.emergency_busy.store(true, Ordering::Release);
        tray.cancel_epoch.fetch_add(1, Ordering::AcqRel);
        assert!(tray.action_busy());
        for epoch in [0, 1] {
            assert!(tray.admit_action(epoch).is_err());
            assert!(!tray.busy.load(Ordering::Acquire));
        }
        tray.emergency_busy.store(false, Ordering::Release);
        assert!(tray.admit_action(0).is_err());
        assert!(!tray.action_busy());
        assert!(tray.admit_action(1).is_ok());
        assert!(tray.admit_action(1).is_err());
        assert!(tray.action_busy());
    }

    #[test]
    fn tray_refresh_releases_a_timed_out_change_without_a_webview_poll() {
        let tray = Controller::new();
        let active = tray.display_change.begin();
        let ticket = tray.idle_display_ticket();
        assert_eq!(ticket, active);
        tray.reconcile_display(ticket, true);
        assert!(tray.display_change.pending());
        tray.reconcile_display(tray.idle_display_ticket(), false);
        assert!(!tray.display_change.pending());
    }

    #[test]
    fn snapshots_during_preparation_or_before_a_new_switch_cannot_clear_it() {
        let tray = Controller::new();
        let old = tray.display_change.begin();
        let delayed = tray.idle_display_ticket();
        tray.display_change.clear(old);
        tray.busy.store(true, Ordering::Release);
        let current = tray.display_change.begin();
        let preparing = tray.idle_display_ticket();
        tray.busy.store(false, Ordering::Release);
        tray.reconcile_display(delayed, false);
        tray.reconcile_display(preparing, false);
        assert_eq!(tray.display_change.ticket(), current);
        let reading = tray.idle_display_ticket();
        tray.busy.store(true, Ordering::Release);
        tray.reconcile_display(reading, false);
        assert_eq!(tray.display_change.ticket(), current);
    }

    #[test]
    fn keep_requires_the_shown_deadline_and_passes_it_to_the_engine() {
        let token = "2026-10-11T00:00:15.523456789Z";
        let snapshot = json!({"confirmation_deadline": token});
        assert_eq!(
            confirmation_payload(Some(token), &snapshot).unwrap(),
            snapshot
        );
        for stale in [None, Some(""), Some("2026-10-11T00:00:15.523456788Z")] {
            assert!(confirmation_payload(stale, &snapshot).is_err());
        }
        for closed in [json!({}), json!({"confirmation_deadline":null})] {
            assert!(confirmation_payload(None, &closed).is_err());
            assert!(confirmation_payload(Some(token), &closed).is_err());
        }
    }
}

#[cfg(test)]
mod power_tests {
    use super::*;

    #[test]
    fn a_stale_click_cannot_start_or_resize_a_different_window_with_the_same_title() {
        let window = |key: &str| Entry {
            id: Action::Source(key.into()).id(),
            label: "Game".into(),
            enabled: true,
            checked: Some(true),
        };
        let shown = [window("window:0x11:22:33")];
        let expected = selected_source(&shown);
        for action in [
            Action::Power,
            Action::Fullscreen(true),
            Action::Fullscreen(false),
            Action::Format("window".into()),
            Action::Format("system".into()),
            Action::Shape("convex".into()),
            Action::Framing("fit43".into()),
            Action::Preset("VHS Tape".into()),
        ] {
            assert!(check_source_intent(&action, expected, &shown).is_ok());
            for other in ["window:0x12:22:33", "window:0x11:22:44"] {
                assert!(check_source_intent(&action, expected, &[window(other)]).is_err());
            }
            assert!(check_source_intent(&action, expected, &[]).is_err());
            assert!(check_source_intent(&action, "", &shown).is_err());
        }
        assert!(check_source_intent(&Action::Power, "", &[]).is_err());
        assert!(check_source_intent(&Action::Fullscreen(true), "", &[]).is_err());
        assert!(check_source_intent(&Action::Fullscreen(false), "", &[]).is_err());
        assert!(check_source_intent(&Action::Format("window".into()), "", &[]).is_err());
        assert!(check_source_intent(&Action::Format("system".into()), "", &[]).is_err());
        assert!(check_source_intent(&Action::Preset("VHS Tape".into()), "", &[]).is_ok());
    }

    #[test]
    fn delayed_restore_cannot_resize_a_different_window() {
        let other = Entry {
            id: Action::Source("window:0x12:22:33".into()).id(),
            label: "Game".into(),
            enabled: true,
            checked: Some(true),
        };
        let restore = Action::Format("off".into());
        let shown = Action::Source("window:0x11:22:33".into()).id();
        assert!(check_source_intent(&restore, &shown, std::slice::from_ref(&other)).is_err());
        assert!(check_source_intent(&restore, "", std::slice::from_ref(&other)).is_err());
        assert!(check_source_intent(&restore, &other.id, std::slice::from_ref(&other)).is_ok());
    }

    #[test]
    fn changing_source_or_restoring_remains_possible_when_the_old_window_disappears() {
        for action in [
            Action::Off,
            Action::Source("window:0x12:22:33".into()),
            Action::Format("off".into()),
            Action::Hotkeys("compact".into()),
        ] {
            assert!(check_source_intent(&action, "previous-window", &[]).is_ok());
        }
    }

    #[test]
    fn a_late_tray_poll_cannot_undo_a_manual_settings_refresh() {
        let cache = CatalogueCache::default();
        let read = |name| {
            Arc::new(Catalogues {
                order: cache.begin(),
                sources: json!({"windows":[name]}),
                shaders: json!({"items":[name]}),
            })
        };
        assert!(cache.latest().is_none());
        let background = read("old");
        let manual = read("new");
        cache.publish(&manual);
        cache.publish(&background);
        let current = cache.latest().unwrap();
        assert_eq!(current.sources["windows"][0], "new");
        assert_eq!(current.shaders["items"][0], "new");
        let next = read("next");
        cache.publish(&next);
        assert!(Arc::ptr_eq(&cache.latest().unwrap(), &next));
    }

    #[test]
    fn only_a_native_toggle_uses_the_rendered_off_state_or_pending_work() {
        for wants_off in [false, true] {
            for busy in [false, true] {
                assert_eq!(
                    clicked_action(TRAY_POWER_ID, wants_off, busy),
                    if wants_off || busy {
                        "model:off"
                    } else {
                        "model:power"
                    }
                );
                for id in ["model:power", "model:off", "model:format:off", "confirm"] {
                    assert_eq!(clicked_action(id, wants_off, busy), id);
                }
            }
        }
    }

    #[test]
    fn start_cannot_toggle_off_an_effect_enabled_since_the_click() {
        let click = clicked_action(TRAY_POWER_ID, false, false);
        let action = tray_model::parse_action(click).unwrap();
        assert!(check_power_intent(&action, false).is_ok());
        assert!(check_power_intent(&action, true).is_err());
        assert!(check_power_intent(&Action::Off, true).is_ok());
    }
}

#[cfg(test)]
mod update_menu_tests {
    use super::update_menu;
    use crate::i18n::{with_language, Language};

    #[test]
    fn update_menu_preserves_state_and_portable_boundary_in_both_languages() {
        for language in [Language::Ru, Language::En] {
            with_language(language, || {
                let mut status = crate::updater::Updater::new().status();
                status.state = "available".into();
                status.available_version = Some("0.4.0".into());
                status.can_install = false;
                let (portable, enabled) = update_menu(&status);
                assert!(enabled && portable.contains("0.4.0"));
                status.can_install = true;
                assert_ne!(portable, update_menu(&status).0);
                for state in ["checking", "downloading", "installing"] {
                    status.state = state.into();
                    assert!(!update_menu(&status).1, "{state}");
                }
                status.state = "downloading".into();
                status.downloaded_bytes = 2 * 1_048_576;
                status.total_bytes = None;
                let unknown_total = update_menu(&status).0;
                assert!(unknown_total.contains("2.0"));
                assert!(!unknown_total.contains('/'));
                status.total_bytes = Some(4 * 1_048_576);
                assert!(update_menu(&status).0.contains("2.0 / 4.0"));
                status.state = "error".into();
                let failure = update_menu(&status);
                assert!(failure.1);
                status.state = "unconfigured".into();
                let unconfigured = update_menu(&status);
                assert!(unconfigured.1);
                assert_ne!(failure.0, unconfigured.0);
                assert!(!unconfigured.0.contains("0.4.0"));
            });
        }
    }
}
