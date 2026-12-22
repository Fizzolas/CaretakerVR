// CaretakerVR -- thread-safe XInput VR action bridge.
//
// Intercepts UEVR's virtual Xbox gamepad state inside on_xinput_get_state so
// CaretakerVR owns VR hand actions (grip/trigger/X/Y) without conflicting with
// flat gamepad bindings, while keeping left stick (move), right stick yaw
// (turn), A (jump), B (crouch), and L3+R3 (UEVR menu) intact.
#pragma once

#include <windows.h>
#include <Xinput.h>

#include <atomic>
#include <cstdint>

namespace cvr {

class VrActionBridge {
public:
    static constexpr uint32_t kActiveVrGameplay   = 1u << 0;
    static constexpr uint32_t kRemapEnabled       = 1u << 1;
    static constexpr uint32_t kLockRightStickPitch= 1u << 2;
    static constexpr uint32_t kSynthInteract      = 1u << 3;  // XINPUT_GAMEPAD_X
    static constexpr uint32_t kSynthPrimary       = 1u << 4;  // bRightTrigger = 255
    static constexpr uint32_t kSynthSecondary     = 1u << 5;  // bLeftTrigger = 255
    static constexpr uint32_t kSynthMenu          = 1u << 6;  // XINPUT_GAMEPAD_BACK
    static constexpr uint32_t kSuppressRawX       = 1u << 7;

    void set_flags(uint32_t mask) noexcept { flags_.store(mask, std::memory_order_release); }
    uint32_t flags() const noexcept { return flags_.load(std::memory_order_acquire); }

    void apply_xinput(uint32_t* retval, uint32_t user_index, XINPUT_STATE* state);

private:
    std::atomic<uint32_t> flags_{0};
    std::atomic<bool> logged_hook_{false};
};

} // namespace cvr
