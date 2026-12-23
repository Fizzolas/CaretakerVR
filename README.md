# CaretakerVR

Swappable native 6DoF VR mod (dual-DLL UEVR C++ plugin + headless runtime) for *The Last Caretaker* (`VoyageSteam-Win64-Shipping.exe`, Unreal Engine 5.8.2, D3D12).

## Architecture Highlights

- **Dual-DLL Hot-Reload:** Permanent thin loader (`CaretakerVR.dll`) hosting a hot-reloadable engine & interaction core (`CaretakerVR_Core.dll`).
- **Pure-Logic Boundary:** Math, IK rig, diegetic body slots, context-aware input router, interaction state machine, discovery, and diagnostics live in engine-free modules enforced by `tests/test_contracts.cpp`.
- **Two-Layer Flatscreen Guard:** Native OpenXR preflight (`CaretakerVR_XRCheck.exe`) blocks UEVR injection when no headset is awake, plus dormant runtime behavior with zero flatscreen interference.
- **Headless Zero-GUI Runtime:** Silent Win32 DLL injector (`CaretakerVR_Inject.exe`) loads `openxr_loader.dll` and `UEVRBackend.dll` without launching `UEVRInjector.exe` or opening the UEVR ImGui overlay.
- **Complete Diegetic, Chorded & Context-Aware VR Rig (`v0.5.1`):**
  - 8 yaw-locked HMD/torso body zones (`BackRight`, `BackLeft`, `HipRight`, `HipLeft`, `ChestCenter`, `ChestLeft`, `TempleRight`, `WristLeft`) with exit hysteresis, left-handed mirroring, velocity gestures (melee swing, directional throw), and raise-to-eye ADS.
  - Full UE 5.8.2 input-map coverage: 4 holster slots + cycle/unholster, 8 action-bar slots + cycle/activate, full `InteractOne`/`InteractTwo` hold-to-confirm (`Started`/`Ongoing`/`Trigger`/`Completed`/`Cancel`), `LootAll`/`InteractThree`, Reload/Switch Ammo/Activation Mode, Inspect, Drop/DropStowed/ThrowItem, Zoom vs. Camera View toggle, Cable Mount & Equipment Cable toggles, Companion & Macro Radials, Tracking & Equipment menus, 3D widget scroll/right-click/focus-release, VR-native carried-prop rotation/distance offsets, Ladder exit safety, and Cassette controls.
  - Left-hand grabbable focus priority (Shift never steals Left-Hand grabs) and armed-weapon Trigger priority (holding gear never hijacks Trigger into `DirectInteract`).
  - Automatic 100% XInput passthrough inside menus, radials, dialogs, and vehicles/mounts (`kPassThroughAll`).
- **Dual-Eye Lumen VR Optimizer:** 17 verified UE 5.8.2 CVars applied strictly in VR/VirtualVR and restored cleanly on exit to flatscreen.
- **CaretakerVR Studio:** Consolidated desktop launcher/watchdog (`tools/CaretakerVR-Manager.py` / `Launch-CaretakerVR.bat`) with Virtual HMD simulator (11 presets + full buttons/sticks).

## Quick Commands (Windows PowerShell 5.1)

```powershell
# Configure and build plugin + helper tools (x64)
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DCVR_VERSION=0.5.1"
cmake --build build --config Release

# Build and run headless test suites (no headset required)
cmake -S . -B build-tests -G "Visual Studio 17 2022" -A x64 "-DCVR_VERSION=0.5.1" -DCVR_BUILD_TESTS=ON
cmake --build build-tests --config Release
ctest --test-dir build-tests -C Release --output-on-failure

# Install, toggle, launch, and package
.\CaretakerVR.ps1 install
.\CaretakerVR.ps1 enable
.\CaretakerVR.ps1 disable
.\CaretakerVR.ps1 launch-vr
.\CaretakerVR.ps1 launch-flat
.\CaretakerVR.ps1 package

# Launch CaretakerVR Studio GUI
.\Launch-CaretakerVR.bat
```

## Status (`v0.5.1`)

- **Build:** 4 Release targets (`CaretakerVR.dll`, `CaretakerVR_Core.dll`, `CaretakerVR_Inject.exe`, `CaretakerVR_XRCheck.exe`), 0 warnings in `src/**`/`tests/**`.
- **Tests:** 7/7 `ctest` passing (`test_contracts` + `test_rig` **36,191/36,191** checks including 10,000-tick randomized fuzz test).
- **Live Verified:** Clean flatscreen OpenXR gate, headless zero-GUI injection (`60.0 fps`), live menu detection (`menu_open=true`), 10-preset Virtual HMD sweep, 17/17 Lumen VR CVar apply & exact stock restore, `0` log errors.
