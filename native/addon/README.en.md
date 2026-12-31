# LumaTape for OpenGL, Direct3D 9 and 11

[Русский](README.md) · **English**

If you’ve already set up the game, open LumaTape and launch the game as usual. With **In-game** and **Active window** selected, the effect starts when the game gains focus. If you paused it, click **Turn on**. The default shortcut to compare with the original is Ctrl+Shift+9.

The add-on processes frames inside 64-bit games. It requires [ReShade with full add-on support](https://reshade.me/#download) 6.9.1. Install ReShade separately.

**Using this version of ReShade in online games can get your account banned.** Check the game's rules before installing it. Turning off the effect in LumaTape leaves ReShade loaded.

## Set up each game once

1. Close the game. Run the official ReShade installer and select the game and its graphics API. You can skip DXVK and `.fx` files.
2. For a fresh profile, open the game’s `ReShade.ini`. Under `[ADDON]`, set the absolute path to the `add-ons` folder containing `LumaTape.addon64`. Add the section if it’s missing. This example assumes you installed LumaTape in `C:\Games\LumaTape`.

   ```ini
   [ADDON]
   AddonPath=C:\Games\LumaTape\add-ons
   ```

   If you already have a different path or other add-ons installed, keep your current ReShade settings. In that case, `LumaTape.addon64` needs to be in the existing add-on folder. Changing the folder may disable other add-ons.

3. In LumaTape, select **Performance → In-game**, then choose **Active window** and a built-in effect under **Game**. Launch the game.

If LumaTape keeps waiting, check for LumaTape on the **Add-ons** tab in ReShade. Restart the game after changing the path. To use window capture, select **Performance → Windows capture**.

On the **Game** tab, choose one of the five effects and a screen shape, including **Curved CRT**. Under **Screen → In-game framing**, fit the whole frame into 4:3 or crop it to fill the display. Windows capture stays off. A cursor drawn into the game frame moves with it. The Windows pointer may no longer line up with buttons.

## Updates and limitations

Before updating LumaTape, close any games using its add-on. Keep the `add-ons` folder at the same path. Games that share this folder will load the new module the next time they start. Separate copies of the add-on won’t update this way. Older v1 modules lack the new framing protocol.

All three APIs require full frames.

* **OpenGL** requires version 4.3 or later and a double-buffered, non-stereo SDR surface with 8 bits per channel. The `opengl` status does not establish exclusive fullscreen.
  Over Windows Remote Desktop (RDP), film grain stays still and looks a little softer to reduce bandwidth use. Animated grain returns when you play at the PC.
* **Direct3D 9** requires Shader Model 3 and SDR (XRGB or ARGB) without MSAA.
* **Direct3D 11** requires feature level 11.0 or higher without MSAA.

Exclusive fullscreen depends on the game and driver. The add-on does not support Direct3D 12 or 32-bit games.

To disconnect just one game, close it and restore its previous `ReShade.ini` settings. If you only added the `AddonPath` line, remove it. Other games can keep using the shared folder.

## Build from source

Run these commands from the repository root in a Visual Studio x64 environment. Point CMake to the [ReShade v6.9.1 include directory](https://github.com/crosire/reshade/tree/v6.9.1/include) with the original LF line endings. CMake verifies the SHA256 of each SDK header.

```powershell
cmake -S . -B build/addon -A x64 -DLUMATAPE_BUILD_ADDON=ON -DLUMATAPE_RESHADE_SDK=C:/src/reshade/include
cmake --build build/addon --config Release --target lumatape_addon
```

For the portable ZIP, pass `--addon build/addon/native/addon/Release/LumaTape.addon64` to `scripts/package-desktop.py`.

To build the whole portable app after compiling the add-on, run
`./scripts/build-desktop.ps1 -Addon build/addon/native/addon/Release/LumaTape.addon64`.
For `scripts/build-desktop.sh`, pass the add-on as the fourth argument after
the native install directory, version and output directory.
