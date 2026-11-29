# SanAnSkateasTrickHUD

**TEST VERSION – This is an early testing release. It may contain bugs, visual issues, or unexpected behavior.**

A custom HUD plugin for **Grand Theft Auto: San Andreas**, designed to work alongside [GTA San AnSkateas](https://github.com/ryglizzy/GTA-San-AnSkateas).

SanAnSkateasTrickHUD replaces selected elements of the original trick HUD with a custom interface while leaving the original SanAnSkateas mod responsible for its gameplay mechanics.

## Features

- Custom circular HUD element based on `radardisc.png`.
- Multiplier display inside the ring.
- Compact horizontal multiplier progress bar.
- Custom trick quality labels:
  - CLEAN
  - OKAY
  - SKETCHY
  - BAIL
- Custom display of trick points with a fade-out effect.
- Hides selected original HUD elements to prevent duplicated information.
- Hides the custom HUD when the skateboard HUD is no longer detected.
- Automatically hides the HUD while the game is paused or in menus.
- Additional keyboard activation option.

## Activation

The custom HUD can be enabled in two ways:

**Controller/Keyboard**
- Press **L3 + R3 or J** to toggle the custom HUD.

**Keyboard**
- Press **K** to toggle the custom HUD.

The K key controls only the custom interface. It does not activate or modify SanAnSkateas itself.

## Requirements

- Grand Theft Auto: San Andreas.
- [GTA San AnSkateas](https://github.com/ryglizzy/GTA-San-AnSkateas).
- An ASI Loader compatible with GTA San Andreas.

**Tested with:** [**GTA San AnSkateas v1.2**](https://github.com/ryglizzy/GTA-San-AnSkateas/releases/tag/v1.2).

Compatibility with other versions has not been confirmed.

## Installation

1. Download and install [GTA San AnSkateas](https://github.com/ryglizzy/GTA-San-AnSkateas).
2. Download SanAnSkateasTrickHUD.
3. Copy `SanAnSkateasTrickHUD.asi` into your GTA San Andreas main game directory, where `gta_sa.exe` is located.
4. Copy the `SanAnskateas` folder included with this plugin into the same directory.
5. Make sure the folder structure looks like this:

```text
GTA San Andreas/
│
├── gta_sa.exe
├── SanAnskateas.asi
├── SanAnSkateasTrickHUD.asi
│
└── SanAnskateas/
    └── TrickHUD/
        └── radardisc.png
```

6. Launch the game and activate the custom HUD using **L3 + R3** or **K**.

**Important:** Do not rename or move `radardisc.png`. The plugin expects it at:

`SanAnskateas\TrickHUD\radardisc.png`

## Test Version – Important Notes

This is an experimental testing release and is still under development.

- Some features may not work correctly in every situation.
- HUD positioning, visibility, and fading may require further adjustments.
- Unexpected behavior or compatibility issues may occur.
- Compatibility has been tested with GTA San AnSkateas v1.2 only.

Feedback and bug reports are welcome. Please include a description of the situation and screenshots or logs when available.

## Project Scope

SanAnSkateasTrickHUD is a standalone companion plugin.

It does not replace the original SanAnSkateas mod and does not implement its trick, score, or multiplier mechanics. It captures selected HUD information and uses it to display a separate custom interface.

The goal is to provide a more compact and visually consistent trick HUD without modifying the original mod's gameplay functionality.

## Credits

- **[ryglizzy – GTA San AnSkateas](https://github.com/ryglizzy/GTA-San-AnSkateas)** – original skateboard mod.

## Disclaimer

This is an unofficial community-made companion plugin. It is not affiliated with or endorsed by the creators of Grand Theft Auto: San Andreas or GTA San AnSkateas.
