[![EN](https://user-images.githubusercontent.com/9499881/33184537-7be87e86-d096-11e7-89bb-f3286f752bc6.png)](https://github.com/r57zone/PSPTVFullView/) **English** | 
[![RU](https://user-images.githubusercontent.com/9499881/27683795-5b0fbac6-5cd8-11e7-929c-057833e01fb1.png)](README.RU.md) [Русский](README.RU.md)

# PSP TV FullView
PSP plugin that stretches the image of PSP games and homebrew applications to fill the entire screen when the console is connected to a TV via a composite AV cable.

For some reason, Sony's engineers decided to restrict the image to the central area of the screen, even though the console itself is perfectly capable of full-screen output.

## Screenshots
[![Before and after photos](https://github.com/user-attachments/assets/18076875-7c58-4f3a-89da-793a82cdfe19)](https://github.com/user-attachments/assets/38bec118-27b4-4f2e-bc62-058d566d870b)

[![Menu photos]
(https://github.com/user-attachments/assets/3b2b3802-0b52-492f-b431-ab2a9186ff80)](https://github.com/user-attachments/assets/d205f853-d4ba-42a8-9cf5-c77885089b84)

## Features

- Uses the PSP's hardware scaler without copying video frames. Only a single output function is hooked, solely for rendering the menu.
- Built-in in-game menu with `16:9` and `4:3` modes (with black bars to preserve the original aspect ratio), as well as `max` (maximum screen coverage) and `original` (native size) modes for testing.
- Adjustable image width and height, as well as top and left offsets.
- Customizable button combination for opening the menu.

## Compatibility

| Configuration | Status |
|---|---|
| PSP-3000 09g, firmware 6.61, composite cable, 480i, CRT TV | Works perfectly |
| PSP-3000 04g | Likely compatible |
| PSP-3000 07g, PSP Go | Untested |
| PSP-2000, PSP-3000 03g | May be incompatible due to a different TV controller |
| PSP-1000, PSP Street | No TV output |
| Component cable (480i) | Untested |
| Progressive scan (480p) | Not supported |

The plugin is designed for 6.61 PRO-C and ARK 4/5.

If the image appears split into two halves on your TV (with the left and right halves swapped), try increasing the delay by setting `delay=3000` in the configuration file or through the menu.

## Bug Reports

Set `log=1`, launch a game, and create an issue. Attach `ms0:/fullview.txt` and specify your PSP model, firmware/CFW, cable type, and TV model.

## Installation

1. Extract the contents of `PSP.TV.FullView.zip` into the `seplugins` folder on your PSP memory stick.
2. Open `GAME.txt` (or create it if it doesn't exist) and add the following line:

   ```ini
   ms0:/seplugins/fullview.prx 1
   ```

3. Save the file.

## Controls

**L + R + Volume Down** opens the menu. The game continues running and does not receive these button presses (the analog stick remains unaffected).

## Download
>Requires a PSP with custom firmware (CFW).

**[Download](https://github.com/r57zone/PSPTVFullView/releases)**

## Building
`./build.sh` (using the PSPDev toolchain); tests: `tests/run.sh`.

## Credits
- [Claude AI](https://claude.ai) — for assistance with development.
- [mayuta212](https://github.com/mayuta212/PSP-TV-Fullscreen) — for the PSP TV Fullscreen project, from which the image scaling function, preset numbers, and early call mechanism for 480i were borrowed.
- [joesnose](https://github.com/joesnose/pspgo_fullscreen_plugin) — for information about display function identifiers and function lookup in export tables.
- [andy-man / FuSa SD](https://github.com/andy-man/psp-fusa-sd) — for general information about full-screen TV output.
- [PSPDEV](https://github.com/pspdev) — for development tools and SDK.
- The developers of the PRO and ARK custom firmwares — for their work and contributions to the PSP community.
- [ChatGPT](https://chatgpt.com) — for technical advice.

## Feedback
`r57zone@gmail.com`