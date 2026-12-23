# CaretakerVR

Swappable native 6DoF VR mod (dual-DLL UEVR C++ plugin + headless runtime) for *The Last Caretaker* (`VoyageSteam-Win64-Shipping.exe`, Unreal Engine 5.8.2, D3D12).

## Architecture Highlights

- **Dual-DLL Hot-Reload:** Permanent thin loader (`CaretakerVR.dll`) hosting a hot-reloadable engine & interaction core (`CaretakerVR_Core.dll`).
- **Pure-Logic Boundary:** Math, IK rig, diegetic body slots, context-aware input router, interaction state machine, discovery, and diagnostics live in engine-free modules enforced by `tests/test_contracts.cpp`.
- **Two-Layer Flatscreen Guard:** Native OpenXR preflight (`CaretakerVR_XRCheck.exe`) blocks UEVR injection when no headset is awake, plus dormant runtime behavior with zero flatscreen interference.
- **Headless Zero-GUI Runtime:** Silent Win32 DLL injector (`CaretakerVR_Inject.exe`) loads `openxr_loader.dll` and `UEVRBackend.dll` without launching `UEVRInjector.exe` or opening the UEVR ImGui overlay.
- **Diegetic 8-Zone Body Slots & Shift Chords (`v0.5.0`):** Yaw-locked HMD/torso zones (`BackRight`, `BackLeft`, `HipRight`, `HipLeft`, `ChestCenter`, `ChestLeft`, `TempleRight`, `WristLeft`) with exit hysteresis, left-handed mirroring, velocity gestures, raise-to-eye ADS, and an off-hand grip Shift chord layer covering holsters, action bar, reload/ammo/modes, inspect, drop/throw, cassette controls, menus, carrying, and placement.
- **Context-Aware XInput Passthrough:** Automatically passes through 100% of native controller input inside menus, radials, dialogs, and vehicles/mounts (`kPassThroughAll`).
- **Dual-Eye Lumen VR Optimizer:** 17 verified UE 5.8.2 CVars applied strictly in VR/VirtualVR and restored cleanly on exit to flatscreen.
- **CaretakerVR Studio:** Consolidated desktop launcher/watchdog (`tools/CaretakerVR-Manager.py` / `Launch-CaretakerVR.bat`) with Virtual HMD simulator for headset-free testing.

## Quick Commands (Windows PowerShell 5.1)

```powershell
# Configure and build plugin + helper tools (x64)
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DCVR_VERSION=0.5.0"
cmake --build build --config Release

# Build and run headless test suites (no headset required)
cmake -S . -B build-tests -G "Visual Studio 17 2022" -A x64 "-DCVR_VERSION=0.5.0" -DCVR_BUILD_TESTS=ON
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

## Status (`v0.5.0`)

- **Build:** 4 Release targets (`CaretakerVR.dll`, `CaretakerVR_Core.dll`, `CaretakerVR_Inject.exe`, `CaretakerVR_XRCheck.exe`).
- **Tests:** 7/7 `ctest` passing (`test_contracts` + `test_rig` 4,205 checks).
- **Verified:** Clean flatscreen dormancy, headless zero-GUI injection, live 2-bone IK arms, Dual-Eye Lumen VR CVars with exact stock restore, and full diegetic/chorded/context-aware input routing.
