# OERadiant

OERadiant is a Windows level and resource editor for Java ME versions of Orcs & Elves I, Orcs & Elves II and Wolfenstein RPG. It opens a game JAR, writes edits to a separate JAR, and can package changes as an `.oemod` for the matching base archive.

## Build

Install Visual Studio 2022 with **Desktop development with C++**, the Windows SDK and CMake 3.21 or newer. From the repository directory, run `build.bat`. The executable is written to `build-vs2022/Release/OERadiant.exe`.

The first configure downloads the pinned zlib and [Flat Patcher](https://github.com/new-thegrex-source/oe12_j2me_flatPatcher) source archives and checks their hashes. To develop against a local copy of the Flat Patcher, pass `-DOE_FLATS_PATCHER_DIR=C:/path/to/oe12_j2me_flatPatcher` to CMake. The optional OE2 weapon-expansion resource can be generated locally from your JAR following [the weapon-patch instructions](mods/j2me-weapons/README.md).

## Editing

Open an archive with **File → Open JAR** and select a map. **Save JAR** writes the modified game. Use **File → Export Mod** and **Install Mod** to share or apply an archive delta. Each delta identifies its game and exact base archive.

- **Orcs & Elves I / II** — wall geometry, grid collision, sprites, doors, dialogue and camera editing, level exits, level rebuilding and native wall textures. The menus expose features supported by the loaded edition.
- **Wolfenstein RPG** — native version 3 map polygons, wall lines and their collision, 32×32 tile passability, player start, sprite placement and edits, indexed map text, and native texture replacement. Supports the existing map slots and their BSP tree. **Dialogs** edits existing strings in the selected language. **Events** moves a group of existing triggers to an unoccupied cell and edits each trigger's initial enabled state. **Cutscenes** edits fixed keyframe positions and angles, with a camera view and a free view for moving the camera. Original script instructions, camera timing, player-relative fields and sampled camera motion are preserved. **File → JAR resources** can export and import raw entries, including maps and compiled classes. A structured weapon or script instruction editor for Wolfenstein RPG is not included.

This checkout ships editor source and its authored helpers. Game JARs, original game resources, decompiled game source and generated local patches are supplied separately.
