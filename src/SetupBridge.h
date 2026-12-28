// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define SETUP_NOEXCEPT noexcept
extern "C" {
#else
#define SETUP_NOEXCEPT
#endif

// Internal, statically linked ABI. Buffers are owned and freed by C++ only.
// A nonzero status can have no JSON, including during allocation failure.
// The desktop caller serializes read_state and action, including preference changes.
typedef struct SetupBridgeBuffer {
    uint8_t* data;
    size_t length;
} SetupBridgeBuffer;

void setup_bridge_initialize(void) SETUP_NOEXCEPT;
void setup_bridge_free(SetupBridgeBuffer* buffer) SETUP_NOEXCEPT;
// Null paths select the current user's paths. Tests must provide all seven
// explicit paths as UTF-8 JSON. Paths are never accepted from the webview.
uint32_t setup_bridge_read_state(const uint8_t* paths, size_t length,
    SetupBridgeBuffer* output) SETUP_NOEXCEPT;
enum SetupBridgeAction {
    SETUP_VALIDATE = 1, SETUP_DETECT = 2, SETUP_SAVE = 3, SETUP_DIRECTORY = 4,
    SETUP_ADD_PROGRAM = 5, SETUP_OPEN_LOCATION = 6, SETUP_PREFERENCES = 7, SETUP_LIST_PROGRAMS = 8,
    SETUP_CHATROUTE = 9, SETUP_OPEN_PROGRAM_LINK = 10, SETUP_SET_PROGRAM_ENABLED = 11,
    SETUP_PROGRAM_SETTINGS = 12, SETUP_SETTING_FILE = 13, SETUP_QUERY_UPDATE = 14, SETUP_LOCAL_UPDATE = 15, SETUP_VERIFICATION = 16,
    SETUP_FEEDBACK = 17
};
// commit: 0 not started, 1 saved, 2 rolled back, 3 rollback incomplete.
// Written before serializing the response, even when allocation fails afterwards.
// owner is the trusted main HWND; request and paths are bounded UTF-8 JSON.
uint32_t setup_bridge_action(uint32_t action, const uint8_t* request, size_t requestLength,
    const uint8_t* paths, size_t pathsLength, uintptr_t owner,
    SetupBridgeBuffer* output, uint32_t* commit) SETUP_NOEXCEPT;
int32_t setup_bridge_headless(const uint16_t* tail, size_t tailLength,
    const uint8_t* paths, size_t pathsLength) SETUP_NOEXCEPT;
// Borrowed input ranges must stay valid and immutable until this call returns.
// A null rebased buffer means no rebase. A non-null empty buffer is an empty backup.
uint32_t setup_bridge_commit_mcp(const uint16_t* path, const uint16_t* backupId,
    const uint8_t* before, size_t beforeLength, const uint8_t* after, size_t afterLength,
    const uint8_t* rebased, size_t rebasedLength, uint32_t* commit) SETUP_NOEXCEPT;
// The trusted host supplies the same NUL-terminated class name to both GUI modes.
// On success the caller owns both handles. A duplicate opens no editor.
uint32_t setup_bridge_acquire_gui(const uint16_t* windowClass, void** session, void** user) SETUP_NOEXCEPT;
int32_t setup_bridge_compatibility(const uint8_t* paths, size_t length, const uint16_t* windowClass) SETUP_NOEXCEPT;
// Bootstrap errors must also work without WebView2 or an initialized Tauri app.
void setup_bridge_show_bootstrap_error(uint32_t compatibilityFailed) SETUP_NOEXCEPT;

#ifdef __cplusplus
}
#endif
#undef SETUP_NOEXCEPT
