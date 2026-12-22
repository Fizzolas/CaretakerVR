# CaretakerVR

Swappable native 6DoF VR mod (dual-DLL UEVR C++ plugin + headless runtime) for *The Last Caretaker* (`VoyageSteam-Win64-Shipping.exe`, Unreal Engine 5.8.2, D3D12).

## Architecture Highlights

- **Dual-DLL Hot-Reload:** Permanent thin loader (`CaretakerVR.dll`) hosting a hot-reloadable engine & interaction core (`CaretakerVR_Core.dll`).
- **Pure-Logic Boundary:** Math, IK rig, interaction state machine, discovery, and diagnostics live in engine-free modules enforced by `tests/test_contracts.cpp` (zero `windows.h`, `winsock2.h`, `uevr/`, or `API::get`).
- **Two-Layer Flatscreen Guard:** Native OpenXR preflight (`CaretakerVR_XRCheck.exe`) blocks UEVR injection when no headset is awake, plus dormant runtime behavior with zero flatscreen interference.
- **Headless Zero-GUI Runtime:** Silent Win32 DLL injector (`CaretakerVR_Inject.exe`) loads `openxr_loader.dll` and `UEVRBackend.dll` without launching `UEVRInjector.exe` or opening the UEVR ImGui overlay.
- **Tuned Public-Baseline Profile:** Game-specific defaults in `profiles/VoyageSteam-Win64-Shipping/` (`profile-overrides.txt`, `user_script.txt`, `cameras.txt`, `lumen_vr_cvars.txt`).
- **Dual-Eye Lumen VR Optimizer:** 17 verified UE 5.8.2 CVars (`src/rig/lumen_vr.{hpp,cpp}`, `src/bind/lumen_vr.{hpp,cpp}`) applied strictly in VR/VirtualVR and restored cleanly on exit to flatscreen.
- **CaretakerVR Studio:** Consolidated desktop launcher/watchdog (`tools/CaretakerVR-Manager.py` / `Launch-CaretakerVR.bat`) with Virtual HMD simulator for headset-free development.

## Quick Commands (Windows PowerShell 5.1)

```powershell
# Configure and build plugin + helper tools (x64)
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release

# Build and run headless test suites (no headset required)
cmake -S . -B build-tests -G "Visual Studio 17 2022" -A x64 -DCVR_BUILD_TESTS=ON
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

## Status (`v0.4.0`)

- **Build:** 4 Release targets (`CaretakerVR.dll`, `CaretakerVR_Core.dll`, `CaretakerVR_Inject.exe`, `CaretakerVR_XRCheck.exe`).
- **Tests:** 7/7 `ctest` passing (`test_contracts` included).
- **Verified:** Clean flatscreen dormancy, headless zero-GUI injection, live 2-bone IK arms, and Dual-Eye Lumen VR CVars with exact stock restore.
