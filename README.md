# ArkServerPerformance

Server plugin for ARK: Survival Ascended that makes ticks shorter and hitches smaller. Needs [AsaApi](https://github.com/ArkServerApi/AsaApi) 2.11 or newer.

It's a set of separate features. Each one can be turned off, and each has its own file in `src/features`.

This is an early draft and has only been run in parts. See [What isn't tested](#what-isnt-tested) and make a backup before you try it.

<!-- DISCLOSURE: this place is for the owner's own line about Claude Code. -->

## Example results

Dragontopia, 8 scripted players, Ryzen 7 8745HS:

| | ARK | With the features that are on by default |
|---|---|---|
| Average tick | 62 ms | 26 ms |

These were measured with the test plugin this code comes from, not with this build. Most of the gain is from Sorting, and it's larger on maps with more creatures.

## Features

| Feature | Default | Command | What it does |
|---|---|---|---|
| Sorting | on | `sorting` | Sorts creatures in stasis less often |
| CrowdSharing | on | `crowds` | Moves creatures on more CPU cores |
| SpreadDeleting | on | `deleting` | Clean-ups delete objects over many ticks |
| SpreadSearch | on | `search` | Clean-ups search over many ticks |
| WakingCreatures | on | `waking` | Limits the time for waking creatures |
| MapPieceRemoval | on | `pieces` | Quicker unloading of pieces of the map |
| BackgroundLoading | on | `loading` | No waiting for pieces of the map far from players |
| SpawnZones | on | `zones` | Removes surplus wild creatures in steps |
| BeeHives | on | `hives` | Bee queens look close by first |
| WideSearches | on | `searches` | Dragontopia's shield skips wild creatures |
| PlayersChecked | off | `players` | ARK's own: checks fewer players per tick |
| SkipIdleUpdates | off | `idle` | ARK's own: idle creatures update less |

## Install

1. Stop the server.
2. Copy the `ArkServerPerformance` folder to `ShooterGame\Binaries\Win64\ArkApi\Plugins\`.
3. Start the server. The log lists every feature and whether it's on.

Don't load, unload or replace it while the server is running. It can crash.

## Settings

The settings are in `config.json`, with one block per feature. Change `Enabled` or a number there and restart.

RCON commands, which last until the next restart:

- `arkperf` lists the features
- `arkperf sorting` shows more about one
- `arkperf sorting off` and `arkperf sorting on`
- `arkperf waking 30` changes the main number of a feature that has one

A feature that is off in `config.json` can't be turned on with a command.

## What each feature does

### Sorting

ARK sorts every creature on the map into network squares on every tick. This sorts the ones in stasis every 30 ticks instead. Awake creatures are still sorted every tick, and one that wakes up or teleports is sorted right away.

- `SleepingEvery`: Ticks between two sorts of a creature in stasis, 2 to 60. Default: 30.

Side effects:

- **Gameplay:** None seen.
- **Stability:** It reads a list in ARK's memory and checks it first. If the list doesn't look right, it turns itself off.
- **Other mods and plugins:** If a mod moves a creature that is in stasis, players can see it up to 30 ticks late. Can't be used together with SleeperSort, which does the same.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** Dragontopia 30 ms to 2.7 ms per tick, the Island 10.3 ms to 1.5 ms. Scripted players only.

### CrowdSharing

When more than 256 creatures move in a tick, ARK splits the map into squares and moves them on several CPU cores. Most creatures end up in a few squares near players. This splits them by crowd instead, so the cores have more even work.

- `DistanceMeters`: Creatures closer together than this are in the same crowd, 40 to 1000. Default: 50.

Side effects:

- **Gameplay:** None seen.
- **Stability:** More creatures move at the same moment than in ARK's way. Creatures in different crowds are always at least the set distance apart.
- **Other mods and plugins:** A mod whose creatures touch shared data while they move is more likely to go wrong.
- **After an ARK update:** It only runs when ARK's code for this is exactly the version it was made for, so many updates will turn it off until the plugin is updated.
- **Tested:** About 4 ms per tick less on both Dragontopia and the Island. Scripted players only.

### SpreadDeleting

Every few minutes ARK looks for objects that nothing uses any more and deletes them all in one tick. This deletes them over many ticks.

- `BudgetMs`: Time per tick for deleting, 0.5 to 50 ms. Default: 3.
- `BudgetPercentOfTick`: Used instead of BudgetMs when it comes to more, up to 15 ms. 0 to 50. Default: 10.

Side effects:

- **Gameplay:** None seen.
- **Stability:** Memory is freed over some seconds instead of at once.
- **Other mods and plugins:** None known.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** Together with SpreadSearch, clean-ups that froze the server for 276 to 343 ms took 72 ms at worst. Scripted players only.

### SpreadSearch

The search for unused objects is the other half of a clean-up. This turns on the Unreal setting that spreads it over many ticks (gc.AllowIncrementalReachability).

Side effects:

- **Gameplay:** None seen.
- **Stability:** Unreal calls this setting experimental. An object that is still in use could be deleted, which can crash the server. Turn this off first if you get crashes you didn't have before.
- **Other mods and plugins:** The risk is highest with mods and plugins that keep objects in a way Unreal doesn't know about.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** 44 clean-ups in two long runs without a crash. Without it a clean-up still makes one tick of about 145 ms on Dragontopia, with it 73 to 86 ms. Scripted players only.

### WakingCreatures

When a player arrives somewhere, ARK spends up to 100 ms of each tick on waking the creatures there. This starts at 20 ms and climbs to ARK's limit when creatures have waited for more than half a second.

- `StartMs`: The normal limit, 5 to 100 ms. Default: 20.
- `MaxMs`: How far it can climb, up to 200 ms. 0 is ARK's own limit. Default: 0.

Side effects:

- **Gameplay:** After a teleport, the creatures farthest from the player can wake up a little later. The nearest are always first.
- **Stability:** None known.
- **Other mods and plugins:** A mod whose creatures are slow to wake makes the limit climb more often.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** About half as many ticks over 100 ms after teleports, no difference in ordinary play. Scripted players only.

### MapPieceRemoval

Large maps unload pieces of themselves as players move. For each piece, Unreal has every creature on the map check for the ground again. This only tells the awake ones, once per tick, and the others when they wake up.

Side effects:

- **Gameplay:** None seen.
- **Stability:** None known.
- **Other mods and plugins:** Something from a mod that Unreal counts as a pawn, but is neither a creature nor a player, isn't told to check for the ground.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** Dragontopia, 85 seconds: ticks over 35 ms went from 285 to about 110. Scripted players only.

### BackgroundLoading

ARK stops the server while it loads a new piece of the map. This loads the piece in the background, unless a player is within 150 m of it.

Side effects:

- **Gameplay:** A piece can arrive a few ticks later. A creature or vehicle more than 150 m from every player could get there before the ground does.
- **Stability:** None known.
- **Other mods and plugins:** None known.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** Dragontopia, 75 seconds: ticks over 50 ms went from 7 to 12 down to 1 to 4. There was ground after all of 40 teleports. Scripted players only.

### SpawnZones

A spawn zone with too many wild creatures removes up to 15 of them in one tick. This stops after 3 ms and goes on at the zone's next check.

Side effects:

- **Gameplay:** An overfull zone takes a little longer to get back to its limit.
- **Stability:** None known.
- **Other mods and plugins:** None known.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** Dragontopia, 75 seconds: about 10 extra-long ticks went down to 0 or 1. Scripted players only.

### BeeHives

A wild bee queen searches 120 m around her for a place for her hive, which is slow in a dense forest. This searches 40 m first, and 120 m only if that finds too little.

Side effects:

- **Gameplay:** In dense forests, wild hives end up closer to where the queen appeared.
- **Stability:** None known.
- **Other mods and plugins:** Also applies to modded queens whose class name starts with Bee_Queen_Character_BP.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** Dragontopia: a search went from 9 ms to 3.7 ms on average. Scripted players only.

### WideSearches

Some map scripts search for every creature within kilometres and then skip the wild ones. For the scripts in this list, the search only returns players and tames. The one in the list is Dragontopia's island shield. On other maps this does nothing.

- `Scripts`: Class is the exact name of the Blueprint class that searches. MinRadiusMeters is how wide the search must be, 100 or more. Default: Dragontopia.

Side effects:

- **Gameplay:** None on Dragontopia. If you add a script that does use wild creatures, it won't find them any more.
- **Stability:** None known.
- **Other mods and plugins:** Only add scripts when you know what they do with the result.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** Dragontopia: 15 to 29 ms once a second went down to under 0.5 ms. Other maps and scripts are untested. Scripted players only.

### PlayersChecked

ARK's own number, off by default. Every tick ARK looks around a number of players for creatures and structures to wake up. This looks around only a part of them each tick, in turn.

- `Percent`: Part of the players online that is checked per tick, 1 to 100. Default: 25.

Side effects:

- **Gameplay:** Creatures and structures near a player can wake up a few ticks later.
- **Stability:** None known.
- **Other mods and plugins:** None known.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** No difference on Dragontopia with 8 players. Only useful with many players. Scripted players only.

### SkipIdleUpdates

ARK's own setting, off by default (ark.EnableDinoTickOptimizations). Creatures with nothing to do skip some of their updates. ARK already turns it on by itself on some maps, such as Dragontopia.

Side effects:

- **Gameplay:** Creatures move less smoothly when many players are on. The setting ark.DeferredTick.FrequencyTiers is turned off with it, because together they made creatures fall through the ground.
- **Stability:** None known.
- **Other mods and plugins:** None known.
- **After an ARK update:** If something it needs has changed, it stays off and the log says so.
- **Tested:** No difference on Dragontopia, where ARK already has it on. Scripted players only.

## What isn't tested

- This build as a whole
- Real players
- Servers that run for days
- Worlds that have been played on for a long time
- Most mods and other plugins

## Problems

If something goes wrong, turn the features off one at a time with `arkperf`, starting with `search`. If you find the one that causes it, please open an issue with your map, player count and ARK build.

If the server doesn't stay up long enough for that, set `Enabled` to false in `config.json`.

After an ARK update, run `arkperf` to see what's still on.

## Building

You need Git and Visual Studio 2022 with the "Desktop development with C++" workload.

1. Get [vcpkg](https://github.com/microsoft/vcpkg), if you don't have it. It has to be a full clone.

   ```
   git clone https://github.com/microsoft/vcpkg.git C:\vcpkg
   C:\vcpkg\bootstrap-vcpkg.bat
   ```

2. In this folder, get the AsaApi source.

   ```
   git clone --depth 1 --branch 2.11 https://github.com/ArkServerApi/AsaApi.git extern/AsaApi
   ```

3. Download the [AsaApi 2.11 release](https://github.com/ArkServerApi/AsaApi/releases/tag/2.11). Make the folder `extern\AsaApi\out_lib` and copy `Lib\AsaApi.lib` from the release into it.
4. Build it. Leave out `-Vcpkg` if it's in `C:\vcpkg`.

   ```
   powershell -ExecutionPolicy Bypass -File build.ps1 -Vcpkg C:\path\to\vcpkg
   ```

The plugin ends up in `out\ArkServerPerformance`.

## License

MIT. The project setup is based on MolluskARK's plugin template.
