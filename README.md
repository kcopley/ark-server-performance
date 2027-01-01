# ArkServerPerformance

Server plugin for ARK: Survival Ascended that makes ticks shorter and hitches smaller. Needs [AsaApi](https://github.com/ArkServerApi/AsaApi) 2.11 or newer.

It's a set of separate features. Each one can be turned off. Each has its own file in `src/features`, except that SpreadDeleting and SpreadSearch share `SpreadCleanup.cpp`.

This is an early test release. It has only been run with scripted players on a test server. See [What isn't tested](#what-isnt-tested) and make a backup before you try it.

Disclosure: I do use Claude Code in my development.

## Example results

Dragontopia, new world without player bases, 8 scripted players, Ryzen 7 8745HS:

| | ARK | With the default settings of v0.3.1 |
|---|---|---|
| Average tick | 66 ms | 28 ms |
| Ticks over 33.3 ms | 99.9% | 9.5% |
| Ticks over 50 ms | 99.8% | 0.5% |
| Ticks over 100 ms | 1.8% | 0.1% |

At 30 ticks per second, a tick has 33.3 ms. Most of the gain is from Sorting, and it's larger on maps with more creatures. On a test copy of a played-in Island world, the average tick went from 42 to 31 ms and ticks over 33.3 ms from 99.9% to 19%. No clean-up ran during that test. I also limited the server to 4 cores, and it went from 59 to 26 ms on Dragontopia and from 41 to 31 ms on the Island.

How this was measured, and which ARK functions take the time: [docs/server-profiling.md](docs/server-profiling.md).

## Features

| Feature | Default | Command | What it does |
|---|---|---|---|
| Sorting | on | `sorting` | Sorts creatures in stasis less often |
| CrowdSharing | on | `crowds` | Moves creatures on more CPU cores |
| SpreadDeleting | on | `deleting` | Clean-ups delete objects over many ticks |
| SpreadSearch | off (experimental) | `search` | Clean-ups search over many ticks |
| WakingCreatures | on | `waking` | Limits the time for waking creatures |
| MapPieceRemoval | on | `pieces` | Quicker unloading of pieces of the map |
| BackgroundLoading | on | `loading` | No waiting for pieces of the map far from players |
| PhysicsBodies | on | `bodies` | Deletes removed physics bodies 500 at a time |
| SpawnZones | on | `zones` | Removes surplus wild creatures in steps |
| BeeHives | on | `hives` | Bee queens look close by first |
| WideSearches | on | `searches` | Dragontopia's shield skips wild creatures |
| PlayersChecked | off | `players` | ARK's own number: checks fewer players per tick |
| SkipIdleUpdates | off | `idle` | ARK's own setting: idle creatures update less |

## Install

1. Stop the server.
2. Copy the `ArkServerPerformance` folder from the release zip, or from `out` if you built it yourself, to `ShooterGame\Binaries\Win64\ArkApi\Plugins\`.
3. Start the server. The log lists every feature and whether it's on.

Don't load, unload or replace it while the server is running. It can crash.

It hooks functions that run on every tick, so you'll see `ArkServerPerformance.dll` in the call stack of nearly every crash, even if it had nothing to do with it. If you want to be sure, turn features off in `config.json` or take the plugin out, and see if it still crashes.

Coming from SleeperSort: Stop the server, delete the `SleeperSort` folder from `ArkApi\Plugins`, and copy the `ArkServerPerformance` folder in. If you changed `SleepingEvery`, set the same number under `Sorting` in the new `config.json`. The command is `arkperf sorting` now.

To update, stop the server and copy the new files over the old ones. You can keep your own `config.json`. New features then use their defaults, so PhysicsBodies is on. Up to v0.3, `FromMoves` under `CrowdSharing` was 64 in that file. The default is 128 now, so I'd change yours too if you have creature mods, or a lot of mods in general. If you update from 0.1, set `Enabled` under `SpreadSearch` to false. It was on by default in 0.1.

## Settings

The settings are in `config.json`, with one block per feature. Change `Enabled` or a number there and restart. If a block, a line or the whole file is missing, the defaults are used. If the file can't be read, for example because of a missing comma, every feature stays off and the log says so. If a block or its `Enabled` is in there twice, that feature stays off. Capitals don't matter in the names of blocks and settings, and you can add comments with `//`. If AsaApi's list of ARK's functions can't be read, everything stays off as well, since the plugin has no way to tell if an ARK update removed something it needs.

RCON commands, which last until the next restart:

- `arkperf` lists the features
- `arkperf sorting` shows more about one
- `arkperf sorting off` and `arkperf sorting on`
- `arkperf waking 30` changes a feature's main number, the first one listed under it below
- `arkperf crowds from64` changes `FromMoves`, and `arkperf crowds cores4` changes `MaxCores`

A feature that is off in `config.json` can't be turned on with a command. Every change is also written to the log.

## What each feature does

If a function or value a feature needs is gone after an ARK update, the feature stays off and the log says so. MapPieceRemoval, BackgroundLoading, PhysicsBodies and WideSearches only run on the ARK build they were made for, so every ARK update turns them off until the plugin is updated. It can't notice every change inside ARK, so test after an update.

### Sorting

ARK sorts every creature on the map into network squares on every tick. This sorts the ones in stasis every 30 ticks instead. Awake creatures are still sorted every tick, and one that wakes up or teleports is sorted right away.

- `SleepingEvery`: Ticks between two sorts of a creature in stasis, 2 to 60. Default: 30.

Side effects:

- **Gameplay:** None known.
- **Stability:** While ARK sorts, this hides creatures in a list in ARK's memory, and then puts them back. It checks the list first and turns itself off if it doesn't look right.
- **Other mods and plugins:** If a mod moves a creature that is in stasis, players can see it up to `SleepingEvery` ticks late. SleeperSort does the same, so only one of the two can run. Whichever loads first does the sorting, and the other one stays off. If another plugin skips sorts (such as ServerPerformance with GridUpdate_Frames above 1), use only one of the two. There isn't much to gain from running both, and players could see a creature that just went into stasis in its old place.
- **Tested:** Sorting went from 30 ms to 2.7 ms per tick on Dragontopia, and from 10.3 ms to 1.5 ms on the Island.

### CrowdSharing

When more than 256 creatures move in a tick, over a wide enough area (750 m corner to corner), ARK splits the map into areas and moves them on several CPU cores. Most creatures end up in a few areas near players. This splits them by crowd instead, so the cores share the work more evenly. It also starts above 128 creatures, so it helps with fewer players. The 750 m still applies, however, so it may do nothing while everyone is at one base.

- `DistanceMeters`: Creatures closer together than this are in the same crowd, 40 to 1000. Default: 50.
- `FromMoves`: Creatures are only moved on several cores when more than this many move in a tick, 32 to 256. ARK's own number is 256. Default: 128.
- `MaxCores`: The most CPU cores this uses at once, up to 64. 0 is no limit. If several maps share the PC, 4 leaves more for the others. Default: 6.

What I'd use for `FromMoves`:

- **No mods, or a few small ones:** 64 is likely fine, and it's faster.
- **Creature mods, or a lot of mods:** 128 or higher.
- **If you get crashes or creatures acting strange:** 256, or turn CrowdSharing off. If that fixes it, please open an issue and tell me which mods you have.

Side effects:

- **Gameplay:** None known.
- **Stability:** More creatures move at the same moment than in ARK's way. ARK already moves creatures on several cores at once, and in my test two of them were as close as 32 m. This keeps them at least the set distance apart, seen from above, with their size and speed added, so I don't expect it to be riskier than ARK's way. The size is only that of the creature itself, so if a mod lets you build far out from a very large one, use a higher DistanceMeters. It uses more CPU time in total, about 9 to 17 ms per tick added up over the other cores when it had no limit. A FromMoves other than 256 changes that number in ARK's code while the server runs.
- **Other mods and plugins:** While creatures move, a mod's code can end up running on another core, and a search for other creatures nearby can come up empty. ARK's way does the same above 256 moves. With a lower FromMoves it only happens more often.
- **After an ARK update:** It only runs when ARK's code for this is exactly the version it was made for, so many updates will turn it off until the plugin is updated.
- **Tested:** How long the main thread spends on moving creatures, on Dragontopia with 4 scripted players: 3.5 ms without this, 3.2 from 256 moves, 2.7 from 128 and 1.8 from 64. With 8 players it was 6.0 ms without this, 4.0 with 4 cores, 3.6 with 6 and 3.1-3.4 without a limit. FromMoves was 64 in that test.

### SpreadDeleting

From time to time ARK looks for objects that nothing uses any more and deletes them all in one tick (garbage collection). This deletes them over many ticks. If that takes more than 20 seconds, it gets more time per tick until it's done.

- `BudgetMs`: Time per tick for deleting to start with, 0.5 to 50 ms. Default: 3.
- `BudgetPercentOfTick`: The same limit as a percentage of a normal tick, 0 to 50. The larger of the two is used. This one never goes above 15 ms. Default: 10.
- `MaxMs`: How far it can climb when a clean-up takes long, 0.5 to 50 ms. Default: 25.

Side effects:

- **Gameplay:** None known.
- **Stability:** Memory is freed over seconds instead of at once, or over about a minute on a busy server.
- **Other mods and plugins:** Use either this or ServerPerformance's SpreadDestroy_Ms, not both. They do the same work.
- **Tested:** With SpreadSearch also on, the slowest tick in a clean-up went from about 190-410 ms to 40-87 ms on Dragontopia. In three hours on the Island it was 102-210 ms and once 396 ms, against 3.6-5.1 s with ARK's way. Clean-ups also came every 8 minutes instead of 12 in that run. SpreadSearch is off by default, so the search still runs in one tick. In another three hours on the Island, that took about 200 to 950 ms.

### SpreadSearch

The search for unused objects is the other half of a clean-up. This turns on the Unreal setting that spreads it over many ticks (gc.AllowIncrementalReachability).

Side effects:

- **Gameplay:** Things could disappear, see Stability.
- **Stability:** Unreal calls this setting experimental. An object still in use could be deleted. That can crash the server or make things disappear, and the loss could be saved. Keep backups, and turn this off first if you get crashes or things go missing.
- **Other mods and plugins:** The risk is highest with mods and plugins that keep objects in a way Unreal doesn't know about.
- **Tested:** 66 clean-ups in three long runs on the Island without a crash. On Dragontopia the slowest tick with a clean-up was 141 and 148 ms without it, and 73 and 87 ms with it.

### WakingCreatures

When a player arrives somewhere, ARK wakes the creatures there. On the Island it wakes them all in one tick, however long that takes. On Dragontopia it stops after 100 ms and does the rest in the next ticks. This sets a limit of 20 ms on every map, which climbs to 100 ms when creatures have waited for more than half a second.

- `StartMs`: The normal limit, 5 to 100 ms. Default: 20.
- `MaxMs`: How far it can climb, up to 200 ms. 0 is ARK's own limit, or 100 ms where ARK has none. Default: 0.

Side effects:

- **Gameplay:** After a teleport, creatures wake up a little later, the nearest first. On Dragontopia half of those within 100 m were awake after 0.8-0.9 s instead of 0.7 s, and 90% after 1.0-2.7 s instead of about 1 s. That was before it could climb.
- **Stability:** It sets stasis.UnstasisBudgetMs on every tick, so a change to that in the console only changes how far it can climb.
- **Other mods and plugins:** A mod whose creatures are slow to wake makes the limit climb more often.
- **Tested:** About half as many ticks over 100 ms after teleports on Dragontopia, no difference in ordinary play. In a short test with teleports on the Island, the longest ticks were 84 and 94 ms, against 294 and 634 ms with ARK's way. That leaves out the first 3 seconds after each teleport, when single ticks could take over a second with ARK's way.

### MapPieceRemoval

Large maps unload pieces of themselves as players move. For each piece, Unreal has every creature on the map check for the ground again. This only tells the awake ones, once per tick, and the others when they wake up.

Side effects:

- **Gameplay:** None known.
- **Stability:** None known.
- **Other mods and plugins:** Modded things that move like characters but aren't creatures or players aren't told to check for the ground.
- **Tested:** With Sorting on, ticks over 35 ms went from 11% to about 4% on Dragontopia.

### BackgroundLoading

ARK freezes the server while it loads a new piece of the map. This loads the piece in the background, unless a player is within 150 m of it. That goes for both their body and what they're looking from, for example while controlling something from afar. If a player gets that close while it's still loading, the server waits for the rest. It also waits if something has been loading for 30 seconds without a break, since ARK doesn't start its regular clean-ups while anything is loading.

Side effects:

- **Gameplay:** A piece can arrive a few ticks later. A creature or vehicle more than 150 m from every player could get there before the ground does, or wake up there before the ground is loaded. It could fall through the map.
- **Stability:** None known.
- **Other mods and plugins:** None known.
- **Tested:** With Sorting on, ticks over 50 ms went from 0.3-0.5% to 0.1-0.2% on Dragontopia. In about 420 test teleports, some with this off, there was no ground under the player 4 times. At least one of those was with ARK's way. Only the ground was checked, because the scripted players can't fall. I also checked about 30,000 creatures as they woke up, half of them with this off, and it made no difference to how many fell or disappeared. With players controlling something over 1.5 km from their body, the ground came late in 8 of 2,202 moves with this on and 11 of 2,896 with ARK's way. Before v0.3.2 it was 6 of 520.

### PhysicsBodies

When something with collision is removed, ARK keeps its physics body on a list and deletes the whole list in one tick, at most once a minute. This empties the list every time 500 bodies are on it.

- `FromBodies`: Bodies on the list before it's emptied, 100 to 100000. Default: 500.

Side effects:

- **Gameplay:** None known.
- **Stability:** Bodies are deleted sooner after they are removed. If ARK or a mod still uses one by then, a crash is more likely. It leaves the list to ARK with 40 or more active (moving) physics bodies, because ARK then also starts work on another core and there's no sign that it waits for that. There were none in the tests. It also leaves it to ARK while physics simulation is allowed (`-ForceAllowPhysicsSimulation`).
- **Other mods and plugins:** None known.
- **Tested:** With 8 scripted players, in short rounds on Dragontopia and three hours on the Island. On Dragontopia, emptying the list took 150-383 ms after teleports with ARK's way. In ordinary play it took 12-44 ms, and once 125 ms soon after teleports. With this it was at most 2.1 ms at a time. On the Island it was 5-14 ms with ARK's way, and at most 5.4 ms with this in the three hours, while the PC was also rendering. Teleports still make other long ticks. In ordinary play on Dragontopia, the average tick didn't change by more than could be measured (about 1 ms). The first time still takes long, because it empties everything that's already there: 79 ms for 92,000 bodies on the Island, just after the server started. When a lot is removed at once, it can also empty the list a few times in the same tick.

### SpawnZones

A spawn zone with too many wild creatures removes up to 15 of them in one tick. This gives all zones together 3 ms per tick for removing, and a zone that isn't done goes on at its next check. If zones stay too full for more than 10 seconds, it climbs to 10 ms.

Side effects:

- **Gameplay:** An overfull zone takes a little longer to get back to its limit.
- **Stability:** None known.
- **Other mods and plugins:** None known.
- **Tested:** Ticks over 35 ms in which this took more than 5 ms went from 0.4% to none on Dragontopia.

### BeeHives

A wild bee queen searches 120 m around her for a place for her hive, which is slow in a dense forest. This searches 40 m first, and 120 m only if that finds fewer than 20 tree parts.

Side effects:

- **Gameplay:** In dense forests, wild hives end up closer to where the queen appeared. If none of the parts within 40 m is suitable, she doesn't look farther. She gets no hive, and ARK removes queens without one. In the test about as many queens got one as with ARK's way (60% against 54%), but that was only a few minutes of queens.
- **Stability:** None known.
- **Other mods and plugins:** Also applies to modded queens whose class name starts with Bee_Queen_Character_BP.
- **Tested:** A search went from about 9 ms to 3.7 ms on average on Dragontopia, and from 35 ms to 21 ms at worst.

### WideSearches

Some map scripts search for every creature within several kilometers and then skip the wild ones. Scripts has a list of them, and for those the search only returns players and tames. The one in the list is Dragontopia's island shield, so on other maps this does nothing until you add one.

- `Scripts`: Class is the exact name of the Blueprint class that searches. MinRadiusMeters is how wide the search must be, 100 or more. It only works for scripts that use ARK's ServerOctreeOverlapActorsClass with all pawns. Default: Dragontopia's shield.

Side effects:

- **Gameplay:** None on Dragontopia. If you add a script that does use wild creatures, it won't find them any more.
- **Stability:** None known.
- **Other mods and plugins:** Only add a script when you know what it does with the result.
- **Tested:** The shield's check went from 15-35 ms once a second to under 0.5 ms on Dragontopia. No other script has been tried.

### PlayersChecked

ARK's own number, changed. Every tick, ARK checks around a number of players for creatures and structures to wake. This checks only some of the players each tick, in turn.

- `Percent`: Part of the players online that is checked per tick, 1 to 100. Default: 25.

Side effects:

- **Gameplay:** Creatures and structures near a player can wake up a few ticks later.
- **Stability:** None known.
- **Other mods and plugins:** It sets ARK's number every tick, so a later change by another plugin is overwritten.
- **Tested:** About 0.7 ms less work on the Island with 6 players, too little to see in the tick. It should matter more with many players. Never measured alone on Dragontopia.

### SkipIdleUpdates

ARK's own setting (ark.EnableDinoTickOptimizations). Creatures with nothing to do skip some of their updates. ARK already turns it on by itself on some maps, such as Dragontopia. This also turns ark.DeferredTick.FrequencyTiers off, because many more creatures were falling with both on.

Side effects:

- **Gameplay:** With many players, creatures move in bigger jumps and more of them are falling. With 26 players, 95% of the pauses between two steps were under about 1.9 s instead of 1.25 s, and 39-101 creatures were falling at a time instead of 20-63.
- **Stability:** None known.
- **Other mods and plugins:** Mods or plugins that change how creatures think or find their way may depend on the updates this skips.
- **Tested:** On the Island, ticks were 44% shorter with 26 players (141 ms to 78 ms) and about 2 ms shorter with 6. Not compared on Dragontopia, where ARK already has it on.

## What isn't tested

- Real players
- Servers that run for days
- Worlds that have been played on for a long time
- Most mods and other plugins

## PvP and public servers

I haven't tested this against people who try to cheat, so I'd be careful with it on a PvP or public server. Until I have, I'd turn these off there:

- **WakingCreatures:** When someone arrives fast, tames that defend a base can wake a second or two later than with ARK's way.
- **BackgroundLoading:** A tame more than 150 m from every player could wake up before the ground under it has loaded. I haven't seen it happen, but someone might try to use it.
- **SpreadSearch:** It's off by default and should stay off.

With people you trust none of this should matter.

## Problems

If something goes wrong, turn the features off one at a time with `arkperf`, starting with `search` if you turned it on. If you find the one that causes it, please open an issue with your map, player count and ARK build.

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

`test.ps1` tests how creatures are split into crowds and how `config.json` is read, and you don't need ARK for it.

## Credit

If this helped your server, I'd love a note or a credit. However, I don't require it at all and I hope it's useful for you either way!

## License

MIT. The project setup is based on MolluskARK's plugin template.
