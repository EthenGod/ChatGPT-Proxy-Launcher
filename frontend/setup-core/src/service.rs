// SPDX-License-Identifier: GPL-3.0-only
//! Named operations shared by Windows hosts. Never expose an action number,
//! a window handle or an isolation path as an argument from the UI.
#[cfg(feature = "test-harness")]
use crate::harness;
use crate::model::{
    self, Action, BridgeError, Detection, Options, PreferenceResult, ProgramList, SaveResult,
    Selection, Snapshot, Validation,
};
use crate::{bridge, entry::mcp_home, mcp_proxy, NativeState};
use serde::de::DeserializeOwned;
use std::num::NonZeroUsize;
use tokio::sync::Mutex;
use windows_sys::Win32::Foundation::ERROR_ACCESS_DENIED;

type Reply = Result<serde_json::Value, BridgeError>;

fn denied() -> Reply {
    Err(BridgeError::native(ERROR_ACCESS_DENIED))
}

// Reserve the lane before scheduling. A busy pool must not queue duplicate
// requests and then execute them one after another as the pool drains.
async fn network(
    state: &NativeState,
    lane: &'static Mutex<()>,
    busy: fn() -> Reply,
    request: impl FnOnce() -> Reply + Send + 'static,
) -> Reply {
    state.ensure_open()?;
    let Ok(permit) = lane.try_lock() else {
        return busy();
    };
    let owner = state.clone();
    state
        .executor
        .spawn_blocking(move || {
            let _permit = permit;
            // A busy pool may have delayed dispatch past the host's last close.
            // Already running network calls do not hold up window destruction.
            owner.ensure_open()?;
            request()
        })
        .await
        .map_err(|_| BridgeError::native(ERROR_ACCESS_DENIED))?
}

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

pub async fn read_setup_state(state: &NativeState) -> Result<Snapshot, BridgeError> {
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

pub async fn validate_setup(
    state: &NativeState,
    options: Options,
) -> Result<Validation, BridgeError> {
    action(state, Action::Validate, options, 0).await
}

pub async fn detect_setup_port(
    state: &NativeState,
    protocol: String,
    host: String,
) -> Result<Detection, BridgeError> {
    action(
        state,
        Action::Detect,
        serde_json::json!({"protocol":protocol,"host":host}),
        0,
    )
    .await
}

pub async fn save_setup(
    state: &NativeState,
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

pub async fn choose_setup_directory(
    state: &NativeState,
    owner: NonZeroUsize,
    initial: String,
) -> Result<Selection, BridgeError> {
    action(
        state,
        Action::Directory,
        serde_json::json!({"initial":initial}),
        owner.get(),
    )
    .await
}

pub async fn add_setup_program(
    state: &NativeState,
    owner: NonZeroUsize,
) -> Result<Selection, BridgeError> {
    action(
        state,
        Action::AddProgram,
        serde_json::json!({}),
        owner.get(),
    )
    .await
}

pub async fn configure_chatroute(
    state: &NativeState,
    remove: bool,
    port: u16,
    rtc: bool,
    quic: bool,
    udp_route: Option<String>,
) -> Result<(), BridgeError> {
    let _: serde_json::Value = action(
        state,
        Action::ChatRoute,
        serde_json::json!({"remove":remove,"port":port,"rtc":rtc,"quic":quic,
            "udpRoute":udp_route.as_deref().unwrap_or(if rtc || quic { "uot1" } else { "" })}),
        0,
    )
    .await?;
    Ok(())
}

// Use the serialized, close-protected job queue so a transient core is always
// reaped before leaving the configurator. The sandbox never opens real profiles.
pub async fn chatroute_nodes(state: &NativeState) -> Reply {
    if cfg!(feature = "ui-prototype") {
        return denied();
    }
    state.run(move |paths| {
        if paths.is_some() || cfg!(feature = "test-harness") {
            return Ok(serde_json::json!([
                {"id":"a".repeat(64),"name":"Sample","source":"Xray","protocol":"vless","udp":true,"uot":true},
                {"id":"b".repeat(64),"name":"TCP","source":"sing-box","protocol":"http","udp":false,"uot":true}
            ]));
        }
        Ok(serde_json::json!(voice_route::nodes()))
    }).await
}

pub async fn test_chatroute_udp(state: &NativeState, port: u16, udp_route: String) -> Reply {
    if cfg!(feature = "ui-prototype")
        || port == 0
        || (!udp_route.is_empty() && voice_route::parse(&udp_route).is_none())
    {
        return denied();
    }
    state.run(move |paths| {
        if paths.is_some() || cfg!(feature = "test-harness") {
            return Ok(serde_json::json!({"tls":48,"quic":null,"quicReply":true,"stun":62,"binding443":51,"sample":true}));
        }
        Ok(match voice_route::diagnose(port, &udp_route) {
            Ok(result) => serde_json::json!(result),
            Err(code) => serde_json::json!({"error":code}),
        })
    }).await
}

pub async fn list_setup_programs(state: &NativeState) -> Result<ProgramList, BridgeError> {
    action(state, Action::ListPrograms, serde_json::json!({}), 0).await
}

#[derive(serde::Deserialize, serde::Serialize)]
#[serde(deny_unknown_fields)]
pub struct SourceCandidate {
    pub id: String,
    pub candidate: String,
}

#[derive(serde::Serialize)]
struct SourceRequest {
    candidates: Vec<SourceCandidate>,
    fresh: bool,
    review: String,
}

// Keep the lane decision identical to the native verifier. A present but
// empty review token must not open a second normal query lane.
fn valid_source_query(count: usize, review: Option<&str>) -> bool {
    match review {
        None => (1..=128).contains(&count),
        Some(token) => {
            count == 1
                && token.len() == 64
                && token
                    .bytes()
                    .all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
        }
    }
}

pub async fn verify_program_source(
    state: &NativeState,
    candidates: Vec<SourceCandidate>,
    fresh: bool,
    review: Option<String>,
) -> Result<serde_json::Value, BridgeError> {
    // No UI handles or setup writes. Never queue network work ahead of a save or a close.
    static CHECK: Mutex<()> = Mutex::const_new(());
    static REVIEW: Mutex<()> = Mutex::const_new(());
    if cfg!(feature = "test-harness") || !valid_source_query(candidates.len(), review.as_deref()) {
        return Err(BridgeError::native(ERROR_ACCESS_DENIED));
    }
    let lane = if review.is_some() { &REVIEW } else { &CHECK };
    network(
        state,
        lane,
        || Ok(serde_json::json!({"status":"offline"})),
        move || {
            let request = SourceRequest {
                candidates,
                fresh,
                review: review.unwrap_or_default(),
            };
            bridge::action(Action::ListPrograms, &request, None, 0).1
        },
    )
    .await
}

pub async fn verification_settings(
    state: &NativeState,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    if cfg!(feature = "test-harness") {
        return action(state, Action::Verification, request, 0).await;
    }
    run_verification(state, request, |request, paths| {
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
    static TEST: Mutex<()> = Mutex::const_new(());
    network(state, &TEST, denied, move || execute(&request, None)).await
}

pub async fn query_update(
    state: &NativeState,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    if cfg!(feature = "test-harness") {
        // Exercise channel selection in the isolated WebView without writing real preferences.
        use std::sync::atomic::{AtomicBool, Ordering};
        static PREVIEW: AtomicBool = AtomicBool::new(false);
        if let Some(value) = request.get("preview").and_then(serde_json::Value::as_bool) {
            PREVIEW.store(value, Ordering::Relaxed);
        }
        return Ok(serde_json::json!({"status":"ok","preview":PREVIEW.load(Ordering::Relaxed)}));
    }
    // Network IO never holds the settings worker or the close permit.
    static CHECK: Mutex<()> = Mutex::const_new(());
    network(state, &CHECK, denied, move || {
        bridge::action(Action::QueryUpdate, &request, None, 0).1
    })
    .await
}

pub async fn local_update(
    state: &NativeState,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    action(state, Action::LocalUpdate, request, 0).await
}

pub async fn program_settings(
    state: &NativeState,
    request: serde_json::Value,
) -> Result<serde_json::Value, BridgeError> {
    action(state, Action::ProgramSettings, request, 0).await
}

pub async fn choose_setting_file(
    state: &NativeState,
    owner: NonZeroUsize,
) -> Result<serde_json::Value, BridgeError> {
    action(
        state,
        Action::SettingFile,
        serde_json::json!({}),
        owner.get(),
    )
    .await
}

pub async fn set_program_enabled(
    state: &NativeState,
    key: String,
    revision: String,
    enabled: bool,
) -> Result<(), BridgeError> {
    let _: serde_json::Value = action(
        state,
        Action::SetProgramEnabled,
        serde_json::json!({"key":key,"revision":revision,"enabled":enabled}),
        0,
    )
    .await?;
    Ok(())
}

/// A reference to an earlier result. The native bridge always rechecks it.
#[derive(serde::Deserialize, serde::Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct SourceProof {
    pub candidate: String,
    pub source_proof: String,
}

#[derive(serde::Serialize)]
#[serde(rename_all = "camelCase")]
struct LinkRequest {
    id: String,
    field: String,
    url: String,
    require_verified: bool,
    #[serde(flatten)]
    proof: Option<SourceProof>,
}

pub async fn open_program_link(
    state: &NativeState,
    owner: NonZeroUsize,
    id: String,
    field: String,
    url: String,
    require_verified: bool,
    proof: Option<SourceProof>,
) -> Result<(), BridgeError> {
    let request = LinkRequest {
        id,
        field,
        url,
        require_verified,
        proof,
    };
    let _: serde_json::Value = action(state, Action::OpenProgramLink, request, owner.get()).await?;
    Ok(())
}

pub async fn setup_feedback(
    state: &NativeState,
    operation: String,
) -> Result<serde_json::Value, BridgeError> {
    action(
        state,
        Action::Feedback,
        serde_json::json!({"operation":operation}),
        0,
    )
    .await
}

pub async fn open_setup_location(
    state: &NativeState,
    owner: NonZeroUsize,
    location: String,
) -> Result<(), BridgeError> {
    let _: serde_json::Value = action(
        state,
        Action::OpenLocation,
        serde_json::json!({"location":location}),
        owner.get(),
    )
    .await?;
    Ok(())
}

pub async fn set_setup_preferences(
    state: &NativeState,
    dark: bool,
    language: String,
) -> Result<PreferenceResult, BridgeError> {
    action(
        state,
        Action::Preferences,
        serde_json::json!({"dark":dark,"language":language}),
        0,
    )
    .await
}

#[cfg(test)]
#[path = "../../../tests/rust/verification_settings.rs"]
mod verification_settings_tests;
