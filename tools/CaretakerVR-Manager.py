"""CaretakerVR Studio v0.5.2 -- consolidated zero-GUI VR runtime & Virtual Design Studio."""
import ctypes
import glob
import json
import os
import subprocess
import threading
import time
import tkinter as tk
from tkinter import filedialog, messagebox, scrolledtext, ttk
import urllib.error
import urllib.request

API_BASE = "http://127.0.0.1:17835"
REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PS_SCRIPT = os.path.join(REPO_ROOT, "CaretakerVR.ps1")
FMODEL_EXE = os.path.join(REPO_ROOT, "tools", "FModel", "FModel.exe")
PROFILE_PLUGINS_DIR = os.path.join(
    os.environ.get("APPDATA", ""), "UnrealVRMod", "VoyageSteam-Win64-Shipping", "plugins"
)
PATHS_FILE = os.path.join(PROFILE_PLUGINS_DIR, "CaretakerVR-paths.txt")
GAME_PROC = "VoyageSteam-Win64-Shipping.exe"
UEVR_FORK_URL = "https://github.com/joeyhodge/UEVR/releases"
_UE58_MARKERS = (b"UE58UITextureOwner", b"UE57SlateSymbols", b"joeyhodge/UEVR")


def is_ue58_uevr_dir(path: str) -> bool:
    if not path:
        return False
    dll = os.path.join(path.strip().rstrip("\\/"), "UEVRBackend.dll")
    if not os.path.isfile(dll):
        return False
    try:
        with open(dll, "rb") as f:
            data = f.read()
        return any(marker in data for marker in _UE58_MARKERS)
    except OSError:
        return False


def resolve_xr_check_exe() -> str:
    local = os.path.join(REPO_ROOT, "build", "Release", "CaretakerVR_XRCheck.exe")
    if os.path.isfile(local):
        return local
    installed = os.path.join(PROFILE_PLUGINS_DIR, "CaretakerVR", "CaretakerVR_XRCheck.exe")
    if os.path.isfile(installed):
        return installed
    return ""


def is_valid_uevr_dir(path: str) -> bool:
    if not path:
        return False
    clean = path.strip().rstrip("\\/")
    return bool(clean and os.path.isdir(clean) and os.path.isfile(os.path.join(clean, "UEVRBackend.dll")))


def load_saved_uevr_dir() -> str:
    if not os.path.isfile(PATHS_FILE):
        return ""
    try:
        with open(PATHS_FILE, "r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                s = line.strip()
                if s.startswith("uevr_dir="):
                    val = s[len("uevr_dir="):].strip().rstrip("\\/")
                    if val:
                        return val
    except OSError:
        pass
    return ""


def save_uevr_dir(path: str) -> None:
    clean = path.strip().rstrip("\\/")
    if not clean:
        return
    os.makedirs(PROFILE_PLUGINS_DIR, exist_ok=True)
    with open(PATHS_FILE, "w", encoding="ascii", errors="ignore") as f:
        f.write(f"uevr_dir={clean}\n")


def resolve_uevr_dir() -> str:
    env_dir = os.environ.get("UEVR_DIR", "").strip().rstrip("\\/")
    if is_valid_uevr_dir(env_dir):
        return env_dir

    saved = load_saved_uevr_dir()
    if is_valid_uevr_dir(saved):
        return saved

    candidates = [
        os.path.join(REPO_ROOT, "UEVR"),
        os.path.join(os.path.dirname(REPO_ROOT), "UEVR"),
        r"C:\UEVR-fork",
        r"C:\UEVR",
    ]
    local_app = os.environ.get("LOCALAPPDATA", "")
    user_prof = os.environ.get("USERPROFILE", "")
    if local_app:
        candidates.append(os.path.join(local_app, "UEVR"))
    if user_prof:
        candidates.append(os.path.join(user_prof, "UEVR"))

    glob_patterns = [r"C:\UEVR*"]
    if user_prof:
        glob_patterns.append(os.path.join(user_prof, "Desktop", "UEVR*"))
        glob_patterns.append(os.path.join(user_prof, "Downloads", "UEVR*"))
    for pat in glob_patterns:
        matches = []
        for p in glob.glob(pat):
            if os.path.isdir(p):
                try:
                    matches.append((os.path.getmtime(p), p))
                except OSError:
                    matches.append((0.0, p))
        for _mtime, p in sorted(matches, reverse=True):
            candidates.append(p)

    seen = set()
    valid = []
    for cand in candidates:
        clean = cand.rstrip("\\/")
        if not clean:
            continue
        key = os.path.normcase(clean)
        if key in seen:
            continue
        seen.add(key)
        if is_valid_uevr_dir(clean):
            valid.append(clean)

    for v in valid:
        if is_ue58_uevr_dir(v):
            return v
    return valid[0] if valid else ""

PRESETS = [
    ("Neutral", "neutral"),
    ("Aim Forward", "aim_forward"),
    ("Reach Interact", "reach_interact"),
    ("Chest Socket", "chest_socket"),
    ("Shoulder Stow", "shoulder_stow"),
    ("Wave Demo (Both Arms)", "wave_demo"),
    ("Hip Right (Holster 2)", "hip_right"),
    ("Hip Left (Holster 3 / Reload)", "hip_left"),
    ("Chest Left (Gear / Tape)", "chest_left"),
    ("Temple Right (Zoom / Scan)", "temple_right"),
    ("Wrist Left (Radial / Tools)", "wrist_left"),
]


def is_game_running() -> bool:
    """Lightweight Win32 check without spawning heavy PowerShell processes."""
    try:
        hwnd = ctypes.windll.user32.FindWindowW("UnrealWindow", None)
        if hwnd:
            return True
    except Exception:
        pass
    try:
        out = subprocess.check_output(
            ["tasklist", "/FI", f"IMAGENAME eq {GAME_PROC}", "/NH"],
            text=True, stderr=subprocess.DEVNULL, timeout=2
        )
        return GAME_PROC.lower() in out.lower()
    except Exception:
        return False


def run_ps_async(action: str, extra_args, on_done):
    def worker():
        try:
            cmd = ["powershell", "-ExecutionPolicy", "Bypass", "-File", PS_SCRIPT, "-Action", action]
            if extra_args:
                cmd.extend(extra_args)
            proc = subprocess.run(cmd, capture_output=True, text=True, cwd=REPO_ROOT, timeout=120)
            out = (proc.stdout + "\n" + proc.stderr).strip()
            on_done(proc.returncode == 0, out or f"{action} finished (code {proc.returncode})")
        except Exception as exc:
            on_done(False, str(exc))
    threading.Thread(target=worker, daemon=True).start()


def check_hmd_async(uevr_dir: str, on_done):
    def worker():
        xr_exe = resolve_xr_check_exe()
        if not xr_exe:
            on_done(False, "XRCheck missing")
            return
        cmd = [xr_exe, "--json"]
        if uevr_dir:
            loader = os.path.join(uevr_dir, "openxr_loader.dll")
            if os.path.isfile(loader):
                cmd.extend(["--loader", loader])
        try:
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=8)
            txt = (proc.stdout or proc.stderr or "").strip()
            data = json.loads(txt) if txt.startswith("{") else {}
            ready = proc.returncode == 0 and bool(data.get("hmd_ready", False))
            label = "XR_SUCCESS" if ready else str(data.get("status", f"code {proc.returncode}"))
            on_done(ready, label)
        except Exception as exc:
            on_done(False, str(exc))
    threading.Thread(target=worker, daemon=True).start()


def http_get_json(path: str, timeout: float = 0.5):
    req = urllib.request.Request(API_BASE + path, method="GET")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8", errors="replace"))


def http_post(path: str, body: str = "", timeout: float = 1.5):
    data = body.encode("utf-8") if body else b""
    req = urllib.request.Request(API_BASE + path, data=data, method="POST")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read().decode("utf-8", errors="replace")


class CaretakerManager(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("CaretakerVR Studio v0.5.2 -- Consolidated VR Runtime")
        self.geometry("1020x770")
        self.configure(bg="#11151c")

        self.uevr_dir = resolve_uevr_dir()
        self.uevr_is_ue58 = is_ue58_uevr_dir(self.uevr_dir) if self.uevr_dir else False
        self.uevr_dir_var = tk.StringVar(value="")

        self._polling = True
        self._loaded_tuning = False
        self._hmd_ready = False
        self._hmd_status = "CHECKING..."
        self._last_hmd_check = 0.0
        self._telemetry_online = False
        self._game_seen_at = 0.0
        self._inject_in_flight = False
        self._last_virtual_push = False

        self.auto_runtime_var = tk.BooleanVar(value=True)
        self.virtual_hmd_var = tk.BooleanVar(value=False)
        self.v_preset_var = tk.StringVar(value="neutral")
        self.v_head_yaw = tk.DoubleVar(value=0.0)
        self.v_head_pitch = tk.DoubleVar(value=0.0)
        self.v_btns = {
            "l_grip": tk.BooleanVar(value=False),
            "r_grip": tk.BooleanVar(value=False),
            "l_trigger": tk.BooleanVar(value=False),
            "r_trigger": tk.BooleanVar(value=False),
            "l_a": tk.BooleanVar(value=False),
            "r_a": tk.BooleanVar(value=False),
            "l_b": tk.BooleanVar(value=False),
            "r_b": tk.BooleanVar(value=False),
            "l_stick_click": tk.BooleanVar(value=False),
            "r_stick_click": tk.BooleanVar(value=False),
        }

        self._build_style()
        self._build_ui()
        self._refresh_hmd_check()
        self.after(300, self._poll_status)
        self.after(1200, self._watchdog_tick)
        self.protocol("WM_DELETE_WINDOW", self._on_close)

    def _build_style(self):
        style = ttk.Style(self)
        style.theme_use("clam")
        style.configure("TFrame", background="#11151c")
        style.configure("Card.TFrame", background="#1b2230", relief="flat")
        style.configure("TLabel", background="#11151c", foreground="#e6edf3", font=("Segoe UI", 9))
        style.configure("Card.TLabel", background="#1b2230", foreground="#e6edf3", font=("Segoe UI", 9))
        style.configure("Muted.TLabel", background="#1b2230", foreground="#8b949e", font=("Segoe UI", 8))
        style.configure("Header.TLabel", background="#11151c", foreground="#58a6ff", font=("Segoe UI Semibold", 14))
        style.configure("TButton", background="#238636", foreground="#ffffff", padding=(10, 5), font=("Segoe UI Semibold", 9))
        style.map("TButton", background=[("active", "#2ea043")])
        style.configure("Sec.TButton", background="#21262d", foreground="#e6edf3", padding=(8, 5), font=("Segoe UI", 9))
        style.map("Sec.TButton", background=[("active", "#30363d")])
        style.configure("TCheckbutton", background="#1b2230", foreground="#e6edf3", font=("Segoe UI", 9))
        style.configure("Top.TCheckbutton", background="#11151c", foreground="#7ee787", font=("Segoe UI Semibold", 9))
        style.configure("TRadiobutton", background="#1b2230", foreground="#e6edf3", font=("Segoe UI", 9))
        style.configure("TNotebook", background="#11151c", borderwidth=0)
        style.configure("TNotebook.Tab", background="#1b2230", foreground="#c9d1d9", padding=(12, 6))
        style.map("TNotebook.Tab", background=[("selected", "#264f78")], foreground=[("selected", "#ffffff")])

    def _build_ui(self):
        top = ttk.Frame(self, padding=(14, 10))
        top.pack(fill="x")
        ttk.Label(top, text="CaretakerVR Studio v0.5.2", style="Header.TLabel").pack(side="left")

        self.badge_var = tk.StringVar(value="WAITING FOR GAME")
        self.badge_lbl = tk.Label(
            top, textvariable=self.badge_var, bg="#21262d", fg="#c9d1d9",
            font=("Segoe UI Semibold", 9), padx=10, pady=3
        )
        self.badge_lbl.pack(side="right")

        self.hmd_badge_var = tk.StringVar(value="HMD: CHECKING...")
        self.hmd_badge_lbl = tk.Label(
            top, textvariable=self.hmd_badge_var, bg="#30363d", fg="#c9d1d9",
            font=("Segoe UI Semibold", 9), padx=10, pady=3
        )
        self.hmd_badge_lbl.pack(side="right", padx=(0, 8))

        self.gui_badge_var = tk.StringVar(value="UEVR GUI: --")
        self.gui_badge_lbl = tk.Label(
            top, textvariable=self.gui_badge_var, bg="#21262d", fg="#8b949e",
            font=("Segoe UI Semibold", 9), padx=10, pady=3
        )
        self.gui_badge_lbl.pack(side="right", padx=(0, 8))

        bar = ttk.Frame(self, padding=(14, 0, 14, 8))
        bar.pack(fill="x")
        ttk.Checkbutton(bar, text="Auto-Runtime Active", variable=self.auto_runtime_var, style="Top.TCheckbutton").pack(side="left", padx=(0, 12))
        ttk.Button(bar, text="Launch VR (No GUI)", command=self._launch_vr_guarded).pack(side="left", padx=(0, 6))
        ttk.Button(bar, text="Launch Flatscreen", style="Sec.TButton", command=lambda: self._action("launch-flat")).pack(side="left", padx=4)
        ttk.Button(bar, text="Install Mod", style="Sec.TButton", command=lambda: self._action("install")).pack(side="left", padx=4)
        ttk.Button(bar, text="Apply Tuned Profile", style="Sec.TButton", command=lambda: self._action("apply-profile")).pack(side="left", padx=4)
        ttk.Button(bar, text="Hot-Reload Core", style="Sec.TButton", command=lambda: self._action("hot-reload")).pack(side="left", padx=4)
        ttk.Button(bar, text="Open FModel", style="Sec.TButton", command=self._open_fmodel).pack(side="right")

        path_bar = ttk.Frame(self, padding=(14, 0, 14, 8))
        path_bar.pack(fill="x")
        ttk.Label(path_bar, text="UEVR Folder:", style="TLabel").pack(side="left", padx=(0, 6))
        self.uevr_lbl = tk.Label(
            path_bar,
            textvariable=self.uevr_dir_var,
            bg="#0d1117",
            fg="#e3b341",
            anchor="w",
            padx=8,
            pady=3,
            font=("Consolas", 8),
        )
        self.uevr_lbl.pack(side="left", fill="x", expand=True, padx=(0, 8))
        self._update_uevr_label()
        ttk.Button(path_bar, text="Browse UEVR...", style="Sec.TButton", command=self._browse_uevr_dir).pack(side="right")

        nb = ttk.Notebook(self)
        nb.pack(fill="both", expand=True, padx=14, pady=(0, 10))

        self.tab_dash = ttk.Frame(nb, padding=10)
        self.tab_virtual = ttk.Frame(nb, padding=10)
        self.tab_tune = ttk.Frame(nb, padding=10)
        self.tab_logs = ttk.Frame(nb, padding=10)
        nb.add(self.tab_dash, text="Live Diagnostics")
        nb.add(self.tab_virtual, text="Virtual Headset (Design)")
        nb.add(self.tab_tune, text="IK & VR Tuning")
        nb.add(self.tab_logs, text="Live Logs")

        self._build_dash(self.tab_dash)
        self._build_virtual(self.tab_virtual)
        self._build_tune(self.tab_tune)
        self._build_logs(self.tab_logs)

        self.status_bar = tk.StringVar(
            value="Consolidated runtime ready. Zero UEVR GUI injection when headset (or Virtual HMD) is active."
        )
        tk.Label(self, textvariable=self.status_bar, bg="#0d1117", fg="#8b949e",
                 anchor="w", padx=12, pady=4, font=("Segoe UI", 8)).pack(fill="x", side="bottom")

    def _build_dash(self, parent):
        fields = [
            ("Runtime State", "runtime_state"),
            ("Pose Source", "pose_source"),
            ("Runtime / FPS", "runtime_fps"),
            ("HMD / Stereo Anchor", "hmd_stereo"),
            ("Gameplay Pawn", "pawn"),
            ("Arms Mode / Verified", "arms"),
            ("IK Wrist Error (L / R)", "ik_err"),
            ("UEVR ImGui Overlay", "uevr_gui"),
            ("Left Hand Focus", "focus_l"),
            ("Right Hand Focus", "focus_r"),
            ("Equipped / Mount", "equip_mount"),
            ("No-HMD Failsafe", "failsafe"),
            ("XInput Flags Mask", "xinput"),
            ("Input Context / Shift", "input_context"),
            ("Body Zones (L / R)", "body_zones"),
            ("Last VR Command", "last_command"),
            ("Core Version", "version"),
            ("Dual-Eye Lumen VR", "lumen_vr"),
        ]
        self.dash_vars = {}
        grid = ttk.Frame(parent, style="Card.TFrame", padding=14)
        grid.pack(fill="x")
        for idx, (label, key) in enumerate(fields):
            r = idx // 2
            c = (idx % 2) * 2
            ttk.Label(grid, text=label + ":", style="Muted.TLabel").grid(row=r, column=c, sticky="w", padx=(10, 6), pady=6)
            var = tk.StringVar(value="--")
            self.dash_vars[key] = var
            ttk.Label(grid, textvariable=var, style="Card.TLabel").grid(row=r, column=c + 1, sticky="w", padx=(0, 20), pady=6)
        grid.columnconfigure(1, weight=1)
        grid.columnconfigure(3, weight=1)

        quick = ttk.Frame(parent, padding=(0, 14, 0, 0))
        quick.pack(fill="x")
        ttk.Button(quick, text="Toggle IK Arms", style="Sec.TButton", command=self._toggle_ik).pack(side="left", padx=(0, 6))
        ttk.Button(quick, text="Inspect Hands", style="Sec.TButton", command=self._inspect_hands).pack(side="left", padx=6)
        ttk.Button(quick, text="Check HMD", style="Sec.TButton", command=self._refresh_hmd_check).pack(side="left", padx=6)
        ttk.Button(quick, text="Disable (Swap Out)", style="Sec.TButton", command=lambda: self._action("disable")).pack(side="left", padx=6)
        ttk.Button(quick, text="Enable Mod", style="Sec.TButton", command=lambda: self._action("enable")).pack(side="left", padx=6)
        ttk.Button(quick, text="Package Zip", style="Sec.TButton", command=lambda: self._action("package")).pack(side="left", padx=6)

    def _build_virtual(self, parent):
        card = ttk.Frame(parent, style="Card.TFrame", padding=16)
        card.pack(fill="both", expand=True)

        ttk.Checkbutton(
            card,
            text="Simulate Active VR Headset (Auto-Inject Headless + Full 6DoF VR Rig, Zero UEVR GUI)",
            variable=self.virtual_hmd_var,
            command=self._on_virtual_toggle
        ).grid(row=0, column=0, columnspan=3, sticky="w", pady=(0, 12))

        ttk.Label(card, text="6DoF Hand Pose Preset:", style="Muted.TLabel").grid(row=1, column=0, sticky="w", pady=(4, 6))
        pf = ttk.Frame(card, style="Card.TFrame")
        pf.grid(row=2, column=0, columnspan=3, sticky="w", pady=(0, 12))
        for i, (label, val) in enumerate(PRESETS):
            ttk.Radiobutton(pf, text=label, value=val, variable=self.v_preset_var, command=self._push_virtual_hmd).grid(
                row=i // 3, column=i % 3, sticky="w", padx=(0, 18), pady=4
            )

        ttk.Label(card, text="Decoupled Head Yaw Offset (deg):", style="Card.TLabel").grid(row=3, column=0, sticky="w", pady=6)
        ttk.Scale(card, from_=-45.0, to=45.0, variable=self.v_head_yaw, orient="horizontal", length=260,
                  command=lambda _v: self._push_virtual_hmd()).grid(row=3, column=1, sticky="w", pady=6)

        ttk.Label(card, text="Decoupled Head Pitch Offset (deg):", style="Card.TLabel").grid(row=4, column=0, sticky="w", pady=6)
        ttk.Scale(card, from_=-45.0, to=45.0, variable=self.v_head_pitch, orient="horizontal", length=260,
                  command=lambda _v: self._push_virtual_hmd()).grid(row=4, column=1, sticky="w", pady=6)

        ttk.Label(card, text="Virtual Controller Buttons:", style="Muted.TLabel").grid(row=5, column=0, sticky="w", pady=(12, 6))
        bf = ttk.Frame(card, style="Card.TFrame")
        bf.grid(row=6, column=0, columnspan=3, sticky="w", pady=(0, 10))
        btn_labels = [
            ("L Grip (Shift/Slot)", "l_grip"), ("R Grip (Grab/Slot)", "r_grip"),
            ("L Trigger", "l_trigger"), ("R Trigger", "r_trigger"),
            ("Left X (Interact2)", "l_a"), ("Right A (Jump/Inspect)", "r_a"),
            ("Left Y (Menu/Build)", "l_b"), ("Right B (Crouch/Drop)", "r_b"),
            ("L3 (Sprint/Kick)", "l_stick_click"), ("R3 (CamReset/Bar)", "r_stick_click"),
        ]
        for i, (lbl, key) in enumerate(btn_labels):
            ttk.Checkbutton(bf, text=lbl, variable=self.v_btns[key], command=self._push_virtual_hmd).grid(
                row=i // 2, column=i % 2, sticky="w", padx=(0, 18), pady=3
            )

        ttk.Label(
            card,
            text="Note: Virtual HMD settings are strictly runtime-only and never written to CaretakerVR.ini.\n"
                 "Toggling Virtual HMD OFF while running immediately pulls the mod cleanly back to flatscreen.",
            style="Muted.TLabel"
        ).grid(row=7, column=0, columnspan=3, sticky="w", pady=(12, 0))

    def _build_tune(self, parent):
        card = ttk.Frame(parent, style="Card.TFrame", padding=14)
        card.pack(fill="x")

        self.t_vars = {
            "arms_mode": tk.StringVar(value="auto"),
            "left_rot_offset_deg": tk.StringVar(value="0.0,0.0,0.0"),
            "right_rot_offset_deg": tk.StringVar(value="0.0,0.0,0.0"),
            "left_offset_cm": tk.StringVar(value="0.0,0.0,0.0"),
            "right_offset_cm": tk.StringVar(value="0.0,0.0,0.0"),
            "reach_m": tk.DoubleVar(value=2.0),
            "show_hand_ray": tk.BooleanVar(value=True),
            "remap_actions": tk.BooleanVar(value=True),
            "left_handed": tk.BooleanVar(value=False),
            "diegetic_slots": tk.BooleanVar(value=True),
            "shift_chords": tk.BooleanVar(value=True),
            "physical_gestures": tk.BooleanVar(value=True),
            "physical_ads": tk.BooleanVar(value=True),
            "decouple_hand_from_camera": tk.BooleanVar(value=True),
            "lock_right_stick_pitch": tk.BooleanVar(value=True),
            "lumen_preset": tk.StringVar(value="balanced"),
            "lumen_probe_downsample": tk.StringVar(value="32"),
            "lumen_refl_max_roughness": tk.DoubleVar(value=0.20),
            "lumen_reuse_gi_reflections": tk.BooleanVar(value=True),
        }

        row = 0
        ttk.Label(card, text="Arms Mode:", style="Card.TLabel").grid(row=row, column=0, sticky="w", pady=5)
        ttk.Combobox(card, textvariable=self.t_vars["arms_mode"],
                     values=["auto", "poseable", "ik", "follow", "off"], state="readonly", width=16).grid(row=row, column=1, sticky="w", pady=5)

        for label, key in [
            ("Left Rot Offset (p,y,r deg):", "left_rot_offset_deg"),
            ("Right Rot Offset (p,y,r deg):", "right_rot_offset_deg"),
            ("Left Pos Offset (x,y,z cm):", "left_offset_cm"),
            ("Right Pos Offset (x,y,z cm):", "right_offset_cm"),
        ]:
            row += 1
            ttk.Label(card, text=label, style="Card.TLabel").grid(row=row, column=0, sticky="w", pady=5)
            tk.Entry(card, textvariable=self.t_vars[key], bg="#0d1117", fg="#e6edf3",
                     insertbackground="#ffffff", width=26).grid(row=row, column=1, sticky="w", pady=5)

        row += 1
        ttk.Label(card, text="Hand Reach (m):", style="Card.TLabel").grid(row=row, column=0, sticky="w", pady=5)
        ttk.Scale(card, from_=0.6, to=4.0, variable=self.t_vars["reach_m"], orient="horizontal", length=200).grid(row=row, column=1, sticky="w", pady=5)

        row += 1
        ttk.Checkbutton(card, text="Show Hand Aim Ray (WidgetInteraction)", variable=self.t_vars["show_hand_ray"]).grid(row=row, column=0, columnspan=2, sticky="w", pady=3)
        row += 1
        ttk.Checkbutton(card, text="Remap VR Buttons -> Native Actions", variable=self.t_vars["remap_actions"]).grid(row=row, column=0, columnspan=2, sticky="w", pady=3)
        row += 1
        ttk.Checkbutton(card, text="Left-Handed Mode (Mirror Body Slots & Shift)", variable=self.t_vars["left_handed"]).grid(row=row, column=0, sticky="w", pady=2)
        ttk.Checkbutton(card, text="Diegetic Body Slots (8 Zones)", variable=self.t_vars["diegetic_slots"]).grid(row=row, column=1, sticky="w", pady=2)
        row += 1
        ttk.Checkbutton(card, text="Shift Chords (Off-Hand Grip Layer)", variable=self.t_vars["shift_chords"]).grid(row=row, column=0, sticky="w", pady=2)
        ttk.Checkbutton(card, text="Physical Gestures (Swing/Throw)", variable=self.t_vars["physical_gestures"]).grid(row=row, column=1, sticky="w", pady=2)
        row += 1
        ttk.Checkbutton(card, text="Physical Raise-to-Eye ADS", variable=self.t_vars["physical_ads"]).grid(row=row, column=0, columnspan=2, sticky="w", pady=2)
        row += 1
        ttk.Checkbutton(card, text="Decouple Camera From Right Hand", variable=self.t_vars["decouple_hand_from_camera"]).grid(row=row, column=0, columnspan=2, sticky="w", pady=3)
        row += 1
        ttk.Checkbutton(card, text="Lock Right Stick Pitch (Yaw-Only Turn)", variable=self.t_vars["lock_right_stick_pitch"]).grid(row=row, column=0, columnspan=2, sticky="w", pady=3)

        row += 1
        ttk.Label(card, text="Dual-Eye Lumen VR Preset:", style="Card.TLabel").grid(row=row, column=0, sticky="w", pady=(10, 4))
        ttk.Combobox(card, textvariable=self.t_vars["lumen_preset"],
                     values=["balanced", "performance", "ultra_gi_reuse", "off"], state="readonly", width=16).grid(row=row, column=1, sticky="w", pady=(10, 4))
        row += 1
        ttk.Label(card, text="Per-Eye Probe Downsample:", style="Card.TLabel").grid(row=row, column=0, sticky="w", pady=4)
        ttk.Combobox(card, textvariable=self.t_vars["lumen_probe_downsample"],
                     values=["16", "32", "64"], state="readonly", width=16).grid(row=row, column=1, sticky="w", pady=4)
        row += 1
        ttk.Label(card, text="GI-Reuse Reflection Max Roughness:", style="Card.TLabel").grid(row=row, column=0, sticky="w", pady=4)
        ttk.Scale(card, from_=0.05, to=0.40, variable=self.t_vars["lumen_refl_max_roughness"], orient="horizontal", length=200).grid(row=row, column=1, sticky="w", pady=4)
        row += 1
        ttk.Checkbutton(card, text="Re-use GI Rays for Reflections (Radiance Cache)", variable=self.t_vars["lumen_reuse_gi_reflections"]).grid(row=row, column=0, columnspan=2, sticky="w", pady=3)

        row += 1
        ttk.Button(card, text="Apply & Save Live", command=self._apply_tuning).grid(row=row, column=0, sticky="w", pady=(12, 0))

    def _build_logs(self, parent):
        self.log_box = scrolledtext.ScrolledText(
            parent, bg="#0d1117", fg="#c9d1d9", font=("Consolas", 9), wrap="none"
        )
        self.log_box.pack(fill="both", expand=True)

    def _set_status(self, msg: str):
        self.status_bar.set(msg)

    def _update_uevr_label(self):
        if not self.uevr_dir:
            self.uevr_dir_var.set("NOT FOUND -- install joeyhodge/UEVR (UE 5.8) and click Browse UEVR...")
            self.uevr_lbl.configure(fg="#e3b341")
        elif self.uevr_is_ue58:
            self.uevr_dir_var.set(f"{self.uevr_dir}  [UE 5.8 fork OK]")
            self.uevr_lbl.configure(fg="#7ee787")
        else:
            self.uevr_dir_var.set(f"{self.uevr_dir}  [WARNING: pre-UE 5.8 UEVR -- use joeyhodge/UEVR]")
            self.uevr_lbl.configure(fg="#e3b341")

    def _browse_uevr_dir(self):
        chosen = filedialog.askdirectory(
            title="Select joeyhodge/UEVR Folder (containing UEVRBackend.dll)",
            initialdir=self.uevr_dir if self.uevr_dir else os.path.expanduser("~"),
        )
        if not chosen:
            return
        if not is_valid_uevr_dir(chosen):
            messagebox.showwarning(
                "Invalid UEVR Folder",
                f"The selected folder does not contain UEVRBackend.dll:\n{chosen}\n\n"
                f"Please select your extracted joeyhodge/UEVR folder:\n{UEVR_FORK_URL}"
            )
            return
        clean = os.path.normpath(chosen)
        is_ue58 = is_ue58_uevr_dir(clean)
        if not is_ue58:
            messagebox.showwarning(
                "UEVR Version Mismatch Warning",
                f"UEVRBackend.dll in:\n{clean}\n\n"
                "appears to be stock pre-UE 5.8 UEVR.\n\n"
                "The Last Caretaker runs on Unreal Engine 5.8.2 (D3D12) and currently requires "
                "the joeyhodge/UEVR fork (ue57performance branch) until upstream praydog/UEVR "
                f"merges full UE 5.8 support:\n{UEVR_FORK_URL}\n\n"
                "Your selection will still be saved in case you are testing a newer upstream build."
            )
        try:
            save_uevr_dir(clean)
        except OSError as exc:
            messagebox.showerror("Save Failed", f"Could not save UEVR folder preference:\n{exc}")
            return
        self.uevr_dir = clean
        self.uevr_is_ue58 = is_ue58
        self._update_uevr_label()
        self._set_status(
            f"Saved UEVR folder: {clean}" + ("" if is_ue58 else " (WARNING: pre-UE 5.8 build)")
        )
        self._refresh_hmd_check()

    def _action(self, name: str, extra_args=None):
        args = list(extra_args or [])
        if self.uevr_dir and name in ("install", "enable", "inject", "launch-vr", "check-vr", "status", "apply-profile"):
            if "-UevrDir" not in args:
                args.extend(["-UevrDir", self.uevr_dir])
        self._set_status(f"Running {name}...")
        def done(ok: bool, out: str):
            self.after(0, lambda: self._after_action(name, ok, out))
        run_ps_async(name, args, done)

    def _after_action(self, name: str, ok: bool, out: str):
        last = out.splitlines()[-1] if out else name
        self._set_status(f"{name}: {last}")
        if not ok:
            messagebox.showerror(f"CaretakerVR ({name})", out)
        elif name in ("status", "install", "package", "disable", "enable", "apply-profile", "inject"):
            self._append_local_log(out)

    def _append_local_log(self, text: str):
        self.log_box.configure(state="normal")
        self.log_box.insert("end", "\n" + text + "\n")
        self.log_box.see("end")

    def _refresh_hmd_check(self):
        self._last_hmd_check = time.monotonic()
        self.hmd_badge_var.set("HMD: CHECKING...")
        self.hmd_badge_lbl.configure(bg="#30363d", fg="#c9d1d9")
        def done(ready: bool, label: str):
            def apply():
                self._hmd_ready = ready
                self._hmd_status = label
                if ready:
                    self.hmd_badge_var.set("HMD: READY")
                    self.hmd_badge_lbl.configure(bg="#1a472a", fg="#7ee787")
                else:
                    self.hmd_badge_var.set("HMD: NOT DETECTED")
                    self.hmd_badge_lbl.configure(bg="#4a3810", fg="#e3b341")
                self._set_status(f"HMD preflight: {'READY' if ready else 'NOT DETECTED'} ({label})")
            self.after(0, apply)
        check_hmd_async(self.uevr_dir, done)

    def _on_virtual_toggle(self):
        on = self.virtual_hmd_var.get()
        if on:
            self._set_status("Virtual HMD ENABLED (auto-runtime will inject headless when game runs).")
        else:
            self._set_status("Virtual HMD DISABLED -> pulling back to flatscreen.")
        self._push_virtual_hmd()

    def _push_virtual_hmd(self):
        if not self._telemetry_online:
            return
        lines = [
            f"active={'true' if self.virtual_hmd_var.get() else 'false'}",
            f"preset={self.v_preset_var.get()}",
            f"head_yaw_deg={self.v_head_yaw.get():.1f}",
            f"head_pitch_deg={self.v_head_pitch.get():.1f}",
        ]
        for key, var in self.v_btns.items():
            lines.append(f"{key}={'true' if var.get() else 'false'}")
        body = "\n".join(lines)
        def worker():
            try:
                http_post("/virtual_hmd", body, timeout=1.5)
                self._last_virtual_push = self.virtual_hmd_var.get()
            except Exception:
                pass
        threading.Thread(target=worker, daemon=True).start()

    def _watchdog_tick(self):
        if not self._polling:
            return
        if self.auto_runtime_var.get():
            running = is_game_running()
            if not running:
                self._game_seen_at = 0.0
                self._inject_in_flight = False
                if not self._telemetry_online:
                    self.badge_var.set("WAITING FOR GAME")
                    self.badge_lbl.configure(bg="#21262d", fg="#c9d1d9")
            else:
                now = time.monotonic()
                if self._game_seen_at == 0.0:
                    self._game_seen_at = now
                # Re-check HMD every 3 s while game is running and not yet injected.
                if not self._telemetry_online and (now - self._last_hmd_check) > 3.0:
                    self._refresh_hmd_check()

                effective_hmd = self._hmd_ready or self.virtual_hmd_var.get()
                if not self._telemetry_online:
                    if not self.uevr_dir:
                        self.badge_var.set("SET UEVR FOLDER")
                        self.badge_lbl.configure(bg="#4a3810", fg="#e3b341")
                    elif not effective_hmd:
                        self.badge_var.set("FLATSCREEN CLEAN (NO HMD)")
                        self.badge_lbl.configure(bg="#1f3a5f", fg="#79c0ff")
                    elif not self._inject_in_flight and (now - self._game_seen_at) >= 6.0:
                        self._inject_in_flight = True
                        extra = ["-UevrDir", self.uevr_dir]
                        if self.virtual_hmd_var.get() and not self._hmd_ready:
                            extra.append("-ForceInject")
                        self._set_status("Auto-Runtime: headset/Virtual HMD detected -> injecting headless (no UEVR GUI)...")
                        def done(ok: bool, out: str):
                            def finish():
                                self._inject_in_flight = False
                                if ok:
                                    self._append_local_log("[auto-runtime]\n" + out)
                                else:
                                    self._set_status("Auto-inject failed: " + (out.splitlines()[-1] if out else "error"))
                            self.after(0, finish)
                        run_ps_async("inject", extra, done)
                else:
                    if self.virtual_hmd_var.get() != self._last_virtual_push:
                        self._push_virtual_hmd()
        self.after(1500, self._watchdog_tick)

    def _launch_vr_guarded(self):
        if not self.uevr_dir:
            pick = messagebox.askyesno(
                "UEVR Folder Not Set",
                "CaretakerVR needs your UE 5.8 UEVR folder (containing UEVRBackend.dll).\n\n"
                "Browse for it now?"
            )
            if pick:
                self._browse_uevr_dir()
            if not self.uevr_dir:
                return
        if not self._hmd_ready and not self.virtual_hmd_var.get():
            go_flat = messagebox.askyesno(
                "No VR Headset Detected",
                f"OpenXR preflight reported: {self._hmd_status}\n\n"
                "Enable Virtual Headset mode to test VR without a headset, OR\n"
                "launch clean flatscreen instead?\n\n"
                "Yes = Launch Clean Flatscreen   |   No = Cancel"
            )
            if go_flat:
                self._action("launch-flat")
            return
        extra = ["-ForceInject"] if self.virtual_hmd_var.get() and not self._hmd_ready else []
        self._action("launch-vr", extra)

    def _inspect_hands(self):
        try:
            txt = http_post("/inspect", timeout=2.0)
            parsed = json.loads(txt)
            self._append_local_log("[inspect]\n" + json.dumps(parsed, indent=2))
            self._set_status("Hand & interaction inspection written to Live Logs.")
        except Exception as exc:
            self._set_status(f"Inspect failed (game offline?): {exc}")

    def _toggle_ik(self):
        try:
            http_post("/toggle_ik")
            self._set_status("Toggled PoseableIk arms.")
        except Exception as exc:
            self._set_status(f"Toggle IK failed: {exc}")

    def _apply_tuning(self):
        lines = [
            f"arms_mode={self.t_vars['arms_mode'].get()}",
            f"left_rot_offset_deg={self.t_vars['left_rot_offset_deg'].get()}",
            f"right_rot_offset_deg={self.t_vars['right_rot_offset_deg'].get()}",
            f"left_offset_cm={self.t_vars['left_offset_cm'].get()}",
            f"right_offset_cm={self.t_vars['right_offset_cm'].get()}",
            f"reach_m={self.t_vars['reach_m'].get():.2f}",
            f"show_hand_ray={'true' if self.t_vars['show_hand_ray'].get() else 'false'}",
            f"remap_actions={'true' if self.t_vars['remap_actions'].get() else 'false'}",
            f"left_handed={'true' if self.t_vars['left_handed'].get() else 'false'}",
            f"diegetic_slots={'true' if self.t_vars['diegetic_slots'].get() else 'false'}",
            f"shift_chords={'true' if self.t_vars['shift_chords'].get() else 'false'}",
            f"physical_gestures={'true' if self.t_vars['physical_gestures'].get() else 'false'}",
            f"physical_ads={'true' if self.t_vars['physical_ads'].get() else 'false'}",
            f"decouple_hand_from_camera={'true' if self.t_vars['decouple_hand_from_camera'].get() else 'false'}",
            f"lock_right_stick_pitch={'true' if self.t_vars['lock_right_stick_pitch'].get() else 'false'}",
            f"lumen_preset={self.t_vars['lumen_preset'].get()}",
            f"lumen_probe_downsample={self.t_vars['lumen_probe_downsample'].get()}",
            f"lumen_refl_max_roughness={self.t_vars['lumen_refl_max_roughness'].get():.2f}",
            f"lumen_reuse_gi_reflections={'true' if self.t_vars['lumen_reuse_gi_reflections'].get() else 'false'}",
        ]
        try:
            http_post("/config", "\n".join(lines))
            self._set_status("Applied live tuning & saved CaretakerVR.ini.")
        except Exception as exc:
            self._set_status(f"Could not apply live config (game offline?): {exc}")

    def _open_fmodel(self):
        if os.path.exists(FMODEL_EXE):
            subprocess.Popen([FMODEL_EXE], cwd=os.path.dirname(FMODEL_EXE))
            self._set_status("Launched FModel.")
        else:
            messagebox.showwarning("FModel Missing", f"Expected FModel at:\n{FMODEL_EXE}")

    def _poll_status(self):
        if not self._polling:
            return
        try:
            data = http_get_json("/status", timeout=0.35)
            self._telemetry_online = True
            rstate = data.get("runtime_state", data.get("pose_source", "none").upper())
            if rstate == "VR_ACTIVE":
                self.badge_var.set("VR ACTIVE")
                self.badge_lbl.configure(bg="#1a472a", fg="#7ee787")
            elif rstate == "VIRTUAL_VR":
                self.badge_var.set("VIRTUAL VR ACTIVE")
                self.badge_lbl.configure(bg="#2d333b", fg="#d2a8ff")
            elif rstate == "FLAT_PULLBACK":
                self.badge_var.set("PULLED TO FLAT")
                self.badge_lbl.configure(bg="#1f3a5f", fg="#79c0ff")
            elif rstate == "MENU_WAIT":
                self.badge_var.set("WAITING FOR WORLD")
                self.badge_lbl.configure(bg="#4a3810", fg="#e3b341")
            else:
                self.badge_var.set(rstate)
                self.badge_lbl.configure(bg="#1f3a5f", fg="#79c0ff")

            gui_open = bool(data.get("uevr_gui_open", False))
            self.gui_badge_var.set("UEVR GUI: OPEN" if gui_open else "UEVR GUI: HIDDEN")
            self.gui_badge_lbl.configure(
                bg="#4a3810" if gui_open else "#1a472a",
                fg="#e3b341" if gui_open else "#7ee787"
            )

            self.dash_vars["runtime_state"].set(rstate)
            self.dash_vars["pose_source"].set(data.get("pose_source", "none"))
            self.dash_vars["runtime_fps"].set(f"{data.get('runtime', 'none')} / {data.get('fps', 0):.1f} fps")
            self.dash_vars["hmd_stereo"].set(
                f"HMD={'on' if data.get('hmd_active') else 'off'} / stereo={'anchored' if data.get('stereo_anchored') else 'flat-2d'}"
            )
            self.dash_vars["pawn"].set(data.get("pawn", "none"))
            self.dash_vars["arms"].set(
                f"{data.get('arms_mode', 'off')} / verified={'YES' if data.get('poseable_verified') else 'no'}"
            )
            self.dash_vars["ik_err"].set(f"L={data.get('ik_err_l_cm', -1):.1f} cm / R={data.get('ik_err_r_cm', -1):.1f} cm")
            self.dash_vars["uevr_gui"].set("OPEN (Insert hides)" if gui_open else "HIDDEN (zero-GUI)")
            self.dash_vars["focus_l"].set(data.get("focus_l", "none"))
            self.dash_vars["focus_r"].set(data.get("focus_r", "none"))
            eq = data.get("equipped_actor", "none")
            mnt = "ladder" if data.get("on_ladder") else ("vehicle" if data.get("in_vehicle") else "foot")
            self.dash_vars["equip_mount"].set(f"{eq} / {mnt}")
            self.dash_vars["failsafe"].set("ACTIVE (2D protect)" if data.get("no_hmd_failsafe") else "off")
            self.dash_vars["xinput"].set(f"0x{int(data.get('xinput_flags', 0)):02X}")
            ictx = data.get("input_context", "gameplay")
            sh = "SHIFT" if data.get("shift_active") else "base"
            self.dash_vars["input_context"].set(f"{ictx} ({sh})")
            self.dash_vars["body_zones"].set(
                f"L={data.get('body_zone_l', 'none')} / R={data.get('body_zone_r', 'none')}"
            )
            self.dash_vars["last_command"].set(data.get("last_command", "none"))
            self.dash_vars["version"].set(data.get("version", "?"))
            lv_act = "ACTIVE" if data.get("lumen_vr_active") else "stock"
            self.dash_vars["lumen_vr"].set(
                f"{lv_act} ({data.get('lumen_preset', 'balanced')}, ds={data.get('lumen_probe_downsample', 32)}, r<={data.get('lumen_refl_max_roughness', 0.2):.2f})"
            )

            if not self._loaded_tuning and "tuning" in data:
                t = data["tuning"]
                self.t_vars["arms_mode"].set(t.get("arms_mode", "auto"))
                self.t_vars["left_rot_offset_deg"].set(t.get("left_rot_offset_deg", "0,0,0"))
                self.t_vars["right_rot_offset_deg"].set(t.get("right_rot_offset_deg", "0,0,0"))
                self.t_vars["left_offset_cm"].set(t.get("left_offset_cm", "0,0,0"))
                self.t_vars["right_offset_cm"].set(t.get("right_offset_cm", "0,0,0"))
                self.t_vars["reach_m"].set(float(t.get("reach_m", 2.0)))
                self.t_vars["show_hand_ray"].set(bool(t.get("show_hand_ray", True)))
                self.t_vars["remap_actions"].set(bool(t.get("remap_actions", True)))
                self.t_vars["left_handed"].set(bool(t.get("left_handed", False)))
                self.t_vars["diegetic_slots"].set(bool(t.get("diegetic_slots", True)))
                self.t_vars["shift_chords"].set(bool(t.get("shift_chords", True)))
                self.t_vars["physical_gestures"].set(bool(t.get("physical_gestures", True)))
                self.t_vars["physical_ads"].set(bool(t.get("physical_ads", True)))
                self.t_vars["decouple_hand_from_camera"].set(bool(t.get("decouple_hand_from_camera", True)))
                self.t_vars["lock_right_stick_pitch"].set(bool(t.get("lock_right_stick_pitch", True)))
                self.t_vars["lumen_preset"].set(t.get("lumen_preset", "balanced"))
                self.t_vars["lumen_probe_downsample"].set(str(t.get("lumen_probe_downsample", 32)))
                self.t_vars["lumen_refl_max_roughness"].set(float(t.get("lumen_refl_max_roughness", 0.20)))
                self.t_vars["lumen_reuse_gi_reflections"].set(bool(t.get("lumen_reuse_gi_reflections", True)))
                self._loaded_tuning = True

            logs = data.get("logs", [])
            if logs:
                self.log_box.delete("1.0", "end")
                self.log_box.insert("end", "\n".join(logs) + "\n")
                self.log_box.see("end")
        except (urllib.error.URLError, TimeoutError, json.JSONDecodeError, OSError):
            self._telemetry_online = False
            self.gui_badge_var.set("UEVR GUI: --")
            self.gui_badge_lbl.configure(bg="#21262d", fg="#8b949e")

        self.after(350, self._poll_status)

    def _on_close(self):
        self._polling = False
        self.destroy()


if __name__ == "__main__":
    app = CaretakerManager()
    app.mainloop()
