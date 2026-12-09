# KeyBeep

> **Origin story:** This app was born out of a real frustration — a slightly sticky keyboard that would occasionally miss the language-switch keypress. With no audible feedback, it was impossible to know whether the key registered or not, leading to typing in the wrong language. KeyBeep solves this by playing an instant sound on every designated hotkey press, giving you immediate confirmation that the key was heard.

Lightweight Windows tray application that plays a configurable sound every time a designated hotkey is pressed.

Useful as an audible confirmation for language-switch keys, mute/unmute keys, PTT buttons, macro keys, or any key you want tactile-style audio feedback for.

---

## Screenshots

| Main window | System tray | Installer |
|:-----------:|:-----------:|:---------:|
| ![Main window](foto/main_wind.png) | ![System tray](foto/win_tray.png) | ![Installer](foto/installer.png) |

---

## Features

- Global hotkey with optional modifiers (Ctrl / Alt / Shift / Win)
- 19 sound types, all played through MIDI Out: beeps plus General MIDI instruments (music box, celesta, vibraphone, marimba, kalimba, harp, ...) and percussion
- Sound plays reliably even after system sounds or volume OSD — uses a persistent MIDI Out handle
- Optional: switches the input language itself and verifies the switch landed (see below)
- Optional: a different sound for each language, so you hear which one is on
- Runs silently in the system tray; settings window on double-click
- Self-installer: copies itself to `%LOCALAPPDATA%\KeyBeep\` and adds autostart
- All settings saved to registry — survive reboots
- Single EXE, zero installer dependencies, ~80 KB

---

## Build

Requires Visual Studio 2017 / 2019 / 2022 (Community or higher).

```bat
build.bat
```

Produces:
- `KeyBeep.exe` — the main tray application
- `setup.exe` — installer wrapper (embeds `KeyBeep.exe` as resource, extracts and installs on run)

### Dependencies (all Windows built-in)
| Library | Used for |
|---|---|
| `user32.lib` | Window management, hooks, tray API |
| `kernel32.lib` | Threads, registry, file I/O |
| `shell32.lib` | Tray icon (`Shell_NotifyIcon`), `SHGetFolderPath` |
| `winmm.lib` | MIDI Out (`midiOutOpen`, `midiOutShortMsg`) |
| `comctl32.lib` | Common controls |
| `gdi32.lib` | GDI drawing |
| `advapi32.lib` | Registry API |

---

## Installation

### Option A — via setup.exe
Run `setup.exe`. It extracts and installs `KeyBeep.exe` to `%LOCALAPPDATA%\KeyBeep\` and adds it to Windows autostart.

### Option B — via tray menu
Run `KeyBeep.exe` directly, then right-click the tray icon → **Install (add to autostart)**.

### Uninstall
Right-click tray icon → **Uninstall**, or run `KeyBeep.exe /uninstall`.

---

## Usage

1. Double-click the tray icon (or right-click → **Open Settings**)
2. Click **Set Key** and press the desired key (with any modifiers held)
3. Check/uncheck **Ctrl / Alt / Shift / Win** if needed
4. Optional: check **Switch input language myself (and verify it switched)** (see below)
5. Check **Play a sound on the hotkey**, then pick one of two modes:
   - one sound for every press: choose it in **Sound type**, **Test** plays it;
   - **Different sound for each language**: choose a sound per language, each row
     has its own **Test** button.

   Only the controls of the active mode are enabled; with the sound off, none are.
6. Close the window: KeyBeep keeps running in the tray

### Reliable language switching

The Windows language hotkey (for example the grave accent key `` ` ``) acts on key
release and is cancelled when another key goes down while it is still held. When
you press `` ` `` and start typing quickly, the next letter often goes down before
`` ` `` comes up: KeyBeep beeps, but Windows does not switch. Tested on Windows 10
22H2: every such roll-over press was lost.

With **Switch input language myself** checked, KeyBeep:

1. swallows the hotkey, so the Windows hotkey does not run a second switch;
2. on key-down, asks the focused window for the next layout in your language list
   (`WM_INPUTLANGCHANGEREQUEST` with an explicit layout);
3. checks every 60 ms that the layout really changed and re-sends the request
   while it has not (up to 2 s); the check runs only after a press and stops as
   soon as the new layout is seen, nothing is polled between presses;
4. counts a second quick press from the pending target, so two presses always
   mean two switches;
5. writes every switch to `%LOCALAPPDATA%\KeyBeep\switch_log.txt`
   (tray menu: **Open language switch log**), with the result (`OK`,
   `OK-AFTER-RETRY`, `FAILED`, `FOCUS-CHANGED`, `SUPERSEDED`), the time it took and
   the application.

Keep the same key set as the Windows hotkey too: when KeyBeep is not running, or
the focused window runs as administrator (KeyBeep's hook does not see keys sent
to elevated windows), Windows switches as before.

### A sound per language

With **Different sound for each language** checked, the settings window lists
every language from your Windows language list with its own sound, and KeyBeep
plays the sound of the language it switches **to**. So you hear which language is
on without looking. Defaults: the first language gets *Marimba: up*, the second
*Vibraphone: ding-dong*. Choosing a sound in a language's list plays it.

Works best together with **Switch input language myself**: then KeyBeep knows the
target language for sure. When Windows does the switch, KeyBeep guesses the next
language in the list, and when the Windows switch is lost the sound is wrong too.
A language not in the list (added after KeyBeep started) uses the main sound.
Languages are read at startup.

### Sound types

Choosing a sound in the dropdown plays it, so you can listen through the list.

| Name | Instrument (General MIDI) | Notes |
|---|---|---|
| Beep low (400Hz) | Lead 1 (square) | G4 |
| Beep medium (800Hz) | Lead 1 (square) | G5 |
| Beep high (1200Hz) | Lead 1 (square) | D6 |
| Double Beep | Lead 1 (square) | G5, B5 |
| Music box: two notes | Music Box | C6, G6 |
| Celesta: soft chime | Celesta | E6 |
| Glockenspiel: ding | Glockenspiel | C6 |
| Vibraphone: warm | Vibraphone | E5 |
| Vibraphone: ding-dong | Vibraphone | G5, E5 |
| Marimba: tap | Marimba | C5 |
| Marimba: up | Marimba | C5, G5 |
| Kalimba: pluck | Kalimba | G5 |
| Harp: arpeggio | Orchestral Harp | C5, E5, G5 |
| Electric piano: chord | Electric Piano 1 | C5 + E5 |
| Steel drum | Steel Drums | G5 |
| Pizzicato strings | Pizzicato Strings | C5 |
| Wood block | percussion channel | Hi Wood Block |
| Claves | percussion channel | Claves |
| Triangle | percussion channel | Open Triangle |

To add a sound, append a line to the `SOUNDS` table in `main.cpp`: name, GM
program (or `DRUMS`), reverb, and up to 4 notes (key, velocity, start ms, length ms).
Each instrument gets its own MIDI channel at startup. Only append: the index is
what is saved in the registry.

---|---|
| Beep low (400 Hz) | Low MIDI tone, 80 ms |
| Beep medium (800 Hz) | Mid MIDI tone, 80 ms |
| Beep high (1200 Hz) | High MIDI tone, 80 ms |
| Double Beep | Two ascending MIDI tones |


---

## Technical notes

### Why MIDI instead of WASAPI / waveOut?
WASAPI and waveOut fail silently for ~100–300 ms after the Windows Audio Engine restarts — which happens every time the volume OSD plays a notification sound. MIDI Out (`winmm`) bypasses the audio engine and routes directly to the Microsoft GS Wavetable Synth, so it is unaffected.

### Persistent MIDI handle
`HMIDIOUT` is opened **once** at application startup (`WM_CREATE`) and kept open until exit (`WM_DESTROY`). Opening/closing the handle on every keystroke causes failures after system audio events. Instrument and volume are initialised once after open.

### Hook thread safety
The low-level keyboard hook (`WH_KEYBOARD_LL`) must return within `LowLevelHooksTimeout` (~300 ms) or Windows silently removes it. All sound playback runs on a dedicated worker thread (`CreateThread`) — the hook callback only posts a `WM_USER+10` message and returns immediately.

### Settings storage
```
HKCU\Software\KeyBeep
  VK      REG_DWORD   Virtual key code of the hotkey
  Ctrl    REG_DWORD   1 = Ctrl modifier required
  Alt     REG_DWORD   1 = Alt modifier required
  Shift   REG_DWORD   1 = Shift modifier required
  Win     REG_DWORD   1 = Win modifier required
  Sound   REG_DWORD   index into the SOUNDS table (0-18)
  Enabled REG_DWORD   1 = hook active
  SwitchLang REG_DWORD 1 = KeyBeep switches the input language itself
  SoundPerLang REG_DWORD 1 = play the sound of the target language
  LangSound_XXXX REG_DWORD sound index for language XXXX (LANGID in hex, e.g. 0409)
```

---

## Files

| File | Description |
|---|---|
| `main.cpp` | Main application source |
| `resource.h` | Resource IDs for main app |
| `app.rc` / `app.res` | Icon resource for main app |
| `setup.cpp` | Installer source (embeds KeyBeep.exe as RCDATA) |
| `setup_resource.h` | Resource IDs for installer |
| `setup.rc` / `setup.res` | Resources for installer |
| `build.bat` | Build script (auto-detects VS, builds both EXEs) |

---

## License

```
Copyright (c) 2026 Taras Pavlyk <djimbialo@gmail.com>. All rights reserved.

This software and its source code are the exclusive property of the copyright
holder, Taras Pavlyk. They are proprietary and confidential.

No part of this software, including its source code, binaries, design,
documentation or any portion thereof, may be copied, reproduced, modified,
adapted, translated, published, distributed, transmitted, sublicensed, sold,
rented, leased, or used to create derivative works, in whole or in part, by any
means or in any form, without the prior express written permission of the
copyright holder.

No license or right of any kind is granted to any third party. Any unauthorized
use, reproduction, or distribution of this software, or any portion of it, is
strictly prohibited and may result in civil and criminal liability.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHOR OR
COPYRIGHT HOLDER BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```
