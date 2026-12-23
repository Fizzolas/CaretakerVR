// CaretakerVR -- thread-safe XInput VR action bridge. See vr_actions.hpp.
#include "bind/vr_actions.hpp"

#include "core/log.hpp"

namespace cvr {

void VrActionBridge::apply_xinput(uint32_t* retval, uint32_t user_index, XINPUT_STATE* state) {
    if (!logged_hook_.exchange(true, std::memory_order_acq_rel)) {
        cvr::log::info("[xinput] hooked XInputGetState user=%u", static_cast<unsigned>(user_index));
    }
    if (retval == nullptr || state == nullptr || *retval != ERROR_SUCCESS) return;

    const uint32_t f = flags_.load(std::memory_order_acquire);
    if ((f & kActiveVrGameplay) == 0) return;

    // Context-aware passthrough: menus, radials, dialogs, and vehicles receive 100% native input.
    if ((f & kPassThroughAll) != 0) return;

    XINPUT_GAMEPAD& gp = state->Gamepad;

    if ((f & kLockRightStickPitch) != 0) {
        gp.sThumbRY = 0;
    }

    if ((f & kRemapEnabled) == 0) return;

    // Mask flat gamepad bumpers & triggers owned by CaretakerVR's VR hand system.
    gp.wButtons &= static_cast<WORD>(~(XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER));
    gp.bLeftTrigger = 0;
    gp.bRightTrigger = 0;

    if ((f & kSuppressRawX) != 0) {
        gp.wButtons &= static_cast<WORD>(~XINPUT_GAMEPAD_X);
    }
    if ((f & kSuppressRawARight) != 0) {
        gp.wButtons &= static_cast<WORD>(~XINPUT_GAMEPAD_A);
    }
    if ((f & kSuppressRawBRight) != 0) {
        gp.wButtons &= static_cast<WORD>(~XINPUT_GAMEPAD_B);
    }
    if ((f & kSuppressRightStickX) != 0) {
        gp.sThumbRX = 0;
    }
    if ((f & kSuppressStickClicks) != 0) {
        constexpr WORD kBothThumbs = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
        // Preserve L3+R3 pressed together so the emergency UEVR menu combo always works.
        if ((gp.wButtons & kBothThumbs) != kBothThumbs) {
            gp.wButtons &= static_cast<WORD>(~kBothThumbs);
        }
    }

    if ((f & kSynthInteract) != 0) {
        gp.wButtons |= XINPUT_GAMEPAD_X;
    }
    if ((f & kSynthPrimary) != 0) {
        gp.bRightTrigger = 255;
    }
    if ((f & kSynthSecondary) != 0) {
        gp.bLeftTrigger = 255;
    }
    if ((f & kSynthMenu) != 0) {
        gp.wButtons |= XINPUT_GAMEPAD_BACK;
    }
}

} // namespace cvr
