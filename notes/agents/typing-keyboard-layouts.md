# Typing of the Dead keyboard layouts

The original PC game decodes physical key positions through fixed US or UK tables, so AZERTY, QWERTZ and other
layouts typed the wrong characters. The port keeps scancode decoding (per-keyboard events, key-up tracking and
two-player separation all depend on it) and resolves each key through a selectable layout.

## Model

- `game::TypingKeyboard` (`src/game/typing_rules.h`): `US` and `UK` keep the original values and tables; `Auto` is the
  default; the presets are French/Belgian AZERTY, German/Swiss QWERTZ, Spanish, Italian, Swedish/Finnish, Norwegian,
  Danish and US Dvorak.
- `TypingKeyCharacter(scan, shift, keyboard, altGr)` returns printable ASCII (letters lower case) or 0. Preset tables
  cover the 48 main-block keys in `kLayoutScans` with base, Shift, AltGr and optional Shift+AltGr levels. Non-ASCII
  output (accents, `£`, `§`) returns 0 because the word banks are ASCII. Dead keys with an ASCII spacing form
  (`^ \` ~`) type that character in one keystroke. Space and the keypad are layout-independent.
- `game/` has no SDL dependency. Inside the game library, `Auto` falls back to the US table.

## Port

- `Platform::KeyCharacter` (`platform_sdl.cpp`) resolves `Auto` with `SDL_GetKeyFromScancode(scan, mods, false)`, ASCII
  only. SDL rebuilds its keymap when the Windows layout changes. Auto uses the process's active layout for both
  players; mixed keyboards need a preset.
- `play.cpp` tracks Shift and AltGr (right Alt, scancode 230) per keyboard. Windows' synthetic left Ctrl for AltGr is
  ignored. Typing, Drill and name entry, the online username prompt and leaderboard name entry all use the same
  resolver. Menus and shortcuts keep keycode mapping.
- SDL text events are deliberately unused for gameplay: they carry no keyboard id, have no key-up, and dead keys/IME
  delay or merge characters.

## Settings

- `.typing.ini` stores `keyboard_layout=<id>` (authoritative) plus legacy `keyboard=0/1` for older clients
  (`SerializeTypingSettings` / `ParseTypingSettings`). Without `keyboard_layout`, legacy `keyboard=1` stays UK and the
  legacy US default migrates to Auto.
- Options > Devices > Typing Keyboard and the Original popup's KEYBOARD TYPE row edit the same value through
  `World::SetPortTypingKeyboard`. The Devices row stays editable during runs.
