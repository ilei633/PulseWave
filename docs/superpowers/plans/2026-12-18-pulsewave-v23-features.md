# PulseWave v2.3 Features Implementation Plan

> **For agentic workers:** Execute inline task-by-task using TDD (`test -> fail -> implement -> pass -> commit`).

**Goal:** Add persistent configuration & autostart, per-player volume isolation (keeping Discord untouched), smooth marquee text + background opacity, 2 new visualizer modes (`Sparks` & `Aura`), ultra-compact `TaskbarStrip` mode, global hotkeys, and click-through gaming overlay cleanly organized into a 2-tab Settings popover.

**Architecture:** All config serialization, marquee math, layout boxes (`StudioCard`, `MiniTile`, `TaskbarStrip`, 2-tab Settings popover), and analyzer/filter logic remain portable C++20 inside `pulse_core` with unit tests verified under both MSVC and strict GCC (`-Werror`). Platform integrations (`HKCU\...\Run` autostart, `ISimpleAudioVolume` session lookup, `RegisterHotKey`, `WS_EX_TRANSPARENT`, Direct2D translucent fill/marquee clipping/particles/aura) live in `src/win/`, with matching layout/marquee/mode support in `src/unix/`.

**Tech Stack:** C++20, CMake 3.20+, Direct2D / DirectWrite / `UpdateLayeredWindow`, WASAPI (`IAudioSessionManager2`, `ISimpleAudioVolume`), Windows SMTC, Win32 (`RegisterHotKey`, Registry), SDL2/OpenGL (`src/unix`), custom unit test harness (`ctest` + MinGW `g++`).

## Global Constraints
- Minimum supported Windows target: Windows 10 Build 17763+ (must not break Win 10 LTSC 2019 compatibility).
- `pulse_core` must remain OS-header free and compile cleanly with `-std=c++20 -Wall -Wextra -Wpedantic -Werror`.
- `PulseWave.exe` links MSVC runtime statically (`/MT`).
- Every new Settings control fits inside `460×258` default `StudioCard` without overlapping controls.

## Review Focus
- Corrupt or missing config file (`config.ini`) -> falls back safely to valid defaults without crashing or placing window offscreen.
- Monitor unplugged / multi-monitor coordinate shift -> saved `window_x`/`window_y` clamped onto active `MonitorFromPoint` `rcWork`.
- `player_volume_only` when no music session is open -> slider shows `Система` or gracefully stays non-destructive without muting Discord.
- Click-through `WS_EX_TRANSPARENT` enabled accidentally -> `Ctrl+Alt+O` global hotkey and tray menu always restore interactive clicks.
- Long Cyrillic/Unicode track titles in narrow boxes -> marquee scrolling clamps clean float offsets and clips via `PushAxisAlignedClip` without gibberish.

---

### Task 1: Portable AppConfig Serialization & Marquee Math (`pulse_core`)
**Files:**
- Create: `src/core/app_config.hpp`, `src/core/app_config.cpp`
- Create: `tests/test_app_config.cpp`
- Modify: `CMakeLists.txt`

- [ ] **Step 1:** Write failing unit tests in `tests/test_app_config.cpp` for `AppConfig` serialize/parse roundtrip, corrupt/out-of-range clamping, and `compute_marquee_offset()` ping-pong timing.
- [ ] **Step 2:** Run compiler/tests to confirm failure before implementation.
- [ ] **Step 3:** Implement `AppConfig`, `serialize_config`, `parse_config`, and `compute_marquee_offset` in `src/core/app_config.hpp/.cpp` and wire into `CMakeLists.txt`.
- [ ] **Step 4:** Build & run `ctest` + GCC `-Werror` to verify PASS.
- [ ] **Step 5:** Commit Task 1.

---

### Task 2: UI Layout for 6 Visualizer Modes, Taskbar Strip Mode & 2-Tab Settings Popover (`pulse_core`)
**Files:**
- Modify: `src/core/ui_layout.hpp`, `src/core/ui_layout.cpp`
- Modify: `tests/test_ui_layout.cpp`

- [ ] **Step 1:** Extend `LayoutMode` (`StudioCard`, `MiniTile`, `TaskbarStrip`) and `ControlId` (`ModeSparks`, `ModeAura`, `SettingsTabAppearance`, `SettingsTabSystem`, `CycleWindowMode`, `CycleBgOpacity`, `TogglePlayerVolume`, `ToggleGlobalHotkeys`, `ToggleClickThrough`, `ToggleAutostart`) and write failing tests in `tests/test_ui_layout.cpp`.
- [ ] **Step 2:** Run tests to confirm failure.
- [ ] **Step 3:** Implement compact 6-tab mode bar (`460×258`), `360×44` `TaskbarStrip` layout (`kStripWidth`/`kStripHeight`), and 2-tab Settings popover (`256×214`) in `ui_layout.cpp`.
- [ ] **Step 4:** Build & verify `ctest` + GCC `-Werror` pass with zero overlaps.
- [ ] **Step 5:** Commit Task 2.

---

### Task 3: Per-Player Audio Volume & Mute (`ISimpleAudioVolume`) in `WasapiCapture`
**Files:**
- Modify: `src/win/wasapi_capture.hpp`, `src/win/wasapi_capture.cpp`

- [ ] **Step 1:** Add `player_volume_only` mode (`set_player_volume_only`, `player_volume_only`, `has_active_player_volume`, `volume_target_label`) and `ISimpleAudioVolume` lookup/sync on `preferred_music_pid` sessions in `wasapi_capture.cpp`, keeping Discord & system volumes untouched when targeting the player.
- [ ] **Step 2:** Verify clean MSVC build (`PulseWave.exe`) and `ctest` pass.
- [ ] **Step 3:** Commit Task 3.

---

### Task 4: Rendering, 2-Tab Settings, New Modes (`Искры` & `Аура`), Marquee, Transparency, Global Hotkeys & Autostart (`VisualizerWindow` & `sdl_gl_window`)
**Files:**
- Modify: `src/win/visualizer_window.hpp`, `src/win/visualizer_window.cpp`
- Modify: `src/unix/sdl_gl_window.hpp`, `src/unix/sdl_gl_window.cpp`

- [ ] **Step 1:** Load/save `AppConfig` (`%APPDATA%\PulseWave\config.ini`), clamp restored position onto monitor `rcWork`, wire Windows autostart helper (`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`).
- [ ] **Step 2:** Render `TaskbarStrip` (`360×44`), `ModeSparks` (bass-driven glowing particle pool), `ModeAura` (layered harmonic beat halo), smooth D2D ping-pong marquee (`PushAxisAlignedClip`), translucent background fill opacity (`100% / 85% / 70%`), and 2-tab Settings popover + updated tray menu.
- [ ] **Step 3:** Implement `RegisterHotKey` (`Ctrl+Alt+Space`, `Left`, `Right`, `H`, `O`) and `WS_EX_TRANSPARENT` click-through toggle with tray & hotkey escape hatch.
- [ ] **Step 4:** Sync `src/unix/sdl_gl_window.hpp/.cpp` with `TaskbarStrip`, 6 visualizer modes, marquee helper, and config load/save.
- [ ] **Step 5:** Update `README.md`, build MSVC Release + `ctest` + GCC `-Werror` + live Win32 smoke verification script (`StudioCard`, `MiniTile`, `TaskbarStrip`, 2-tab Settings screenshots, autostart/config roundtrip test, `ExitCode=0`), inspect rendered PNGs, commit, merge to `main`, and summarize!
