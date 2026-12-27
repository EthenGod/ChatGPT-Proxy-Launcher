// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationJson.h"
#include <cstdint>

namespace chain {
enum class ReplyKind { Ready, Failed, AlreadyRunning };
// Only raised after the reply identities match. An existing instance may
// outlive both the wrapper and its Job, so this is not a missing reply.
struct InvalidHandoff final : automation::Invalid {
    InvalidHandoff() : Invalid("invalid-ready-process") {}
};
// The command owns all three strings until reply validation finishes.
struct ReplyIdentity { std::wstring_view runId, attemptId, token; };
struct ReadyReply {
    ReplyKind kind = ReplyKind::Ready;
    std::wstring errorCode;
    bool retryable = false;
    uint32_t processId = 0;
    uint64_t processCreated = 0;
};
// Pure validation: no process handles, paths, clocks, or mutation of attempt state.
ReadyReply ParseReadyReply(const std::string& bytes, const ReplyIdentity& expected);
}
