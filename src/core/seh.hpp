// CaretakerVR -- Win32 SEH fault isolation.
//
// Under MSVC /EHsc, C++ try/catch(...) does not catch Win32 hardware exceptions
// such as access violations (0xC0000005). Wrapping untrusted engine reflection
// calls and module callbacks in cvr::seh::call() prevents faults from escaping
// into UEVR's APIProxy or terminating the game.
//
// This header intentionally avoids <windows.h> so it stays lightweight.
#pragma once

#include <cstdint>

namespace cvr::seh {

using Thunk = void (*)(void* ctx);

// Runs fn(ctx) inside a Win32 __try/__except frame (direct call on non-Windows).
// Returns true if fn returned normally; on an SEH fault, writes the Win32
// exception code (e.g. 0xC0000005) to *out_code (when non-null) and returns false.
bool guard(Thunk fn, void* ctx, std::uint32_t* out_code = nullptr) noexcept;

template <typename Fn>
bool call(Fn&& fn, std::uint32_t* out_code = nullptr) noexcept {
    auto thunk = [](void* p) {
        (*static_cast<Fn*>(p))();
    };
    return guard(thunk, &fn, out_code);
}

} // namespace cvr::seh
