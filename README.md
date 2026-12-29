<div align="center">

# E-Menu

**An in-game mod menu for Enshrouded, drawn right inside the game.**

![Platform](https://img.shields.io/badge/platform-Windows%20x64-0b0d14?style=for-the-badge&logo=windows&logoColor=white)
![Renderer](https://img.shields.io/badge/Vulkan-implicit%20layer-f59e38?style=for-the-badge&logo=vulkan&logoColor=white)
![Language](https://img.shields.io/badge/C%2B%2B-20-61d4c6?style=for-the-badge&logo=cplusplus&logoColor=white)
![Game](https://img.shields.io/badge/Enshrouded-1.0-f59e38?style=for-the-badge)

**Download: [www.enshrouded-menu.com/download](https://www.enshrouded-menu.com/download)**

<br><br>

<img src="docs/images/menu-tabs.gif" alt="E-Menu switching through its tabs" width="408">

<br><br>

<table>
  <tr>
    <td align="center"><img src="docs/images/panel-player.png" alt="Player tab" width="260"><br><b>Player</b></td>
    <td align="center"><img src="docs/images/panel-move.png" alt="Move tab" width="260"><br><b>Move</b></td>
    <td align="center"><img src="docs/images/panel-world.png" alt="World tab" width="260"><br><b>World</b></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/panel-build.png" alt="Build tab" width="260"><br><b>Build</b></td>
    <td align="center"><img src="docs/images/panel-camera.png" alt="Camera tab" width="260"><br><b>Camera</b></td>
    <td align="center"><img src="docs/images/panel-mods.png" alt="Mods tab" width="260"><br><b>Mods</b></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/panel-items.png" alt="Items tab" width="260"><br><b>Items</b></td>
    <td align="center"><img src="docs/images/panel-items-ammo.png" alt="Items tab, Ammo group" width="260"><br><b>Items: Ammo</b></td>
    <td align="center"><img src="docs/images/items-scroll.gif" alt="Scrolling the item list" width="260"><br><b>Item list</b></td>
  </tr>
</table>

</div>

---

## What it is

E-Menu is a Vulkan implicit layer that adds a glass style overlay menu to Enshrouded. Press **F2** (or **L3 + R3** on a controller) and the menu slides in on the right side of the screen. Every option takes effect immediately, and switching it off restores the original game code byte for byte.

- **No game files are modified.** The menu lives in its own DLL and is loaded by the Vulkan loader.
- **Pass-through everywhere else.** The layer only activates inside `enshrouded.exe`; every other Vulkan app sees an untouched pass-through layer.
- **Safe patching.** Every hook first verifies the original bytes. If a game update changed them, the option shows `N/A` instead of patching blind.
- **HDR aware.** On HDR10 displays the menu colours are re-encoded to PQ so white stays white instead of blinding.
- **Full controller support**, including Steam Input: the game stops receiving pad input while the menu is open.

## Features

| Tab | Options |
|---|---|
| **Player** | God Mode, One-Hit Kill, Infinite Stamina, Infinite Mana, No Fall Damage, Safe Fall Height, Infinite Oxygen, Infinite Frost, Infinite Shroud Timer, Critical Chance, Critical Damage, Melee / Ranged / Magic Damage, Max Comfort, XP Multiplier, Grant XP, Bonus Skill Points |
| **Move** | Run Speed, High Jump, Gravity, Fall Speed, Infinite Jumps, Fly (Build Mode), Fly (Look Direction), Walk Under Water, Swim in Air, Climb Any Slope, Glider Freedom, Teleport (save, return, up, down, map waypoint, 4 location slots) |
| **World** | Always Day, Freeze Time, Time of Day, Game Speed, Dumb Enemies, Transparent Water, Invisible Water, Water Glow |
| **Build** | Build Outside Altar, Build in Shroud, Build in Crypts, Altar From Any Distance, Build Range, Build Area Size, Block Material, Free Crafting, No Durability Loss, Max Stack Size, Dragged Item Amount |
| **Camera** | First Person, Stable Camera Distance, Camera Distance, Center Camera, Menu Brightness (HDR) |
| **Items** | Every item with its icon, search and group filter; **Give** puts any item (materials, food, ammo, blocks, weapons, armor, tools) straight into your backpack |
| **Mods** | Toggle for a Skill Tree data mod (applies after a restart) |

Sliders return to their default value to switch an option off. Toggles with a value (Water Glow, Camera Distance, Block Material, Max Stack Size, Safe Fall Height, Fly) show their slider once switched on.

## Cheat reference

Open the menu with `F2` (or `L3 + R3`), pick a tab, and click a row (or press `A`) to switch it on or off. There are three kinds of rows:

- **Toggle:** on or off.
- **Slider:** drag it (or use left / right on a controller). The option is off while the slider sits at its default value and on as soon as you move it.
- **Toggle with a value:** switch it on first; a slider appears below it.

An orange bar on the left of a row means the option is active. The header shows how many options are on. Switching an option off puts the game's original code back.

### Player

| Option | What it does | How to use |
|---|---|---|
| **God Mode** | Your character takes no damage. Healing still works. | Toggle. |
| **One-Hit Kill** | Any damage you deal to an enemy or creature drops its health to zero. | Toggle. |
| **Infinite Stamina** | Stamina is kept at its maximum, so sprinting, climbing and dodging never run out. | Toggle. |
| **Infinite Mana** | Mana is kept at its maximum, so spells can be cast without limit. | Toggle. |
| **No Fall Damage** | Landing from any height costs no health. | Toggle. |
| **Safe Fall Height** | Sets the height from which a fall starts to hurt. The game default is 8 m, with full damage from 16 m; the slider sets the first value and the second becomes double. | Toggle, then set 8 to 200 m (default 50 m). Switching it off restores 8 / 16 m. |
| **Infinite Oxygen** | Your breath under water never runs out. | Toggle. |
| **Infinite Frost** | The cold timer never runs out, so you do not freeze in cold areas. | Toggle. |
| **Infinite Shroud Timer** | The Shroud timer is held at 300 and never counts down, so you can stay in the Shroud indefinitely. | Toggle. |
| **Critical Chance** | Sets your chance to land a critical hit, for melee, ranged and magic. 100 % means every hit is a critical hit. | Toggle, then set 0 to 100 % (default 100 %). |
| **Critical Damage** | Multiplies the extra damage of your critical hits. | Slider 1.0x to 10.0x (1.0x = off). |
| **Melee / Ranged / Magic Damage** | Multiplies your damage of that type. | Sliders 1.0x to 20.0x (1.0x = off). |
| **Max Comfort** | Sets your comfort level, which decides how long the Rested buff lasts. | Toggle, then set 1 to 255 (default 60). Applies at the next comfort update, for example when you rest. |
| **XP Multiplier** | Multiplies all experience you earn. | Slider 1.0x to 20.0x (1.0x = off). |
| **Grant XP** | Adds experience right away; levels up through the game's own level-up. | Set the amount (100 to 100000), then click the toggle. It switches itself back off. |
| **Bonus Skill Points** | Adds extra skill points to your total. | Slider 0 to 300 (0 = off). |

### Move

| Option | What it does | How to use |
|---|---|---|
| **Run Speed** | Multiplies your horizontal movement speed. Jumping and falling are not affected. | Slider 1.0x to 3.0x (1.0x = off). |
| **High Jump** | Multiplies the upward speed of a jump. | Slider 1.0x to 5.0x (1.0x = off). |
| **Gravity** | Sets the gravity value. Lower is floatier; 0 means no gravity at all. | Slider 0 to 25 (25 = game default, off). |
| **Fall Speed** | Scales the maximum falling speed, so you sink slowly instead of dropping. | Slider 0.05x to 1.00x (1.00x = off). |
| **Infinite Jumps (E)** | The game no longer marks your jump as used, so you can jump again while in the air and keep climbing. | Toggle, then keep pressing jump in mid-air. |
| **Fly (Build Mode)** | Replaces your vertical speed with a small constant upward speed, so you float and slowly rise instead of falling. | Toggle. Switch it off to come back down. |
| **Fly (Look Direction)** | Your vertical movement follows the camera: look up to rise, look down to descend, while moving as normal. | Toggle, then set the speed 1.0 to 20.0 (default 7.5). |
| **Walk Under Water** | The game no longer switches you to swimming, so you walk along the bottom of lakes and the sea. | Toggle. Combine with Infinite Oxygen. |
| **Swim in Air** | Puts you in the swimming state everywhere, so you can swim through the air in any direction. | Toggle. |
| **Climb Any Slope** | Raises the game's slope limits (45 / 55 / 65 degrees) to almost 90 degrees, so you can walk up near-vertical terrain. | Toggle. Switching it off restores the original limits. |
| **Glider Freedom** | Lifts the glider's pitch limits so you can point it upward and climb, and changes how fast it turns. | Toggle, then open the glider. |
| **Teleport** | Shows your current position (X, Y, Z). **Save** stores it, **Teleport** takes you back to the saved spot, **Up 5** / **Down 5** move you 5 units up or down. | Buttons. The position appears once you have moved a little after loading in. |
| **To Waypoint** | Teleports you to the waypoint you set on the map. You arrive 50 m above it. | Set a waypoint on the map (after the menu loaded), then press the button. Turn on No Fall Damage first. |
| **Location slots** | Four saved spots. **Set N** stores where you stand, **Go N** takes you there. The spots are kept between sessions. | Buttons. |

### World

| Option | What it does | How to use |
|---|---|---|
| **Always Day** | Holds the world clock at 12:00 midday. | Toggle. The clock continues when switched off. |
| **Freeze Time** | Stops the world clock at the moment you switch it on. | Toggle. When switched off, the clock jumps to the real time and runs on. |
| **Time of Day** | Holds the world clock at the hour you choose. Wins over Always Day. | Toggle, then set 0 to 23.5 h (default 12 h). |
| **Game Speed** | Speeds up or slows down the game world (enemies, physics, animations, crafting and plant timers, day and night). Menus and sound are not affected. | Slider 0.25x to 4.0x (1.0x = normal). Only in your own world. |
| **Dumb Enemies** | Enemies no longer switch to combat and do not build up awareness of you. Enemies that are already fighting keep fighting until they give up. | Toggle. Also stops enemies from attacking your tamed animals and NPCs. |
| **Transparent Water** | Makes water see-through. | Toggle. |
| **Invisible Water** | Water is not drawn at all; you still swim in it. | Toggle. |
| **Water Glow** | Sets how strongly water glows. | Toggle, then set 0 to 50 (default 25). |

### Build

| Option | What it does | How to use |
|---|---|---|
| **Build Outside Altar** | You can build outside the area of a Flame Altar. | Toggle. |
| **Build in Shroud** | You can build inside the Shroud. | Toggle. |
| **Build in Crypts** | You can build inside crypts and other closed areas. | Toggle. |
| **Altar From Any Distance** | The game treats you as standing in range of a Flame Altar wherever you are. | Toggle. |
| **Build Range** | How far away from you build parts can be placed. | Slider 3 to 32 (3 = game default, off). |
| **Build Area Size** | Makes the build and dig area of your tool larger for every size step except the smallest. | Slider 1.0x to 5.0x (1.0x = off, the original sizes come back). |
| **Block Material** | Every block you place uses the chosen material, whatever is selected in the build menu. The value is the game's internal material id. | Toggle, then pick an id from 0 to 255 (default 167). |
| **Free Crafting** | Recipes cost no materials. | Toggle. |
| **No Durability Loss** | Weapons and tools no longer wear down. Repairing still works. | Toggle. |
| **Max Stack Size** | Raises how many items fit in one stack. Only items that already stack are affected; single items stay single. | Toggle, then set 10 to 9990 (default 999). |
| **Dragged Item Amount** | Sets how many items a stack has while you drag it in the inventory. | Toggle, then set 1 to 9999 (default 100), then drag a stack. |

### Camera

| Option | What it does | How to use |
|---|---|---|
| **First Person** | Switches the camera to first person. | Toggle. |
| **Stable Camera Distance** | Stops the game from rescaling the camera distance on its own. | Toggle. |
| **Camera Distance** | Sets how far the camera sits behind your character. | Toggle, then set 0 to 20 (default 4). |
| **Center Camera** | Removes the over-the-shoulder offset, so the camera sits straight behind your character. | Toggle. |
| **Menu Brightness (HDR)** | Brightness of the menu itself on an HDR screen. Off uses the Windows brightness for SDR content of your monitor. | Toggle, then set 80 to 480 nits (default 200). |

### Items

A list of every item in the game with its icon, rarity colour, category and stack size, taken from the [Enschrouded-Items](https://github.com/Shirenz0/Enschrouded-Items) catalogue.

| Option | What it does | How to use |
|---|---|---|
| **Search** | Shows only items whose name contains the text. | The search field is ready as soon as you open the tab: just type. **X** clears it. While the menu is open, keys go to the menu, not the game. |
| **Group** | Materials, Food, Ammo, Building, Weapons, Armor, Tools, Other or All. | `<` and `>` next to the group name. |
| **Amount** | How many items **Give** puts in: 1, 10, 100 or one full stack. | Pick one of the four buttons. |
| **Give** | Puts the item into your backpack through the game's own item code, so it tops up existing stacks first, then fills free slots, and is saved like any item you picked up. If the backpack is full, what fits is kept. | Press **Give** on a row; the button shows how many you get. Every item can be given. If the chosen amount is more than the item allows, you get the maximum: a weapon or armor piece always comes as 1, a stack never goes past its stack size. |

Give works in your own world (single player, or a world you host) while you are the only player in it. On a dedicated server, or with friends in your world, it stays off for now.

**Setting up the catalogue.** E-Menu does not ship any game pictures. Download or clone [Enschrouded-Items](https://github.com/Shirenz0/Enschrouded-Items) and put the path of that folder on the first line of `%LOCALAPPDATA%\EnshroudedMenu\items-path.txt`, for example:

```
D:\Games\Enschrouded-Items
```

Without that file, E-Menu looks in `%LOCALAPPDATA%\EnshroudedMenu\items` (the folder must contain `data\items.json` and `images\icons`). The Items tab says so when it cannot find the catalogue.

### Mods: Skill Tree Mod

The **Skill Tree Mod (Beta)** row switches the *Free Skills & Upgrades* data mod on or off. With it on, **the entire skill tree is unlocked**: every skill node costs zero skill points, so you can pick every node in the tree instead of choosing a build. Depending on its own settings, the mod can also give extra skill points per level, make upgrade recipes and gear upgrades free and speed up XP gain.

- The mod is separate from E-Menu: it runs through the Enshrouded mod loader and lives in the game folder under `mods\free-skills\`. Without it the row shows `N/A`.
- The toggle only changes the `enabled=` line in `mods\free-skills\config.txt`. Everything else in that file stays as it is; edit it there to change the mod's own options.
- Mods are loaded when the game starts, so **restart the game** after switching it. The row shows "Restart game to apply" as a reminder.

## Dedicated servers (E-Menu Server)

> **Status: in testing.** The server module is not part of the current download yet. This section describes how it works so server owners know what is coming.

E-Menu also runs on an **Enshrouded dedicated server**. On a server the game logic runs server-side, so client cheats such as Run Speed or Infinite Mana are overruled by the server. E-Menu Server solves that: a small module loaded into `enshrouded_server.exe` applies the cheats on the server itself, switched from the **in-game text chat**.

### How it works

- The module is a drop-in `powrprof.dll` next to `enshrouded_server.exe`. It forwards the real Windows functions and adds E-Menu. Remove the file and the server is vanilla again.
- It reads `emenu-server.json` from the server folder and reloads it within a few seconds when you change it, no restart needed.
- Commands are chat lines that start with `$em1 `. They are **not hidden**: everyone on the server sees who switched what.
- Every cheat is found by its byte pattern at start. If a game update moved one, only that cheat is disabled and logged; the server keeps running.
- It logs to `logs/<date>.emenu.log` in the server folder (accepted and refused commands, pattern results). Codes are never logged.
- Text chat must be on in `enshrouded_server.json` (`"enableTextChat": true`).

### Who may use what

Only players listed in `emenu-server.json` can switch anything, and only the cheats in their `allow` list:

```json
{
  "version": 1,
  "players": [
    {
      "steamId": "7656119xxxxxxxxxx",
      "name": "label for yourself",
      "code": "a secret only this player knows",
      "plain": true,
      "allow": ["*"],
      "on": { "mana": "on" }
    }
  ]
}
```

- `steamId`: the player's Steam ID (64-bit). The server reads the sender's Steam ID from the game session, not from the chat text.
- `allow`: the chat keys this player may use, or `["*"]` for all of them.
- `plain: true`: this player may type short commands (`$em1 <cheat> <value>`) directly in chat. Without it, a command must carry a signature made with the player's `code` (for E-Menu clients that send commands for you).
- `on`: cheats that are switched on for this player as soon as the config loads.

### Chat commands

```
$em1 mana on               per-player cheat on
$em1 mana off              and off again
$em1 always_day on         server-wide cheat
$em1 build_area_size 3     cheats with a value take the value instead of on
$em1 freeze_time off
```

**Per-player cheats** only affect the player who switched them: `god`, `mana`, `stamina` and `oxygen`. After `on`, do the matching action once within 10 seconds so the server can link the cheat to your character: cast a spell (mana), take a little damage (god), sprint or dodge (stamina), dive under water (oxygen).

**Server-wide cheats** affect the whole world and every player on it. Their chat key is the menu name in lower case with underscores, for example `kill` (one-hit kill), `always_day`, `freeze_time`, `run_speed`, `build_outside_altar`, `build_in_shroud`, `build_in_crypts`, `altar_from_any_distance`, `build_area_size`, `block_material`. Purely visual options (water, camera, menu brightness) have no effect on a server.

## Screenshots

<img src="docs/images/items-scroll.gif" alt="Scrolling through the item list with icons and Give buttons" width="408">

| | |
|---|---|
| ![Player tab in game](docs/images/menu-player.png) | ![Move tab in game](docs/images/menu-move.png) |
| ![World tab in game](docs/images/menu-world.png) | ![Build tab in game](docs/images/menu-build.png) |
| ![Camera tab in game](docs/images/menu-camera.png) | ![Mods tab in game](docs/images/menu-mods.png) |
| ![Items tab in game](docs/images/menu-items.png) | ![Items tab, Ammo group, in game](docs/images/menu-items-ammo.png) |

![Flying over the landscape](docs/images/flight.gif)

![In game, menu closed](docs/images/in-game.png)

## Controls

| | Keyboard and mouse | Controller |
|---|---|---|
| Open / close | `F2` | `L3 + R3` (both sticks pressed), `B` closes |
| Move between rows | mouse | D-pad or left stick |
| Toggle / press | click | `A` |
| Change a slider | drag | left / right (hold to speed up) |
| Switch tab | click the tab | `LB` / `RB` |

While the menu is open the game does not receive keyboard, mouse or controller input, so your character stays put.

## Installation

### Installer (recommended)

1. Download `EnshroudedMenu-<version>.msi` from [www.enshrouded-menu.com/download](https://www.enshrouded-menu.com/download).
2. Run it. It installs for your Windows user only and needs no administrator rights. Nothing is placed in the game folder.
3. Start Enshrouded. A small `E-Menu` toast appears in the top right corner; press `F2`.

The installer is not code-signed, so Windows SmartScreen may show "Windows protected your PC". Click **More info**, then **Run anyway**.

**Uninstall:** Windows Settings → Apps → Installed apps → *E-Menu for Enshrouded* → Uninstall.
**Update:** run the newer `.msi`; it replaces the old version.

### Manual install

E-Menu is a regular Vulkan implicit layer: one DLL plus its JSON manifest. The `.zip` on the [download page](https://www.enshrouded-menu.com/download) contains both plus an `INSTALL.txt`.

1. Build `EnshroudedMenu.dll` (see below), or take it from the `.zip` on the [download page](https://www.enshrouded-menu.com/download).
2. Put `EnshroudedMenu.dll` and `layer/EnshroudedMenu.json` together in a folder, for example `%LOCALAPPDATA%\EnshroudedMenu\layer\`.
3. Register the manifest for your user: add a `DWORD` value named after the full path of the JSON file, with data `0`, under

   ```
   HKEY_CURRENT_USER\Software\Khronos\Vulkan\ImplicitLayers
   ```

4. Start Enshrouded. A small `E-Menu` toast appears in the top right corner; press `F2`.

**Uninstall:** delete the registry value and the folder.
**Disable temporarily:** set the environment variable `DISABLE_ENSHROUDED_MENU=1`.
**Log file:** `%LOCALAPPDATA%\EnshroudedMenu\menu.log`

## Building

Requirements:

- Windows x64, MSVC (Visual Studio 2022 or newer), C++20
- [Dear ImGui](https://github.com/ocornut/imgui) 1.91.9 with `backends/imgui_impl_vulkan`
- [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) 1.4.304
- [nlohmann/json](https://github.com/nlohmann/json) 3.11.3 (single header `nlohmann/json.hpp`, for the item catalogue)

Build a 64-bit DLL from `src/*.cpp` plus the ImGui core and Vulkan backend sources, with:

- defines `VK_NO_PROTOTYPES`, `IMGUI_IMPL_VULKAN_NO_PROTOTYPES`, `VK_USE_PLATFORM_WIN32_KHR`, `WIN32_LEAN_AND_MEAN`, `NOMINMAX`
- `src/exports.def` as module definition file (it exports the layer entry points)
- link `user32`, `shell32`, `dinput8`, `dxguid`, `ole32`, `windowscodecs` (icons are decoded with Windows Imaging Component)
- `src/items.cpp` needs C++ exceptions (`/EHsc`); they never leave that file
- static CRT (`/MT`) recommended, so the DLL has no runtime dependency

Name the output `EnshroudedMenu.dll` so it matches `library_path` in the manifest.

## How it works

```
 enshrouded.exe ──► Vulkan loader ──► E-Menu layer ──► driver
                                       │
                                       ├─ vkQueuePresentKHR: draws the ImGui menu on the swapchain image
                                       ├─ input: raw input / cursor / Steam Input are paused while open
                                       └─ patch engine: pattern scan, code caves, verified writes
```

| Part | File |
|---|---|
| Layer entry points, instance and device tracking | `src/layer.cpp` |
| Overlay rendering, swapchain resources, HDR10 encoding | `src/overlay.cpp` |
| Menu look, tabs, rows, controller focus | `src/menu.cpp` |
| Option registry and all game hooks | `src/cheats.cpp` |
| Pattern scan, near allocation, thread-safe code writes, x64 emitter | `src/patch.cpp` |
| Keyboard, mouse and raw input handling | `src/input.cpp` |
| Controller reading and XInput hook | `src/gamepad.cpp` |
| Steam Input event interception | `src/steaminput.cpp` |
| Skill Tree mod toggle | `src/mods.cpp` |

Code is only patched while every other thread of the game is suspended and none of them is executing the bytes being replaced. Hooked functions jump into code caves placed within ±2 GB of the game module; all constants and slider values live in that cave page, never inside game structures. The one exception is Safe Fall Height: the fall heights sit in read-only game memory, so the cave only records where they are and the menu writes them once per frame (briefly unprotecting the range), restoring the originals when switched off.

## Notes

- Built and tested against the Steam version of Enshrouded 1.0.
- Meant for single player and your own worlds. On servers you do not own, the host decides what counts.
- A game update can move code around. Options whose patterns no longer match show `N/A` and stay off.
- The menu does not show up in OBS **Game Capture** or in Steam screenshots (F12): they copy the frame before E-Menu draws on it, so viewers of a stream do not see the menu. To record or show the menu, use OBS **Display Capture** (or Window Capture with the Windows 10 1903+ method).
- Not affiliated with or endorsed by Keen Games.
