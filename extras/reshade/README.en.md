# LumaTape for ReShade

[Русский](README.md) · English

If a game uses exclusive fullscreen, you can run the effect inside the game with [ReShade](https://reshade.me/). All five presets come in one file, `LumaTape.fx`. You don’t need the LumaTape app.

**Check whether the game allows ReShade first.** If you’re unsure about a multiplayer game with anti-cheat, use the desktop app in borderless mode. Compatibility depends on the game engine and ReShade version.

## Get started

1. Turn off the effect in the LumaTape app to avoid applying it twice. If the game already has ReShade, skip to step 3.
2. Close the game. Download the standard build of [ReShade](https://reshade.me/). Select the game executable and the graphics API it uses in the installer. You can skip the extra effect packs.
3. Copy just `LumaTape.fx` to ReShade’s shader folder, usually `reshade-shaders\Shaders` next to the game executable. If the folder doesn’t exist, press **Home** in the game to open ReShade and add the folder containing the file to **Settings → Effect search paths**.
4. On ReShade’s **Home** tab, click **Reload**, check **LumaTape** and choose a **Preset**. The default is **VHS Tape**. If the list is hidden, turn off **Performance Mode**.

**VHS Tape** adds grain and color trails. **VHS Light** dials both back. **Soft TV** softens edges and adds a glow to highlights. **CRT Classic** has distinct scanlines and phosphor stripes. **Subtle CRT** keeps them faint.

Uncheck **LumaTape** to see the original image. To remove the effect, close the game and delete the file you copied. This leaves ReShade and your other effects in place.

## How it differs from the app

ReShade processes the whole frame, including any menus and text the game draws. This effect leaves the window size, aspect ratio, screen shape and cursor position alone. Presets and hotkeys are independent of the LumaTape tray app. The grain pattern differs slightly in Direct3D 9.

The shader uses [the back buffer color space reported by ReShade](https://github.com/crosire/reshade-shaders/blob/slim/REFERENCE.md#macros). It supports SDR and has experimental support for linear scRGB and HDR10 PQ. HDR processing uses [203 nits as reference white](https://www.itu.int/dms_pub/itu-r/opb/rep/R-REP-BT.2408-8-2024-PDF-E.pdf) and preserves brighter highlights. The shader does not read the Windows SDR brightness setting.

The shader assumes SDR if the color space of an 8-bit buffer is unknown. For HLG or an unknown higher bit depth format, the **bypass** label means the effect leaves the image unchanged.

Tested with the ReShade FX 6.9.1 compiler. Exclusive fullscreen in individual games, HDR brightness on a physical display and frame rates still need testing on your hardware.
