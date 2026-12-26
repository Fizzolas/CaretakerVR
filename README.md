# CaretakerVR

Swappable, portable native 6DoF VR mod for *The Last Caretaker* (`VoyageSteam-Win64-Shipping.exe`, Unreal Engine 5.8.2, D3D12).

- **Zero UEVR GUI:** Injects silently into the game without opening `UEVRInjector.exe` or the ImGui overlay.
- **100% Flatscreen Safe:** Built-in OpenXR preflight guard (`CaretakerVR_XRCheck.exe`) blocks injection automatically when no VR headset is awake, preventing black screens, ghosting, and freezes.
- **Zero Game Files Modified:** Installs strictly into `%APPDATA%\UnrealVRMod\VoyageSteam-Win64-Shipping\plugins\`. Steam files remain completely untouched.
- **100% Portable:** Works from **any folder** on Windows. No hardcoded install path required.
- **Swappable & Hot-Reloadable:** Enable/disable in seconds; dual-DLL architecture (`CaretakerVR.dll` + `CaretakerVR_Core.dll`) supports live in-game core reloads.
- **Dual-Eye Lumen VR Optimizer:** Applies 17 verified UE 5.8.2 CVars strictly in VR and restores stock settings cleanly on flatscreen exit.

---

## Requirements

1. **The Last Caretaker** on Steam (AppID `1783560`).
2. **UEVR (UE 5.8+ Fork Required):** [**joeyhodge/UEVR**](https://github.com/Fizzolas/CaretakerVR#readme) — download from [**joeyhodge/UEVR Releases**](https://github.com/joeyhodge/UEVR/releases) (`ue57performance` branch, *Universal Unreal Engine VR Mod 4.8–5.9*, repo: https://github.com/joeyhodge/UEVR). Tested with commit `7facb9b` (Dec 2026+ releases). Extract it anywhere on your PC (must contain `UEVRBackend.dll` and `openxr_loader.dll`).
3. **An active OpenXR VR runtime & headset** (Virtual Desktop, SteamVR, Oculus/Meta Link, etc.) for VR play.
4. **Python 3 with tkinter** *(optional — only needed for the CaretakerVR Studio GUI; CLI scripts work without Python)*.

> [!IMPORTANT]
> **Why `joeyhodge/UEVR` instead of standard `praydog/UEVR`?**
> *The Last Caretaker* runs on **Unreal Engine 5.8.2 (D3D12)**. Standard upstream `praydog/UEVR` currently lacks the UE 5.7/5.8 Slate and RHI hooks (`UE58UITextureOwner`, `UE57SlateSymbols`), which can cause broken UI, stereo glitches, or crashes immediately on injection — making CaretakerVR look broken when it is actually a UEVR version mismatch.
>
> Use [**joeyhodge/UEVR**](https://github.com/joeyhodge/UEVR/releases) **until upstream `praydog/UEVR` merges full UE 5.8 support**, at which point upstream builds will also work. CaretakerVR automatically prefers a UE 5.8-capable fork when multiple UEVR folders exist and warns (without blocking) if you point it at an older pre-UE 5.8 build.

---

## Install — Option A: Prebuilt Release Zip (Recommended, No Compiler Needed)

1. Download **`CaretakerVR-v0.5.2.zip`** from the [GitHub Releases](https://github.com/Fizzolas/CaretakerVR/releases) page.
2. Extract the zip into **any folder** you like (for example `D:\Mods\CaretakerVR`).
3. Double-click **`Launch-CaretakerVR.bat`** to open **CaretakerVR Studio**.
4. If the **UEVR Folder** bar at the top is yellow, click **`Browse UEVR...`** and select your extracted [**joeyhodge/UEVR**](https://github.com/joeyhodge/UEVR/releases) folder containing `UEVRBackend.dll` (saved once in `%APPDATA%` and remembered forever).
5. Click **`Install Mod`**.

> **No Python installed?** Just double-click **`Install-CaretakerVR.bat`** (or pass `-UevrDir "D:\Path\To\UEVR"` from PowerShell), then use `CaretakerVR.ps1` directly.

---

## Install — Option B: Build From Source (Any Folder)

Requires **Visual Studio 2022** (Desktop development with C++) and **CMake 3.21+**.

```powershell
# Clone into any folder
git clone https://github.com/Fizzolas/CaretakerVR.git
cd CaretakerVR

# Configure and build plugin + helper tools (x64)
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DCVR_VERSION=0.5.2"
cmake --build build --config Release

# Install (replace path with your extracted joeyhodge/UEVR folder)
powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 install -UevrDir "D:\Path\To\UEVR-fork"

# Optional: build and run headless unit tests (no headset needed)
cmake -S . -B build-tests -G "Visual Studio 17 2022" -A x64 "-DCVR_VERSION=0.5.2" -DCVR_BUILD_TESTS=ON
cmake --build build-tests --config Release
ctest --test-dir build-tests -C Release --output-on-failure
```

*(Note: Quotes around `"-DCVR_VERSION=0.5.2"` are required in Windows PowerShell 5.1.)*

---

## How Portable UEVR Discovery Works

You never have to edit any script or source file to point CaretakerVR at UEVR. It automatically searches in this order for the first folder containing `UEVRBackend.dll`:

1. Explicit `-UevrDir "D:\Path\To\UEVR"` CLI flag *(automatically remembered for future runs)*
2. `UEVR_DIR` environment variable
3. Folder picked via **Browse UEVR...** in Studio *(saved to `%APPDATA%\UnrealVRMod\VoyageSteam-Win64-Shipping\plugins\CaretakerVR-paths.txt`)*
4. `.\UEVR` inside the CaretakerVR folder or `..\UEVR` beside it
5. Common folders (`C:\UEVR`, `C:\UEVR-fork`, `%LOCALAPPDATA%\UEVR`, `%USERPROFILE%\UEVR`, and `UEVR*` folders on Desktop / Downloads / `C:\`)

---

## Daily Startup Sequence

### Play in VR (Recommended — Auto-Runtime Studio)
1. Wake your headset and OpenXR runtime.
2. Double-click **`Launch-CaretakerVR.bat`**.
3. Click **`Launch VR (No GUI)`** — or just launch *The Last Caretaker* from Steam while **Auto-Runtime Active** is checked. Studio waits for the game window, verifies your headset via OpenXR, and injects headlessly with zero UEVR GUI.

### Play in VR (CLI — No Python Needed)
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 launch-vr
```

### Play Clean Vanilla Flatscreen
Just launch *The Last Caretaker* normally from Steam, **or** run:
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 launch-flat
```

### Swap Out / Manage
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 status     # Check install, UEVR path, HMD, telemetry
powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 disable    # Swap CaretakerVR out & restore stock UEVR config
powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 enable     # Re-enable CaretakerVR
powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 uninstall  # Remove CaretakerVR & restore stock config
powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 package    # Build portable dist\CaretakerVR-v0.5.2.zip
```

---

## VR Controls & Diegetic Body Rig (`v0.5.2`)

All body zones are yaw-locked to your HMD/torso with exit hysteresis and haptic feedback on enter. Enabling **Left-Handed Mode** in Studio automatically mirrors zones and the Shift grip hand.

### 8 Diegetic Body Zones

| Zone | Physical Gesture | Action |
| :--- | :--- | :--- |
| **Back Right** | Reach over right shoulder + Grip | Holster Slot 1 / Stow or draw primary |
| **Back Left** | Reach over left shoulder + Grip | Holster Slot 4 / Alternate stow |
| **Hip Right** | Reach to right hip + Grip | Holster Slot 2 |
| **Hip Left** | Reach to left hip + Grip | Holster Slot 3 / Reload cue |
| **Chest Center** | Reach to sternum + Grip | Flashlight / Chest tool toggle |
| **Chest Left** | Reach to left chest + Grip | Equipment / Cassette / Tape |
| **Temple Right** | Reach to right temple + Grip | Zoom / Scan toggle |
| **Wrist Left** | Reach to left wrist + Grip | Macro / Quick Radial menu |

### Base Controls (In-World Gameplay)

- **Left Stick:** Locomotion (HMD/hand oriented) · **L3:** Sprint / Kick
- **Right Stick:** Yaw-only turn (pitch locked by default for comfort) · **R3:** Camera Reset / Action Bar cue
- **Right Trigger:** Fire / Use equipped tool (`Armed` trigger priority — holding gear never hijacks Trigger into `DirectInteract`)
- **Right Grip:** Grab / Interact / Body Zone pull · **Left Grip:** Shift chord modifier *(yields automatically when Left Hand has a grabbable focus)*
- **Primary / Secondary Interact:** Full `Started` / `Ongoing` / `Trigger` / `Completed` / `Cancel` hold-to-confirm lifecycle
- **Right A / B:** Jump / Inspect · Crouch / Drop (tap vs. long-hold alternates for DropStowed, LootAll/InteractThree, Equipment Menu, Macro Radial)
- **Left X / Y:** Interact Two (hold-capable) · Menu / Build
- **Physical Gestures:** Velocity-smoothed melee swing, directional throw, and raise-to-eye ADS (with teleport-spike clamping)

### Automatic Context & Menu Passthrough

`CaretakerVR` automatically resolves input context in strict priority order: **`MenuOrRadial` > `VehicleOrMount` > `Placement` > `Carrying` > `Gameplay`**.

- Inside **menus, radials, dialogs, and vehicles/mounts**, `kPassThroughAll` passes 100% native XInput straight through so every UI screen, radial wheel, and cockpit works cleanly.
- While **carrying props**, VR-native rotation and distance offsets adjust carried items directly.
- **3D Widgets** support laser pointer scroll, right-click, and clean focus release.
- **Ladders** enforce safe exit handling.

---

## Troubleshooting

- **Crashes, black screen, or broken UI immediately after VR injection (UEVR version mismatch):** Run `powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 status` (or check the **UEVR Folder** bar in CaretakerVR Studio). If it warns about a stock pre-UE 5.8 build, switch to [**joeyhodge/UEVR Releases**](https://github.com/joeyhodge/UEVR/releases) (`ue57performance` branch) until upstream `praydog/UEVR` merges full UE 5.8 support.
- **"running scripts is disabled on this system":** Always use `Install-CaretakerVR.bat`, `Launch-CaretakerVR.bat`, or prefix commands with `powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 ...`.
- **"UEVR folder not found (UEVRBackend.dll missing)":** Click **`Browse UEVR...`** in CaretakerVR Studio, set `$env:UEVR_DIR`, or run `Install-CaretakerVR.bat -UevrDir "D:\Path\To\UEVR"`. Make sure you selected the folder containing `UEVRBackend.dll` (not a parent wrapper folder).
- **"NO VR HEADSET DETECTED":** Wake your headset and OpenXR runtime (Virtual Desktop / SteamVR / Meta Link) and click **`Check HMD`**. To design/test without a headset, open the **`Virtual Headset (Design)`** tab in Studio and enable **Simulate Active VR Headset**.
- **Emergency UEVR Overlay:** CaretakerVR hides the UEVR ImGui overlay by default; press **`Insert`** (or **`L3+R3`**) if you ever want to open it manually.
- **After a Game Update:** Press **`F6`** in-game to generate a fresh `CaretakerVR-sdk.txt` dump from `FUObjectArray`, then hot-reload `CaretakerVR_Core.dll` live via **`Hot-Reload Core`**.

---

## Architecture & Verification (`v0.5.2`)

- **Targets:** `CaretakerVR.dll` (thin permanent proxy loader), `CaretakerVR_Core.dll` (hot-reloadable VR core), `CaretakerVR_Inject.exe` (headless silent injector), `CaretakerVR_XRCheck.exe` (OpenXR HMD preflight guard).
- **Pure-Logic Boundary:** `src/math`, `src/rig`, `src/interaction`, `src/introspect`, and `src/diag` have zero Windows/Winsock/UEVR dependencies (enforced by `tests/test_contracts.cpp`).
- **Tests:** 7/7 `ctest` passing (`test_contracts` + `test_rig` **36,191/36,191** checks including 10,000-tick randomized fuzz test).
- **Runtime:** Zero-GUI headless injection verified in-game (`60.0 fps`), Virtual HMD 11-preset design studio, 17/17 Lumen VR CVars applied & restored cleanly on exit, `0` log errors.
