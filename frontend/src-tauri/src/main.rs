#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod bootstrap;
#[cfg(test)]
#[path = "../../../tests/rust/embedded_assets.rs"]
mod embedded_assets;

use launcher_setup_core as setup_core;
#[cfg(feature = "test-harness")]
use setup_core::harness;
use setup_core::model::{
    self, BridgeError, Detection, Options, PreferenceResult, ProgramList, SaveResult, Selection,
    Snapshot, Validation,
};
use setup_core::{
    entry,
    service::{self, SourceCandidate, SourceProof},
    CloseRequest, NativeState,
};
use std::num::NonZeroUsize;
use std::sync::Arc;
use tauri::{Emitter, Manager};
use windows_sys::Win32::Foundation::{ERROR_ACCESS_DENIED, ERROR_INVALID_HANDLE};

const _: () = {
    assert!(!entry::HOST_CONTRACT);
    assert!(setup_core::ISOLATED == cfg!(feature = "test-harness"));
    assert!(setup_core::PROTOTYPE == cfg!(feature = "ui-prototype"));
    assert!(setup_core::SAMPLE == cfg!(feature = "program-sample"));
};

// One subscription per WebView, including across page reloads.
type RendererWatch = std::sync::OnceLock<Result<(), String>>;

fn owner(window: &tauri::WebviewWindow) -> Result<NonZeroUsize, BridgeError> {
    if window.label() != "main" {
        return Err(BridgeError::native(ERROR_ACCESS_DENIED));
    }
    window
        .hwnd()
        .ok()
        .and_then(|hwnd| NonZeroUsize::new(hwnd.0 as usize))
        .ok_or_else(|| BridgeError::native(ERROR_INVALID_HANDLE))
}

#[tauri::command]
async fn read_setup_state(state: tauri::State<'_, NativeState>) -> Result<Snapshot, BridgeError> {
    service::read_setup_state(state.inner()).await
}

#[tauri::command]
async fn validate_setup(
    state: tauri::State<'_, NativeState>,
    options: Options,
) -> Result<Validation, BridgeError> {
    service::validate_setup(state.inner(), options).await
}

#[tauri::command]
async fn detect_setup_port(
    state: tauri::State<'_, NativeState>,
    protocol: String,
    host: String,
) -> Result<Detection, BridgeError> {
    service::detect_setup_port(state.inner(), protocol, host).await
}

#[tauri::command]
async fn save_setup(
    state: tauri::State<'_, NativeState>,
    options: Options,
    mcp: Option<model::McpSettings>,
) -> Result<SaveResult, BridgeError> {
    service::save_setup(state.inner(), options, mcp).await
}

#[tauri::command]
async fn choose_setup_directory(
    state: tauri::State<'_, NativeState>,
    window: tauri::WebviewWindow,
    initial: String,
) -> Result<Selection, BridgeError> {
    service::choose_setup_directory(state.inner(), owner(&window)?, initial).await
}

#[tauri::command]
async fn add_setup_program(
    state: tauri::State<'_, NativeState>,
    window: tauri::WebviewWindow,
) -> Result<Selection, BridgeError> {
    service::add_setup_program(state.inner(), owner(&window)?).await
}

#[tauri::command]
async fn configure_chatroute(
    state: tauri::State<'_, NativeState>,
    remove: bool,
    port: u16,
    rtc: bool,
    quic: bool,
    udp_route: Option<String>,
) -> Result<(), BridgeError> {
    service::configure_chatroute(state.inner(), remove, port, rtc, quic, udp_route).await
}

#[tauri::command]
async fn chatroute_nodes(
    state: tauri::State<'_, NativeState>,
) -> Result<serde_json::Value, BridgeError> {
    service::chatroute_nodes(state.inner()).await
}

#[tauri::command]
async fn test_chatroute_udp(
    state: tauri::State<'_, NativeState>,
    port: u16,
    udp_route: String,
) -> Result<serde_json::Value, BridgeError> {
    service::test_chatroute_udp(state.inner(), port, udp_route).await
}

#[tauri::command]
async fn list_setup_programs(
    state: tauri::State<'_, NativeState>,
) -> Result<ProgramList, BridgeError> {
    service::list_setup_programs(state.inner()).await
}

#[tauri::command]
async fn verify_program_source(
    state: tauri::State<'_, NativeState>,
    candidates: Vec<SourceCandidate>,
    fresh: bool,
    review: Option<String>,
) -> Result<serde_json::Value, BridgeError> {
    service::verify_program_source(state.inner(), candidates, fresh, review).await
}

#[tauri::command]
async fn verification_settings(
    state: tauri::State<'_, NativeState>,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    service::verification_settings(state.inner(), request).await
}

#[tauri::command]
async fn query_update(
    state: tauri::State<'_, NativeState>,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    service::query_update(state.inner(), request).await
}

#[tauri::command]
async fn local_update(
    state: tauri::State<'_, NativeState>,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    service::local_update(state.inner(), request).await
}

#[tauri::command]
async fn program_settings(
    state: tauri::State<'_, NativeState>,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    service::program_settings(state.inner(), request).await
}

#[tauri::command]
async fn choose_setting_file(
    state: tauri::State<'_, NativeState>,
    window: tauri::WebviewWindow,
) -> Result<serde_json::Value, BridgeError> {
    service::choose_setting_file(state.inner(), owner(&window)?).await
}

#[tauri::command]
async fn set_program_enabled(
    state: tauri::State<'_, NativeState>,
    key: String,
    revision: String,
    enabled: bool,
) -> Result<(), BridgeError> {
    service::set_program_enabled(state.inner(), key, revision, enabled).await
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
    service::open_program_link(
        state.inner(),
        owner(&window)?,
        id,
        field,
        url,
        require_verified,
        proof,
    )
    .await
}

#[tauri::command]
async fn setup_feedback(
    state: tauri::State<'_, NativeState>,
    operation: String,
) -> Result<serde_json::Value, BridgeError> {
    service::setup_feedback(state.inner(), operation).await
}

#[tauri::command]
async fn open_setup_location(
    state: tauri::State<'_, NativeState>,
    window: tauri::WebviewWindow,
    location: String,
) -> Result<(), BridgeError> {
    service::open_setup_location(state.inner(), owner(&window)?, location).await
}

#[tauri::command]
async fn set_setup_preferences(
    state: tauri::State<'_, NativeState>,
    dark: bool,
    language: String,
) -> Result<PreferenceResult, BridgeError> {
    service::set_setup_preferences(state.inner(), dark, language).await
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

fn main() {
    let Some(instance) = entry::start() else {
        return;
    };
    if tauri::webview_version().is_err() {
        instance.fallback();
    }
    #[cfg(feature = "test-harness")]
    let profile = {
        harness::mark("gui-entered");
        harness::webview_profile().unwrap_or_else(|_| {
            entry::startup_error();
        })
    };
    // Native operations are serialized. Two async workers can serve IPC without scaling with CPU count.
    let Ok(runtime) = tokio::runtime::Builder::new_multi_thread()
        .worker_threads(2)
        .enable_all()
        .build()
    else {
        entry::startup_error();
    };
    let session = instance.bind(runtime.handle());
    let window_class = session.window_class;
    tauri::async_runtime::set(runtime.handle().clone());
    let context = tauri::generate_context!();
    let result = tauri::Builder::default()
        .manage(session.state)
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
                // A failed first window may never run queued exit events.
                // No bridge worker has started at this point.
                entry::startup_error();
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
            chatroute_nodes,
            test_chatroute_udp,
            setup_feedback,
            open_setup_location,
            set_setup_preferences
        ])
        .on_window_event(|window, event| {
            if let tauri::WindowEvent::CloseRequested { api, .. } = event {
                let state = window.state::<NativeState>();
                let action = state.native_close();
                if matches!(action, CloseRequest::Allow) {
                    return;
                }
                api.prevent_close();
                #[cfg(feature = "test-harness")]
                harness::record_close(false);
                if matches!(action, CloseRequest::AlreadyPending) {
                    return;
                }
                let request_window = window.clone();
                tauri::async_runtime::spawn(async move {
                    match action {
                        CloseRequest::AfterWork(ready) => {
                            if ready.await.is_ok() {
                                let _ = request_window.close();
                            }
                        }
                        CloseRequest::AskPage => {
                            let _ = request_window.emit("setup-close-requested", ());
                        }
                        _ => {}
                    }
                });
            }
        })
        .run(context);
    if result.is_err() {
        entry::startup_error();
    }
}
