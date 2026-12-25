# Deep Space Waifu – PS Vita Port

An unofficial homebrew port of *Deep Space Waifu* for the PS Vita.

The project uses a custom native engine written in C++ and vita2d to recreate the original gameplay using assets extracted from your legally purchased PC copy.

**Important:**
- The VPK contains only the engine, not the original game files.
- You must extract the assets from your own PC copy.
- No original game assets are distributed through this repository or its releases.
- No additional plugins such as kubridge or libshacccg are required.

## Requirements

- PS Vita or PS TV with HENkaku/Ensō and VitaShell.
- Windows PC version of Deep Space Waifu (Steam or another store).
- Windows, Linux, or macOS.
- Python 3.10 or newer.
- Free disk space on the PC of about four times the size of the game.

## Installation

### 1. Download

Get the following files from [Releases](../../releases) or the latest GitHub Actions build:

- `DeepSpaceWaifu-Vita.vpk`
- `DSW-Vita-Extractor.zip`

### 2. Extract the Game Data

Run the extractor on your PC:

**Windows:**
1. Extract `DSW-Vita-Extractor.zip`.
2. Double-click `Extract.bat`.
3. The extractor automatically searches for Steam installations.
4. If the game is installed elsewhere, drag the game folder onto `Extract.bat`.

**Linux/macOS:**

```bash
./extract.sh "/path/to/Deep Space Waifu"
```

One run prepares everything the VPK needs: stages, menus, HUD, pictures, sounds, music, fonts and the picture packs. The finished files will be placed in:

```text
out/ux0/data/DeepSpaceWaifu/
```

The extractor opens the game with [AssetRipper](https://github.com/AssetRipper/AssetRipper) and downloads version 2.0.0 of it the first time. If you already have an AssetRipper export of the game, drag its `ExportedProject` folder onto `Extract.bat` instead of the game folder.

At the end it checks that nothing is missing. If something is, it stops with a list; the same messages are in `out/extract-log.txt`. A finished older result in `out` stays until the new one is complete.

The `work` folder holds AssetRipper and its export. You can delete it afterwards. On Linux and macOS the packs hold PNG pictures, which load slower and need more memory on the Vita than the DXT pictures made on Windows.

### 3. Copy Files to Your Vita

Using USB or FTP through VitaShell:

Copy the contents of:

```text
out/ux0/
```

to:

```text
ux0:/
```

Make sure the following file exists:

```text
ux0:data/DeepSpaceWaifu/manifest.json
```

If you already have older data on the Vita, delete the folders `gfx`, `packs` and `stages` in `ux0:data/DeepSpaceWaifu/` first. Keep `save.json`, it holds your progress.

**Important:** Do not copy the `DeepSpaceWaifu` folder into an existing `DeepSpaceWaifu` folder. This creates an incorrect directory structure.

### 4. Install the VPK

1. Copy `DeepSpaceWaifu-Vita.vpk` to your Vita.
2. Open it in VitaShell.
3. Install the VPK.
4. Delete the VPK afterwards.

You can now launch the game.

## Controls

### Original Stages

| Button | Function |
| --- | --- |
| Left Stick / D-Pad | Move ship |
| □ / ✕ / R | Shoot |
| △ / ○ / L | Use special ability |
| START | Pause / skip intro |
| L / R in Stage Menu | Change difficulty |

## Troubleshooting

**"Game data not found" or "manifest.json is missing"**

Make sure the following file exists:

```text
ux0:data/DeepSpaceWaifu/manifest.json
```

Check that the folder has not accidentally been copied one level too deep.

**Extractor permission errors**

- Extract the ZIP into a dedicated folder, e.g. `C:\DSW-Extractor`.
- Avoid installing it inside `Program Files`.
- If necessary, delete `%LOCALAPPDATA%\pip\cache` and restart the extractor.

**Python errors**

Delete the `.venv` folder next to `Extract.bat` and run it again.

**Missing graphics or sounds**

Check the following files:

```text
out/extract-log.txt
out/ux0/data/DeepSpaceWaifu/assets.txt
```

These files contain extraction information and error messages, not original game assets.

For additional debugging information on the Vita, check:

```text
ux0:data/DeepSpaceWaifu/vita-log.txt
```

## Legal Disclaimer

This is an unofficial fan project and is not affiliated with the developers or rights holders of Deep Space Waifu.

The repository and its releases do not contain or distribute original game files.

You must own a legally purchased copy of Deep Space Waifu to use the extractor.

**Please do not distribute or share your extracted game data.**
