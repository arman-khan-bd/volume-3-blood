# Volume 3 — Blood edition

A Blood-language port of [arman-khan-bd/volume-3](https://github.com/arman-khan-bd/volume-3):
control volume by scrolling the mouse wheel over the Windows taskbar or any
screen edge, with 24 OSD popup themes.

## What is ported (verified)

All decision logic from the C++ app, 1:1, in pure Blood:

| Original (C++) | Blood |
|---|---|
| `cpp/src/core/types.hpp` — Rect, edges, targets, 24 themes, zones, OSD/night config, volume math, accel, soft-start, night cap | `core.blood` |
| `cpp/src/core/config.cpp` — `volume3.ini` serialize/parse with the same sections, keys and clamps | `config.blood` (byte-compatible: both apps can share one ini) |
| `cpp/src/ui/osd_window.cpp` — per-theme size, effective accent, placement, fullscreen/enabled show rules | `osd.blood` (+ text preview renderer for every theme) |
| `cpp/src/input/mouse_hook.cpp` decision path — panic stop, fullscreen guard, hit-test, step/invert/accel, limits | `on_wheel` in `core.blood` |
| `cpp/tests/test_core.cpp` (5 tests) | `volume3_tests.blood` (8 tests, incl. guards + OSD) |

App shell (`main.blood`): interactive session (scroll up/down, mute,
theme, step, edge, night mode, panic stop `Ctrl+Alt+Shift+Esc` equivalent,
area highlight `Ctrl+Alt+V` equivalent, fullscreen guard, save ini) plus
CLI: `themes`, `gallery`, `osd`, `config`, `config show/init`, `simulate`.

```sh
export PATH="$HOME/.blood/bin:$PATH"
blood check && blood test && blood build -o volume3
./volume3                 # interactive
./volume3 gallery 65      # preview all 24 OSD themes
./volume3 simulate 960 1060 up 50
```

Verified on Linux with Blood v0.0.30: `blood check` ok, 8/8 tests pass,
binary builds and runs (288 KB).

## Windows tray app (FFI shim) + exe

`windows/host.c` is the small C shim Blood calls through `extern service`
(`windows.blood`): low-level mouse hook (`WH_MOUSE_LL`, swallows wheel /
middle-click inside scroll areas), tray icon + menu, global hotkeys
(`Ctrl+Alt+V` highlight, `Ctrl+Alt+Shift+Esc` panic stop), WASAPI master /
microphone / per-app / app-under-cursor volume + mute, layered OSD popup
window, click-through area highlight, autostart registry entry, and
`%APPDATA%\Volume 3\volume3.ini`. Blood polls its events and makes every
decision; on non-Windows the shim is a stub and the app runs interactive.

**Fullscreen video:** scrolling still changes volume (and the OSD still
shows) when a fullscreen video player (VLC, mpv, PotPlayer, MPC-HC, …) or
a browser showing YouTube / Netflix / Twitch / Prime Video / Disney+ /
Hulu / Vimeo / Dailymotion is active — set `allow_fullscreen_video=1`
(default) in `[general]`. Other fullscreen apps (games) stay guarded by
`disable_in_fullscreen`.

A Windows exe was cross-built from Linux (Blood `windows-x64` target +
llvm-mingw headers/import libraries for the shim and CRT):
`Volume3-Blood.exe`, generic x86-64 (old CPUs, no AVX2), Windows GUI subsystem, imports only system
DLLs. It has **not yet been run on a real Windows machine** — first run:
tray icon should appear, scroll over the taskbar / screen edge, then try
fullscreen YouTube and scroll at the bottom edge. On Windows with Blood +
MSVC Build Tools it also builds natively:

```powershell
blood build --target windows-x64 -o volume3.exe
```

Settings app: double-clicking the exe opens the full settings window
(left navigation like the C++ app): Quick Setup (edge picker, everyday
toggles), Scroll Areas (add/delete areas, name, edge, exact width/height
with chips, target, step, middle-click mute, invert), Volume Popup
(24 themes, 8 positions, accent colors, duration, display toggles),
OSD Gallery (all 24 themes with live preview card + Pop Live), Audio
Mixer (speakers, microphone, per-app sessions with assign-to-area), and
Advanced (min/max, jump cap, acceleration, night quiet, fullscreen
guard + fullscreen-video allow, config folder, panic stop, reset
defaults, RAM). Every change saves `volume3.ini` and applies live.
`--minimized` starts tray-only (autostart uses it).

Still missing vs the C++ app: the 24 hand-painted GDI+ OSD artworks
(the shim paints a themed popup with each theme's size/accent/placement
decided by Blood).

Blood is pre-alpha (no backward compatibility before 1.0), so treat this
as an experiment beside the C++ release, not a replacement for it yet.
