// CaretakerVR -- thread-safe XInput VR action bridge.
//
// Intercepts UEVR's virtual Xbox gamepad state inside on_xinput_get_state so
// CaretakerVR owns VR hand actions without conflicting with flat gamepad
// bindings, while immediately passing through 100% of native controller input
// whenever a menu, radial, dialog, or vehicle/mount is active.
#pragma once

#include <windows.h>
#include <Xinput.h>

#include <atomic>
#include <cstdint>

namespace cvr {

class VrActionBridge {
public:
    static constexpr uint32_t kActiveVrGameplay    = 1u << 0;
    static constexpr uint32_t kRemapEnabled        = 1u << 1;
    static constexpr uint32_t kLockRightStickPitch = 1u << 2;
    static constexpr uint32_t kSynthInteract       = 1u << 3;   // XINPUT_GAMEPAD_X
    static constexpr uint32_t kSynthPrimary        = 1u << 4;   // bRightTrigger = 255
    static constexpr uint32_t kSynthSecondary      = 1u << 5;   // bLeftTrigger = 255
    static constexpr uint32_t kSynthMenu           = 1u << 6;   // XINPUT_GAMEPAD_BACK
    static constexpr uint32_t kSuppressRawX        = 1u << 7;
    static constexpr uint32_t kPassThroughAll      = 1u << 8;   // menus, radials, vehicles
    static constexpr uint32_t kSuppressRawARight   = 1u << 9;   // XINPUT_GAMEPAD_A
    static constexpr uint32_t kSuppressRawBRight   = 1u << 10;  // XINPUT_GAMEPAD_B
    static constexpr uint32_t kSuppressRightStickX = 1u << 11;  // sThumbRX = 0
    static constexpr uint32_t kSuppressStickClicks = 1u << 12;  // preserves L3+R3 together

    void set_flags(uint32_t mask) noexcept { flags_.store(mask, std::memory_order_release); }
    uint32_t flags() const noexcept { return flags_.load(std::memory_order_acquire); }

    void apply_xinput(uint32_t* retval, uint32_t user_index, XINPUT_STATE* state);

private:
    std::atomic<uint32_t> flags_{0};
    std::atomic<bool> logged_hook_{false};
};

} // namespace cvr
