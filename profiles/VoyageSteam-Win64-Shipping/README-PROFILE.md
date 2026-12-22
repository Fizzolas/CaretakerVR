# VoyageSteam-Win64-Shipping Tuned UEVR Baseline Profile

Provenance:
- Baseline UI/HUD placement and rendering defaults adapted from the local/community *The Last Caretaker* (`VoyageSteam-Win64-Shipping`) UEVR profile (`UI_Distance=10.0`, `UI_Size=8.961`, `UI_FollowView=true`, `UI_InvertAlpha=0.01`, `VR_DPadShiftingMethod=4`, `VR_RenderingMethod=0`, `VR_SynchronizationMode=2`).
- Merged with CaretakerVR v0.4.0 native 6DoF defaults:
  - **Zero UEVR GUI launch:** `FrameworkConfig_RememberMenuState=true`, `FrameworkConfig_MenuOpen=false`, `FrameworkConfig_AlwaysShowCursor=false` (press `Insert` or `L3+R3` manually if you ever want UEVR's overlay).
  - **Game Slate HUD preserved:** `VR_EnableGUI=true` (controls the game's own HUD in VR, separate from UEVR's menu).
  - **Decoupled camera & hands:** `VR_AimMethod=0`, `VR_AimModifyPlayerControlRotation=false`, `VR_DecoupledPitch=true`, `VR_MovementOrientation=1`, `UObjectHook_EnabledAtStartup=false` (CaretakerVR owns the 2-bone IK arms and native interactions).
  - **No-ghosting flatscreen safety:** `VR_DesktopRecordingFix_V2=false`, plus CVars in `user_script.txt` disabling motion blur, depth of field, chromatic aberration, lens flare, grain, HDR output, and VSync.
  - **Dynamic Dual-Eye Lumen VR Optimization:** `LumenVrModule` applies the 17 verified UE 5.8.2 Lumen CVars listed in `lumen_vr_cvars.txt` (shrunk per-eye screen/radiance probe grids + GI-ray reuse for reflections) **strictly while VR / Virtual HMD is active**, snapshotting stock values first and restoring them automatically on pull-to-flat or unload.
  - **Reversibility:** `CaretakerVR.ps1 apply-profile` saves `*.pre-caretaker.bak` backups before modifying `%APPDATA%\UnrealVRMod\VoyageSteam-Win64-Shipping\`, and `disable` / `uninstall` restore them cleanly.
