# Lone Fungus Ultrawide Fix

[![Download](https://img.shields.io/github/v/release/metankus/lone-fungus-ultrawide-fix?label=download&style=flat-square)](https://github.com/metankus/lone-fungus-ultrawide-fix/releases/latest) [![Downloads](https://img.shields.io/github/downloads/metankus/lone-fungus-ultrawide-fix/total?style=flat-square)](https://github.com/metankus/lone-fungus-ultrawide-fix/releases)

An **ultrawide / widescreen fix for Lone Fungus** on PC. The game shows a 16:9 picture with black bars on wide screens; this mod fills 21:9 screens (e.g. 3440x1440) without stretching: Hor+ view, HUD position options, menus and dialogue boxes kept at their original size in the center. It also shows 120 FPS instead of 60 without changing the game speed.

**[Download the latest version](https://github.com/metankus/lone-fungus-ultrawide-fix/releases/latest)** (the `.zip` under Assets) and extract it into the game folder. Details below.

![Lone Fungus Ultrawide Fix at 3440x1440](images/screenshot.png)

## What it does

- Gameplay: the picture is widened to your screen's aspect ratio (Hor+). You
  see more of the room on the left and right; nothing is stretched or cropped.
  Screen fades, vignettes and full-screen effects cover the full width.
- Rooms that are narrower than your screen are shown at their full width, with
  black sides: there is nothing beyond their walls to show. The HUD stays in the
  same place on the screen in every room.
- The two final boss rooms keep the original width, because attacks there come
  in from the edges of the original picture.
- HUD: by default halfway between the screen edges and its original position.
  Can be moved to the edges or kept in the original position - see
  CONFIGURATION.
- Menus, dialogue boxes and boss names keep their original size in the center;
  their backgrounds are continued to the screen edges. The map uses the full
  width. The title screen, save slots and the intro stay 16:9 with black sides.

- 120 FPS: movement and scrolling are shown at 120 pictures per second on
  displays with at least 100 Hz. The game itself still runs at its normal speed
  (60 steps per second): between two steps the mod draws one more picture with
  everything halfway. Rotation, zoom and animation frames stay at 60. This adds
  about 8 ms of delay to the picture. Can be switched off with Fps=0.

The wide picture only applies when the game window is wider than 16:9. On a 16:9
or 16:10 screen the picture keeps its original shape and size.

## Installation

1. Open the game folder: in Steam, right-click Lone Fungus > Manage >
   Browse local files.
2. Copy winmm.dll and ultrawide.ini into that folder, next to
   Lone Fungus.exe.
3. Start the game in fullscreen.

## Configuration (ultrawide.ini)

```
[Ultrawide]
Enabled=1        1 = mod on, 0 = mod off
Hud=between      between = halfway between the edges and the center (default)
                 edges   = HUD at the screen edges
                 center  = HUD in the centered 16:9 area (original position)
HudAspect=0      Width of the area the HUD spreads over with Hud=edges, as an
                 aspect ratio, e.g. 21:9, 2.0 or 16:10. 0 = the whole screen.
                 Hud=between moves the HUD half of that distance.
Fps=120          120 = 120 pictures per second, 0 = the original 60
```

```
[Debug]
Log=1            1 = write a short ultrawide_log.txt into the game folder
```

Hud and HudAspect can be changed while the game is running: save the file and
the HUD moves within a few seconds. Enabled, Fps and Log need a restart. The ini
file is optional; without it the values above are used. Comments in the file
must be on their own lines (starting with ;), not after a value.

## Uninstall

Delete winmm.dll, ultrawide.ini and ultrawide_log.txt from the game folder
(also ultrawide_log_prev.txt and ultrawide_crash.dmp if they exist).
Do not delete anything else there: your saves are in the same folder.
The mod does not modify any game files or saves.

## Compatibility

- Tested at 3440x1440. Other ultrawide resolutions use the same code but are
  untested.
- Made for the Steam version of Lone Fungus (Windows, Steam build 15027460,
  version 1.1.14). Other versions are untested.
- Do not combine it with another mod that also uses a winmm.dll file.
- Linux / Steam Deck (Proton), untested: set the game's launch options to
   ```
   WINEDLLOVERRIDES="winmm=n,b" %command%
   ```
- The mod checks at startup that it finds everything it needs. If anything is
  missing it does not switch on at all (the log says "NOT active") and the
  game runs as without the mod. The 120 FPS part has its own check: if only
  that one fails, the game stays at 60.
- 120 FPS was tested on a 165 Hz display. It draws twice as many pictures at a
  higher internal resolution, so the graphics card has more to do.

## FAQ

**My antivirus complains about winmm.dll.**

The mod is a proxy DLL that the game loads instead of the Windows
winmm.dll. It forwards everything to the real one and changes the game's
rendering in memory. Heuristic scanners sometimes flag this technique. The full source code is in this repository.

**Does 120 FPS speed the game up?**

No. The game's own logic stays at 60 steps per second, only the number of
pictures doubles. More than 120 is not supported.

**The game's FPS counter jumps around or shows less than 120.**

When nothing on the screen moves, no extra picture is needed and none is
drawn, so the number drops.

**Something looks wrong.**

Please report it with a screenshot, your monitor resolution and the
ultrawide_log.txt file from the game folder.

## How it works

winmm.dll is a proxy of the Windows system library. When the game starts it
redirects a few functions of the game's engine (Clickteam Fusion) in memory:
each room's picture gets the window's aspect ratio, screen-pinned objects stay
in the centered 16:9 area, full-screen effects are widened and the HUD is moved
outwards. For 120 FPS the picture is drawn at a higher internal resolution, and
a second time while the engine waits for its next step. The game
files on disk are never changed.

The source code can be built with Visual Studio 2022 (C++ x86 build tools) by
running build.bat; the result is build\winmm.dll.

## Changes

### 1.1.1

- Texts, the life points in the save list and a few other glowing pictures
  were slightly blurred with 120 FPS on. They are as sharp as in the original.

### 1.1.0

- 120 pictures per second instead of 60 (needs a display with at least 100 Hz).
  The game speed does not change. New setting Fps in ultrawide.ini, 0 = off.

### 1.0.1

- Assist mode screen: its blue background ended at the old 16:9 border on
  ultrawide screens. It now covers the full width.

### 1.0.0

- First release.

## More mods

Other ultrawide fixes and mods: [metankus/Mods](https://github.com/metankus/Mods).
