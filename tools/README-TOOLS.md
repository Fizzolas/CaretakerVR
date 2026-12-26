# CaretakerVR Modding & Diagnostic Tools

This directory holds offline and live tooling for developing, inspecting, and tuning **CaretakerVR** for *The Last Caretaker* (`Voyage`, UE 5.8.2, Steam AppID `1783560`).

## 1. FModel (`tools/FModel/FModel.exe`)
Offline asset/Blueprint/AnimBP/InputMapping viewer for `.pak` / `.utoc` / `.ucas` archives.
- **Game Directory (default Steam library):** `C:\Program Files (x86)\Steam\steamapps\common\Voyage\Voyage\Content\Paks` (adjust if installed in a custom Steam library)
- **UE Version:** Select the latest UE5 version available (`GAME_UE5_6` / `GAME_UE5_7` / `GAME_UE5_8`).
- **Key Assets to Inspect:**
  - `Voyage/Content/Characters/Mannequins/Animations/ABP_Manny_New.uasset` (arm AnimGraph & IK nodes)
  - `Voyage/Content/Game/BP_FirstPersonCharacter_New.uasset` (camera/pawn bindings)
  - Enhanced Input Mapping Contexts (`IMC_*`) and `IA_*` / `IAV_*` assets

## 2. Built-in UE 5.8.2 SDK & Enum Dumper (`CaretakerVR-sdk.txt`)
When CaretakerVR loads in-world, `SdkDumpModule` scans `FUObjectArray` under SEH and writes a sorted, diff-friendly reference file (`CaretakerVR-sdk.txt`) next to the DLL containing:
- Every `/Script/Voyage.*` `UClass`, `UScriptStruct` (with property offsets + types), `UFunction` signature, and `UEnum` value list.
- Plus `PoseableMeshComponent` and `WidgetInteractionComponent`.
- Trigger a fresh dump anytime with `F6` in-game or clicking **Dump SDK / Probe** in `CaretakerVR-Manager.py` (`POST http://127.0.0.1:17835/probe`).
- Diff two dumps after a game patch to immediately spot renamed/changed `UFunction`s or properties.

## 3. CaretakerVR Desktop Control Center (`tools/CaretakerVR-Manager.py`)
Launch via `Launch-CaretakerVR.bat` (or `python tools/CaretakerVR-Manager.py`).
- One-click **Launch VR**, **Launch Flatscreen (Clean)**, **Enable / Disable Mod (Swap)**, **Hot-Reload Core** (<1s reload in-game), **Dump SDK / Probe**, and **Open FModel**.
- Live 4 Hz telemetry dashboard polling `http://127.0.0.1:17835/status` (localhost only).
- Live IK wrist rotation/position offsets, reach, ray toggle, camera decoupling, and XInput remap sliders.
