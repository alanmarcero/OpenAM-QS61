# OpenAM-QS61 changes

## 1.3.8
- Add top-level MIDI Learn and MIDI Unlearn items to every parameter right-click menu, an in-editor MIDI Learn status and confirmation banner (Esc or click to cancel), and friendly parameter names in the hover info bar while learning.
- Prioritize Esc to cancel active MIDI Learn before closing overlays or triggering panic, and ignore MIDI Channel Mode Messages (CC 120-127) during MIDI Learn.

## 1.3.7
- Switched Windows builds to `ClangCL` (`/O2 /clang:-O3`), added `H8/510` fast-memory and direct peripheral panel dispatch, hoisted `SG` ASIC atomic loads out of the 64-voice inner loop, and made `getProgramName` lock-free via the UI snapshot triple buffer.

## 1.3.6
- Displayed the plugin version (`v1.3.6`) in the bottom-right corner of the status bar, clear of hover readouts and the window resize grip.
- Excluded Python host processes (`python`, `python3*`, `pythonw`) from standalone last-session state persistence.
- Hardened Windows CI validation to verify the Release VST3 binary exists and fails the job if `pluginval` returns a non-zero exit code.

## 1.3.5
- Centered the pitch wheel and released held notes when hiding the keybed, panicking, or closing overlays, and made `Esc` close Browser and Settings overlays before triggering panic.
- Direct value entry pre-fills and parses formatted parameter values (including bipolar pitch wheel percentages), and resetting to default clears active MIDI CC overrides.
- Anchored Patch Browser and `+ SROM / SF2` popup menus, guarded buttons against right-click and Alt-click activation, and fixed Extended Settings ROM status layout.

## 1.3.4
- Right-click and Alt-click on a toolbar button or the master volume do nothing. Before, they ran the button, moved the volume to the pointer or reset it to 0 dB.
- The keybed octave labels read C1 to C6, so the third C is C3 as in the manual and the TRANSPOSE help. They read one octave high before.
- LOAD ROM, CHORD, RESET and INSPECTOR show their own hover help. RESET says that it reboots the unit and keeps the programs and settings in memory. Before, all four showed "Utility control".

## 1.3.3
- Alan M programs 3, 7, 14, 22, 24, 25, 33, 34 and 35 open their filter with velocity, as their source patches do. The translation had dropped that velocity, so program 24 played 31 dB and program 35 played 16.6 dB under the bank median.
- After a computer-keyboard key sets the transposition, one click on TRANSPOSE presses it again (it took two clicks).
- The plugin reports a 2982 s tail, which covers the longest release through the built-in delay and reverb and the Post-FX rack at maximum (it reported 3 s). A host that honors the tail can render up to 50 minutes past the last note.
- FX Mix changes ramp over 4 ms, so host changes to FX Mix no longer click.
- The menus of the faders, the FX mix bar, the sustain button and the wheels open at the clicked control (they opened at the left edge of the panel).
- Switch parameters such as Sustain Pedal restore as fully on or off when a session loads.
- The LIM button stays lit only while the limiter is on.
- The toolbar shows the current program when the editor opens (it showed Init at first).
- The A>B button is wide enough for its label in the Windows default font.
- Extended Settings no longer shows controls and buttons that the plugin does not use, and the MIDI tab drops Macros from its name.
- Standalone crash recovery checks the settings file the app writes.
- ROM auto-discovery searches only the folders the README lists. A ROM kept only in the older, undocumented folder no longer loads by itself; a ROM path saved in the settings still loads.
- The Guide names the file types the window accepts and no longer mentions a MID drag button.
- The README images show the PRESET1 bank, with the program name on the toolbar.
- The CMake project and targets are named OpenAMQS61 and OpenAMQS61Shot, and the README build commands use those names.
