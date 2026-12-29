use crate::model::BridgeError;
use std::sync::{Arc, Mutex};
use tokio::sync::oneshot;
use windows_sys::Win32::Foundation::{ERROR_BUSY, ERROR_INVALID_DATA};

#[derive(Default)]
enum CloseListener {
    #[default]
    Loading,
    Ready,
    RendererExited,
}

/// The host must keep the window alive until approved. Retry after a
/// successful wake through the normal close path so a new page gets a say.
pub enum CloseRequest {
    Allow,
    AskPage,
    AfterWork(oneshot::Receiver<()>),
    AlreadyPending,
}

#[derive(Default)]
struct Activity {
    pending: usize,
    closing: bool,
    listener: CloseListener,
    retry_close: Option<oneshot::Sender<()>>,
}

pub struct NativeJobs {
    pub(crate) executor: tokio::runtime::Handle,
    activity: Mutex<Activity>,
    serial: Arc<tokio::sync::Mutex<()>>,
    paths: Option<Vec<u8>>,
}

struct PendingJob(Arc<NativeJobs>);

impl Drop for PendingJob {
    fn drop(&mut self) {
        let wake = {
            let mut activity = self.0.activity.lock().unwrap();
            activity.pending -= 1;
            if activity.pending != 0 {
                return;
            }
            activity.retry_close.take()
        };
        if let Some(wake) = wake {
            let _ = wake.send(());
        }
    }
}

impl NativeJobs {
    pub(crate) fn new(paths: Option<Vec<u8>>, executor: &tokio::runtime::Handle) -> Self {
        Self {
            executor: executor.clone(),
            activity: Mutex::default(),
            serial: Arc::default(),
            paths,
        }
    }

    pub(crate) fn ensure_open(&self) -> Result<(), BridgeError> {
        if self.activity.lock().unwrap().closing {
            return Err(BridgeError::native(ERROR_BUSY));
        }
        Ok(())
    }

    pub fn try_close(&self) -> bool {
        let mut activity = self.activity.lock().unwrap();
        if activity.closing || activity.pending != 0 {
            return false;
        }
        activity.closing = true;
        true
    }

    pub fn reopen(&self) {
        self.activity.lock().unwrap().closing = false;
    }

    pub fn page_started(&self) {
        // Cancel a lost renderer's close request outside the activity lock.
        let _cancelled = {
            let mut activity = self.activity.lock().unwrap();
            activity.listener = CloseListener::Loading;
            activity.retry_close.take()
        };
    }

    pub fn renderer_exited(&self) {
        self.activity.lock().unwrap().listener = CloseListener::RendererExited;
    }

    pub fn listener_ready(&self) -> bool {
        let mut activity = self.activity.lock().unwrap();
        if activity.closing || matches!(activity.listener, CloseListener::RendererExited) {
            return false;
        }
        activity.listener = CloseListener::Ready;
        true
    }

    pub fn native_close(&self) -> CloseRequest {
        let mut activity = self.activity.lock().unwrap();
        if activity.closing {
            return CloseRequest::Allow;
        }
        if matches!(activity.listener, CloseListener::Ready) {
            return CloseRequest::AskPage;
        }
        if activity.pending == 0 {
            activity.closing = true;
            return CloseRequest::Allow;
        }
        if !matches!(activity.listener, CloseListener::RendererExited) {
            return CloseRequest::AskPage;
        }
        // The renderer cannot answer. Keep only one waiter, even after
        // repeated close clicks, and never block the message loop.
        if activity
            .retry_close
            .as_ref()
            .is_some_and(|tx| !tx.is_closed())
        {
            return CloseRequest::AlreadyPending;
        }
        let (send, receive) = oneshot::channel();
        activity.retry_close = Some(send);
        CloseRequest::AfterWork(receive)
    }

    pub(crate) async fn run<R, F>(self: &Arc<Self>, work: F) -> Result<R, BridgeError>
    where
        R: Send + 'static,
        F: FnOnce(Option<&[u8]>) -> Result<R, BridgeError> + Send + 'static,
    {
        {
            let mut activity = self.activity.lock().unwrap();
            if activity.closing {
                return Err(BridgeError::native(ERROR_BUSY));
            }
            activity.pending += 1;
        }
        let pending = PendingJob(Arc::clone(self));
        let serial = Arc::clone(&self.serial).lock_owned().await;
        // Once dispatched, the native call owns both guards even if its caller disappears.
        self.executor
            .spawn_blocking(move || {
                let _serial = serial;
                work(pending.0.paths.as_deref())
            })
            .await
            .map_err(|_| BridgeError {
                commit: "unknown".into(),
                ..BridgeError::native(ERROR_INVALID_DATA)
            })?
    }
}
