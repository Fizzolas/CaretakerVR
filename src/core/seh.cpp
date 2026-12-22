// CaretakerVR -- Win32 SEH fault isolation implementation.
//
// guard() intentionally has ZERO local C++ objects with destructors so MSVC /EHsc
// compiles __try/__except without C2712. Any C++ try/catch lives inside fn(ctx).
#include "core/seh.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cvr::seh {

bool guard(Thunk fn, void* ctx, std::uint32_t* out_code) noexcept {
    if (out_code != nullptr) {
        *out_code = 0;
    }
    if (fn == nullptr) {
        return true;
    }
#ifdef _WIN32
    __try {
        fn(ctx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out_code != nullptr) {
            *out_code = static_cast<std::uint32_t>(::GetExceptionCode());
        }
        return false;
    }
#else
    fn(ctx);
    return true;
#endif
}

} // namespace cvr::seh
