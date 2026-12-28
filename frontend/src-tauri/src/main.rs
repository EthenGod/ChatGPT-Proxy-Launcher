#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod bootstrap;
mod bridge;
#[cfg(test)]
#[path = "../../../tests/rust/embedded_assets.rs"]
mod embedded_assets;
#[cfg(feature = "test-harness")]
mod harness;
mod jobs;
mod mcp_proxy;
mod model;
#[cfg(test)]
#[path = "../../../tests/rust/verification_settings.rs"]
mod verification_settings_tests;

use model::{
    Action, BridgeError, Detection, Options, PreferenceResult, ProgramList, SaveResult, Selection,
    Snapshot, Validation,
};
use serde::de::DeserializeOwned;
use std::sync::Arc;
use tauri::{Emitter, Manager};
use windows_sys::Win32::Foundation::{ERROR_ACCESS_DENIED, ERROR_INVALID_HANDLE};

type NativeState = Arc<jobs::NativeJobs>;
// One subscription per WebView, including across page reloads.
type RendererWatch = std::sync::OnceLock<Result<(), String>>;

async fn action<T: DeserializeOwned + Send + 'static>(
    state: &NativeState,
    command: Action,
    request: impl serde::Serialize + Send + 'static,
    owner: usize,
) -> Result<T, BridgeError> {
    // The visual prototype can never write real or isolated deployment data.
    if cfg!(feature = "ui-prototype") {
        return Err(BridgeError::native(ERROR_ACCESS_DENIED));
    }
    state
        .run(move |paths| {
            #[cfg(feature = "test-harness")]
            harness::record_action(command);
            bridge::action(command, &request, paths, owner).1
        })
        .await
}
#[tauri::command]
async fn read_setup_state(state: tauri::State<'_, NativeState>) -> Result<Snapshot, BridgeError> {
    if cfg!(feature = "program-sample") {
        return Err(BridgeError::native(ERROR_ACCESS_DENIED));
    }
    state
        .run(|paths| {
            let mut snapshot = bridge::read_state(paths)?;
            if !cfg!(feature = "ui-prototype") {
                snapshot.mcp = Some(mcp_proxy::status(&mcp_home()).unwrap_or_default());
            }
            #[cfg(feature = "test-harness")]
            harness::record_read(&snapshot);
            Ok(snapshot)
        })
        .await
}
#[tauri::command]
async fn validate_setup(
    state: tauri::State<'_, NativeState>,
    options: Options,
) -> Result<Validation, BridgeError> {
    action(&state, Action::Validate, options, 0).await
}
#[tauri::command]
async fn detect_setup_port(
    state: tauri::State<'_, NativeState>,
    protocol: String,
    host: String,
) -> Result<Detection, BridgeError> {
    action(
        &state,
        Action::Detect,
        serde_json::json!({"protocol":protocol,"host":host}),
        0,
    )
    .await
}
#[tauri::command]
async fn save_setup(
    state: tauri::State<'_, NativeState>,
    options: Options,
    mcp: Option<model::McpSettings>,
) -> Result<SaveResult, BridgeError> {
    if cfg!(feature = "ui-prototype") {
        return Err(BridgeError::native(ERROR_ACCESS_DENIED));
    }
    state
        .run(move |paths| {
            #[cfg(feature = "test-harness")]
            harness::record_action(Action::Save);
            Ok(match mcp {
                Some(settings) => mcp_proxy::save(&mcp_home(), settings, options, paths),
                None => bridge::save(options, paths),
            })
        })
        .await
}
fn owner(window: &tauri::WebviewWindow) -> Result<usize, BridgeError> {
    if window.label() != "main" {
        return Err(BridgeError::native(ERROR_ACCESS_DENIED));
    }
    window
        .hwnd()
        .map(|hwnd| hwnd.0 as usize)
        .map_err(|_| BridgeError::native(ERROR_INVALID_HANDLE))
}
#[tauri::command]
async fn choose_setup_directory(
    state: tauri::State<'_, NativeState>,
    window: tauri::WebviewWindow,
    initial: String,
) -> Result<Selection, BridgeError> {
    action(
        &state,
        Action::Directory,
        serde_json::json!({"initial":initial}),
        owner(&window)?,
    )
    .await
}
#[tauri::command]
async fn add_setup_program(
    state: tauri::State<'_, NativeState>,
    window: tauri::WebviewWindow,
) -> Result<Selection, BridgeError> {
    action(
        &state,
        Action::AddProgram,
        serde_json::json!({}),
        owner(&window)?,
    )
    .await
}
#[tauri::command]
async fn configure_chatroute(
    state: tauri::State<'_, NativeState>,
    remove: bool,
    port: u16,
    rtc: bool,
    quic: bool,
) -> Result<(), BridgeError> {
    let _: serde_json::Value = action(
        &state,
        Action::ChatRoute,
        serde_json::json!({"remove":remove,"port":port,"rtc":rtc,"quic":quic}),
        0,
    )
    .await?;
    Ok(())
}
#[tauri::command]
async fn list_setup_programs(
    state: tauri::State<'_, NativeState>,
) -> Result<ProgramList, BridgeError> {
    action(&state, Action::ListPrograms, serde_json::json!({}), 0).await
}
#[tauri::command]
async fn verify_program_source(
    candidates: Vec<serde_json::Value>,
    fresh: bool,
    review: Option<String>,
) -> Result<serde_json::Value, BridgeError> {
    // No UI handles or setup writes. Never queue network work ahead of a save or a close.
    static CHECK: std::sync::Mutex<()> = std::sync::Mutex::new(());
    static REVIEW: std::sync::Mutex<()> = std::sync::Mutex::new(());
    if candidates.is_empty()
        || candidates.len() > 128
        || cfg!(any(
            feature = "test-harness",
            feature = "ui-prototype",
            feature = "program-sample"
        ))
    {
        return Err(BridgeError::native(ERROR_ACCESS_DENIED));
    }
    tokio::task::spawn_blocking(move || {
        let guard = if review.is_some() { &REVIEW } else { &CHECK };
        let Ok(_guard) = guard.try_lock() else {
            return Ok(serde_json::json!({"status":"offline"}));
        };
        bridge::action(
            Action::ListPrograms,
            &serde_json::json!({"candidates":candidates,"fresh":fresh,"review":review.unwrap_or_default()}),
            None,
            0,
        )
        .1
    })
    .await
    .map_err(|_| BridgeError::native(ERROR_ACCESS_DENIED))?
}
#[tauri::command]
async fn verification_settings(
    state: tauri::State<'_, NativeState>,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    if cfg!(feature = "test-harness") {
        return action(&state, Action::Verification, request, 0).await;
    }
    run_verification(&state, request, |request, paths| {
        bridge::action(Action::Verification, request, paths, 0).1
    })
    .await
}

async fn run_verification(
    state: &NativeState,
    request: serde_json::Value,
    execute: impl FnOnce(&serde_json::Value, Option<&[u8]>) -> Result<serde_json::Value, BridgeError>
        + Send
        + 'static,
) -> Result<serde_json::Value, BridgeError> {
    // Local changes must finish even if the renderer exits. Only the network
    // probe runs independently so a save or clear can invalidate prior checks.
    if request["action"] != "test" {
        return state.run(move |paths| execute(&request, paths)).await;
    }
    static TEST: std::sync::Mutex<()> = std::sync::Mutex::new(());
    tokio::task::spawn_blocking(move || {
        let _test = TEST
            .try_lock()
            .map_err(|_| BridgeError::native(ERROR_ACCESS_DENIED))?;
        execute(&request, None)
    })
    .await
    .map_err(|_| BridgeError::native(ERROR_ACCESS_DENIED))?
}
#[tauri::command]
async fn query_update(request: serde_json::Value) -> Result<serde_json::Value, BridgeError> {
    if cfg!(any(
        feature = "test-harness",
        feature = "ui-prototype",
        feature = "program-sample"
    )) {
        // Exercise channel selection in the isolated WebView without writing real preferences.
        use std::sync::atomic::{AtomicBool, Ordering};
        static PREVIEW: AtomicBool = AtomicBool::new(false);
        if let Some(value) = request.get("preview").and_then(serde_json::Value::as_bool) {
            PREVIEW.store(value, Ordering::Relaxed);
        }
        return Ok(serde_json::json!({"status":"ok","preview":PREVIEW.load(Ordering::Relaxed)}));
    }
    // Network IO never holds the settings worker or the close permit.
    static CHECK: std::sync::Mutex<()> = std::sync::Mutex::new(());
    tokio::task::spawn_blocking(move || {
        let _guard = CHECK
            .try_lock()
            .map_err(|_| BridgeError::native(ERROR_ACCESS_DENIED))?;
        bridge::action(Action::QueryUpdate, &request, None, 0).1
    })
    .await
    .map_err(|_| BridgeError::native(ERROR_ACCESS_DENIED))?
}
#[tauri::command]
async fn local_update(
    state: tauri::State<'_, NativeState>,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    action(&state, Action::LocalUpdate, request, 0).await
}
#[tauri::command]
async fn program_settings(
    state: tauri::State<'_, NativeState>,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    action(&state, Action::ProgramSettings, request, 0).await
}
#[tauri::command]
async fn choose_setting_file(
    state: tauri::State<'_, NativeState>,
    window: tauri::WebviewWindow,
) -> Result<serde_json::Value, BridgeError> {
    action(
        &state,
        Action::SettingFile,
        serde_json::json!({}),
        owner(&window)?,
    )
    .await
}
#[tauri::command]
async fn set_program_enabled(
    state: tauri::State<'_, NativeState>,
    key: String,
    revision: String,
    enabled: bool,
) -> Result<(), BridgeError> {
    let _: serde_json::Value = action(
        &state,
        Action::SetProgramEnabled,
        serde_json::json!({"key":key,"revision":revision,"enabled":enabled}),
        0,
    )
    .await?;
    Ok(())
}
#[derive(serde::Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct SourceProof {
    candidate: String,
    source_proof: String,
}
#[tauri::command]
async fn open_program_link(
    state: tauri::State<'_, NativeState>,
    window: tauri::WebviewWindow,
    id: String,
    field: String,
    url: String,
    require_verified: bool,
    proof: Option<SourceProof>,
) -> Result<(), BridgeError> {
    let mut request =
        serde_json::json!({"id":id,"field":field,"url":url,"requireVerified":require_verified});
    if let Some(proof) = proof {
        request["candidate"] = proof.candidate.into();
        request["sourceProof"] = proof.source_proof.into();
    }
    let _: serde_json::Value =
        action(&state, Action::OpenProgramLink, request, owner(&window)?).await?;
    Ok(())
}
#[tauri::command]
async fn setup_feedback(
    state: tauri::State<'_, NativeState>,
    operation: String,
) -> Result<serde_json::Value, BridgeError> {
    action(
        &state,
        Action::Feedback,
        serde_json::json!({"operation":operation}),
        0,
    )
    .await
}
#[tauri::command]
async fn open_setup_location(
    state: tauri::State<'_, NativeState>,
    window: tauri::WebviewWindow,
    location: String,
) -> Result<(), BridgeError> {
    let _: serde_json::Value = action(
        &state,
        Action::OpenLocation,
        serde_json::json!({"location":location}),
        owner(&window)?,
    )
    .await?;
    Ok(())
}
#[tauri::command]
async fn set_setup_preferences(
    state: tauri::State<'_, NativeState>,
    dark: bool,
    language: String,
) -> Result<PreferenceResult, BridgeError> {
    action(
        &state,
        Action::Preferences,
        serde_json::json!({"dark":dark,"language":language}),
        0,
    )
    .await
}
fn watch_renderer(view: tauri::webview::PlatformWebview, jobs: NativeState) -> Result<(), String> {
    use webview2_com::Microsoft::Web::WebView2::Win32::{
        COREWEBVIEW2_PROCESS_FAILED_KIND, COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED,
        COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED,
    };
    let handler = webview2_com::ProcessFailedEventHandler::create(Box::new(move |_, args| {
        if let Some(args) = args {
            let mut kind = COREWEBVIEW2_PROCESS_FAILED_KIND::default();
            unsafe { args.ProcessFailedKind(&mut kind)? };
            if matches!(
                kind,
                COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED
                    | COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED
            ) {
                jobs.renderer_exited();
            }
        }
        Ok(())
    }));
    // The WebView owns the handler until it is destroyed. The handler only retains the job queue.
    let mut token = 0;
    unsafe {
        view.controller()
            .CoreWebView2()
            .and_then(|web| web.add_ProcessFailed(&handler, &mut token))
    }
    .map_err(|error| error.to_string())
}

#[tauri::command]
async fn set_setup_appearance(window: tauri::WebviewWindow, dark: bool) -> Result<(), String> {
    if window.label() != "main" {
        return Err("unexpected-window".into());
    }
    let (theme, gray) = if dark {
        (tauri::Theme::Dark, 0x11)
    } else {
        (tauri::Theme::Light, 0xfc)
    };
    // Both backgrounds can show during a resize. Update them even if setting the title bar fails.
    let title = window.set_theme(Some(theme));
    let background = window.set_background_color(Some(tauri::window::Color(gray, gray, gray, 255)));
    title.and(background).map_err(|error| error.to_string())
}

#[tauri::command]
async fn setup_window_ready(
    window: tauri::WebviewWindow,
    state: tauri::State<'_, NativeState>,
) -> Result<(), String> {
    if window.label() != "main" {
        return Err("unexpected-window".into());
    }
    let jobs = Arc::clone(state.inner());
    let main = window.clone();
    let (send, received) = tokio::sync::oneshot::channel();
    window
        .with_webview(move |view| {
            let installed = main.state::<RendererWatch>();
            let ready = installed
                .get_or_init(|| watch_renderer(view, Arc::clone(&jobs)))
                .clone()
                .and_then(|_| {
                    jobs.listener_ready()
                        .then_some(())
                        .ok_or_else(|| "page-unavailable".into())
                });
            #[cfg(feature = "test-harness")]
            if ready.is_ok() {
                harness::mark_ready();
            }
            let _ = send.send(ready);
        })
        .map_err(|error| error.to_string())?;
    received.await.map_err(|error| error.to_string())?
}
#[tauri::command]
async fn close_setup_window(
    window: tauri::WebviewWindow,
    state: tauri::State<'_, NativeState>,
) -> Result<(), String> {
    if window.label() != "main" {
        return Err("unexpected-window".into());
    }
    if !state.try_close() {
        return Err("busy".into());
    }
    #[cfg(feature = "test-harness")]
    harness::record_close(true);
    if let Err(error) = window.close() {
        state.reopen();
        return Err(error.to_string());
    }
    Ok(())
}

fn mcp_home() -> std::path::PathBuf {
    #[cfg(feature = "test-harness")]
    return harness::root().to_owned();
    #[cfg(not(feature = "test-harness"))]
    std::env::var_os("CODEX_HOME")
        .filter(|v| !v.is_empty())
        .map(std::path::PathBuf::from)
        .or_else(|| std::env::home_dir().map(|p| p.join(".codex")))
        .unwrap_or_default()
}

fn main() {
    let tail = bootstrap::current_command_tail();
    if cfg!(feature = "program-sample") {
        if !tail.is_empty() {
            std::process::exit(2);
        }
    } else {
        bridge::initialize();
    }
    if std::env::args_os().nth(1).as_deref() == Some(std::ffi::OsStr::new("--mcp-proxy")) {
        let home = mcp_home();
        let args: std::result::Result<Vec<_>, _> = std::env::args_os()
            .skip(2)
            .map(|x| x.into_string())
            .collect();
        let code = args
            .map_err(|_| 20)
            .and_then(|args| mcp_proxy::execute(&home, &args));
        std::process::exit(code.unwrap_or_else(|e| e));
    }
    #[cfg(not(feature = "test-harness"))]
    let paths: Option<Vec<u8>> = None;
    #[cfg(feature = "test-harness")]
    let paths = Some(harness::paths());
    let compatibility = bootstrap::is_compatibility(&tail);
    // Same binary and CLI contract. Do this before constructing ANY Tauri state,
    // checking WebView2, creating a window, or acquiring a GUI instance lock.
    if !tail.is_empty() && !compatibility {
        std::process::exit(bridge::headless(&tail, paths.as_deref()));
    }
    #[cfg(not(feature = "test-harness"))]
    let window_class = String::from("ChatGPTLauncherSetup");
    #[cfg(feature = "test-harness")]
    let window_class = harness::window_class();
    let _gui_instance = match bridge::acquire_gui(&window_class) {
        Ok(Some(handle)) => handle,
        Ok(None) => return,
        Err(code) => {
            bridge::bootstrap_error(compatibility);
            std::process::exit(code as i32);
        }
    };
    if compatibility {
        run_compatibility(paths.as_deref(), &window_class);
    }
    if tauri::webview_version().is_err() {
        if cfg!(feature = "program-sample") {
            bridge::initialize();
            bridge::bootstrap_error(false);
            std::process::exit(1);
        }
        run_compatibility(paths.as_deref(), &window_class);
    }
    #[cfg(feature = "test-harness")]
    let profile = {
        harness::mark("gui-entered");
        harness::webview_profile().unwrap_or_else(|_| {
            bridge::bootstrap_error(false);
            std::process::exit(1);
        })
    };
    // Native operations are serialized. Two async workers can serve IPC without scaling with CPU count.
    let Ok(runtime) = tokio::runtime::Builder::new_multi_thread()
        .worker_threads(2)
        .enable_all()
        .build()
    else {
        bridge::bootstrap_error(false);
        std::process::exit(1);
    };
    tauri::async_runtime::set(runtime.handle().clone());
    let context = tauri::generate_context!();
    let result = tauri::Builder::default()
        .manage(Arc::new(jobs::NativeJobs::new(paths)))
        .manage(RendererWatch::new())
        .setup(move |app| {
            let config = &app.config().app.windows[0];
            #[cfg(feature = "ui-prototype")]
            let config = &{
                let mut config = config.clone();
                let page = if cfg!(feature = "program-sample") {
                    "prototype.html?scenario=programs"
                } else {
                    "prototype.html"
                };
                config.url = tauri::WebviewUrl::App(page.into());
                config.height = 760.0;
                config
            };
            let result =
                tauri::WebviewWindowBuilder::from_config(app, config).and_then(|builder| {
                    // Config dataDirectory is relative to AppData. The builder
                    // is required for an absolute, fully isolated test profile.
                    #[cfg(feature = "test-harness")]
                    let builder = builder.data_directory(profile);
                    #[cfg(all(feature = "test-harness", not(feature = "ui-prototype")))]
                    let builder =
                        if std::env::var_os("CHATGPT_SETUP_TEST_OVERSIZED_WINDOW").is_some() {
                            builder.inner_size(12000.0, 12000.0)
                        } else {
                            builder
                        };
                    builder
                        .window_classname(window_class)
                        .on_navigation(bootstrap::allows_navigation)
                        .on_page_load(|window, payload| {
                            if matches!(payload.event(), tauri::webview::PageLoadEvent::Started) {
                                window.state::<NativeState>().page_started();
                            }
                        })
                        .build()
                });
            if result.is_err() {
                bridge::bootstrap_error(false);
                // A failed first window may never run queued exit events.
                // No bridge worker has started at this point.
                std::process::exit(1);
            }
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            read_setup_state,
            setup_window_ready,
            set_setup_appearance,
            close_setup_window,
            validate_setup,
            detect_setup_port,
            save_setup,
            choose_setup_directory,
            add_setup_program,
            list_setup_programs,
            verify_program_source,
            verification_settings,
            open_program_link,
            set_program_enabled,
            query_update,
            local_update,
            program_settings,
            choose_setting_file,
            configure_chatroute,
            setup_feedback,
            open_setup_location,
            set_setup_preferences
        ])
        .on_window_event(|window, event| {
            if let tauri::WindowEvent::CloseRequested { api, .. } = event {
                let state = window.state::<NativeState>();
                if !state.allow_native_close() {
                    api.prevent_close();
                    #[cfg(feature = "test-harness")]
                    harness::record_close(false);
                    let request_window = window.clone();
                    tauri::async_runtime::spawn(async move {
                        let _ = request_window.emit("setup-close-requested", ());
                    });
                }
            }
        })
        .run(context);
    if result.is_err() {
        bridge::bootstrap_error(false);
        std::process::exit(1);
    }
}

fn run_compatibility(paths: Option<&[u8]>, window_class: &str) -> ! {
    #[cfg(feature = "test-harness")]
    harness::mark("compatibility-entered");
    let code = bridge::compatibility(paths, window_class);
    if code != 0 {
        bridge::bootstrap_error(true);
    }
    std::process::exit(code);
}
