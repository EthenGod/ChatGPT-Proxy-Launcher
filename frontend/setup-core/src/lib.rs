// SPDX-License-Identifier: GPL-3.0-only
//! Shared Windows setup operations. Only a host owns its event loop and window.

mod bridge;
pub mod entry;
#[cfg(feature = "test-harness")]
pub mod harness;
mod jobs;
mod mcp_proxy;
pub mod model;
pub mod service;

pub use jobs::CloseRequest;
pub type NativeState = std::sync::Arc<jobs::NativeJobs>;

// Cargo can unify features across hosts. Fail the host build on an isolation mismatch.
pub const ISOLATED: bool = cfg!(feature = "test-harness");
pub const PROTOTYPE: bool = cfg!(feature = "ui-prototype");
pub const SAMPLE: bool = cfg!(feature = "program-sample");

#[cfg(test)]
#[path = "../../../tests/rust/bridge_contract.rs"]
mod bridge_contract;
