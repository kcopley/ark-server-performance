# Where ARK's server time goes

I've been looking at what the ASA dedicated server spends its time on, mostly on Dragontopia and the Island. This is what I found, which functions it comes from, and what I think could be changed in the game itself.

I tried most of these changes in a server plugin, [ArkServerPerformance](../README.md), which is what "the plugin" means below. You don't need it or its code to read this. Nearly all of it was measured with scripted players, so treat the numbers as a guide to where the time goes, since a full server will look different.

Disclosure: I do use Claude Code in my development.

- **ARK build:** 27643206, December 2026
- **Server:** Ryzen 7 8745HS (8 cores, 16 threads), 32 GB, Windows 11, capped at 30 ticks per second
- **Load:** scripted players on a private test server. One result, marked below, comes from a live server. See [How it was measured](#how-it-was-measured)

## Summary

The game thread is what holds the server back. My server is capped at 30 ticks per second, so each tick has 33.3 ms before it falls behind.

With 8 scripted players, two rounds of about a minute each way:

| | Dragontopia, ARK | Dragontopia, plugin | Island, ARK | Island, plugin |
|---|---|---|---|---|
| Average tick | 62 ms | 28 ms | 45 ms | 33 ms |
| Ticks over 33.3 ms | 99.9% | 9.8% | 99.9% | 37% |
| Ticks over 50 ms | 97% | 0.5% | 17% | 2.1% |
| Ticks over 100 ms | 1.3% | 0.1% | none | none |

- **Dragontopia:** a new world with about 83,000 creatures, no bases and no mods.
- **Island:** a copy of a world people had played in, with about 31,000 creatures and 12 mods. No garbage collection ran in these rounds, so its long tick isn't in the table (see finding 4). The plugin's waking limit (finding 6) wasn't active yet, and nobody teleported.

If I could only point at a few things, it would be these. The first three shorten the average tick, and the other three mostly get rid of the long ones:

| | Function | Problem | Possible fix |
|---|---|---|---|
| 1 | `UReplicationGraphNode_GridSpatialization2D::PrepareForReplication` | Every creature on the map is checked every tick, even in stasis | Only check the ones that moved |
| 2 | `UDeferredMovementContext::Process` | Moves are split by map square, so a few squares near players get nearly all of them | Split by groups of nearby creatures |
| 3 | `UWorld::RemoveFromWorld` | Every creature is told to check its ground for each piece of map that unloads | Tell awake creatures only, once per tick |
| 4 | `TryCollectGarbage` | The whole clean-up runs in one tick | Let Unreal delete over several ticks |
| 5 | `ULevelStreaming::RequestLevel` | The server waits until a piece of map is loaded, even far from players | Only wait when a player is close |
| 6 | `ABasePrimalWorldSettings::Tick` | Waking creatures has no time limit on the Island, and 100 ms per tick on Dragontopia | Use the limit everywhere, but lower |

## Where a tick goes

This is the average time on the game thread per tick, in ms, from the same rounds. Each row leaves out the time of other functions I timed that run inside it.

| | Dragontopia, ARK | Dragontopia, plugin | Island, ARK | Island, plugin |
|---|---|---|---|---|
| `UNetDriver::ServerReplicateActors` | 32.0 | 4.7 | 14.5 | 5.9 |
| Creature moves: their queue, and waiting for other cores | 5.1 | 2.8 | 7.8 | 3.3 |
| `ABasePrimalWorldSettings::DuringPhysxTick` (what is near a player) | 2.7 | 2.4 | 1.6 | 1.7 |
| `UWorld::Tick`, apart from everything else timed | 1.9 | 2.1 | 1.6 | 1.7 |
| `UWorld::RemoveFromWorld` | 1.7 | under 0.1 | 0 | 0 |
| `FTimerManager::Tick` (includes the shield in finding 8) | 1.6 | 0.2 | under 0.5 | under 0.5 |
| `FTickTaskManager::RunTickGroup` | 1.2 | 1.1 | 0.9 | 0.9 |
| `UWorldPartitionSubsystem::UpdateStreamingStateInternal` | 0.9 | 0.9 | under 0.5 | under 0.5 |
| `APrimalCharacter::Tick` | 0.7 | 0.6 | 1.9 | 1.9 |
| `USkeletalMeshComponent::CompleteParallelAnimationEvaluation` | 0.7 | 0.8 | 2.2 | 2.3 |
| Everything else, more than 200 items | about 14 | about 12 | about 14 | about 15 |

## Findings

In findings 3, 5, 6 and 7 the faster sorting was already on, so the percentages are for that one change on top of it. The numbers move by a few ms from one session to the next, so I'd only compare them within one finding.

### 1. Sorting creatures for replication

`UReplicationGraphNode_GridSpatialization2D::PrepareForReplication`, called from `UShooterReplicationGraph::ServerReplicateActors`

- **What happens:** It goes through every creature in the grid's list and works out its grid squares again, every tick. Nearly all of them are in stasis and don't move. On the Island only 49 of about 31,000 moved within one second (measured on the previous build, 27595253).
- **Cost:** About 30 ms per tick on Dragontopia and 10 ms on the Island. It goes up with the number of creatures, at about 0.35 microseconds each, and it hardly matters how many players are on.
- **What I changed:** Awake creatures are sorted every tick, the ones in stasis every 30th tick. Creatures that wake up or teleport are sorted right away. ARK's own code still does the sorting.
- **Result:** 30 to 2.7 ms on Dragontopia and 10.3 to 1.5 ms on the Island, measured with [SleeperSort](https://github.com/kcopley/ark-sleeper-sort), which is this one change as its own plugin. The admin of a live Dragontopia server reported 65.2 to 6.8 ms with SleeperSort, on other hardware.
- **What I'd try in the game:** Mark an entry when its creature moves, and only go through the marked ones. The cost would then follow the number of creatures that move. Everything that moves an actor has to set the mark, including teleports. The grid node's dormancy support (`AddActor_Dormancy`), which treats dormant actors as static, might also work for creatures in stasis, but I haven't tried that.
- **Also tried:** Unreal has a setting for pausing this step (`Net.RepGraph.Spatial.PauseDynamic`), but it made no difference for me on build 27595253.

### 2. Moving creatures on several cores

`UDeferredMovementContext::Process`, `FDeferredMovementThreadPool::ParallelFor`

- **What happens:** With more than 256 moves in a tick, the area they're in is split into 4 x 4 to 25 x 25 squares, depending on the number of moves. The squares run on several cores in four rounds, so that neighbours never run together. Creatures gather around players, so most of the moves end up in a few squares and the game thread sits waiting for those. With 256 moves or fewer, one core does everything.
- **Cost:** 6.0 ms of game thread time on Dragontopia with 8 players, where ARK's own sharing ran in some of the ticks. 3.5 ms with 4 players, where it never did.
- **What I changed:** Creatures less than 50 m apart, directly or through others, form a crowd. Each crowd runs on one core, and all crowds run in one round. It starts above 64 moves and uses up to 6 cores.
- **Result:** The time the game thread spends on moves:

| 8 players, starting above 64 moves | Time |
|---|---|
| ARK's own way | 6.0 ms |
| 2 cores | 5.3 ms |
| 4 cores | 4.0 ms |
| 6 cores | 3.6 ms |
| No limit | 3.1 ms |

I measured the 6-core row a bit later in the same session, when no limit gave 3.4 ms.

| 4 players, no limit on cores | Time |
|---|---|
| ARK's own way | 3.5 ms |
| Starting above 256 moves | 3.2 ms (never reached) |
| Starting above 128 moves | 2.7 ms |
| Starting above 64 moves | 1.8 ms |

- **CPU use:** With 8 players the whole server used 1.5 cores with ARK's way of moving creatures, and 1.7 with crowds and no limit. The plugin's other features were on in both.
- **What I'd try in the game:** Split by distance between creatures instead of by square, and start at a lower number.

### 3. Unloading a piece of the map

`UWorld::RemoveFromWorld`

- **What happens:** For each piece of map (a streamed level), it goes through every pawn in the world to have it check for the ground again, in stasis or not.
- **Cost:** 20 to 40 ms at a time with 85,000 creatures.
- **What I changed:** Awake creatures and players are told once per tick, for all pieces together. A creature in stasis is told when it wakes up.
- **Result:** Ticks over 35 ms went from 11% to about 4% on Dragontopia (one round without it, two with it).
- **What I'd try in the game:** The same.

### 4. Garbage collection

`TryCollectGarbage(EObjectFlags, bool)`, `IncrementalPurgeGarbage(bool, double)`

- **What happens:** ARK asks for a full purge, so the search for unused objects and all the deleting happen in one tick.
- **Cost:** About 190 to 410 ms on Dragontopia, about once a minute with players moving around. 3.8 to 5.1 s in a three-hour run on the Island with a clean-up every 12 minutes.
- **Why it's so often on Dragontopia:** Unreal also asks for one when 64 unloaded pieces of map are waiting (`s.ContinuouslyIncrementalGCWhileLevelsPendingPurge`). I tried 512, which gave fewer of them, but one took 1.3 s, so raising the number doesn't help by itself.
- **What I changed:** The plugin asks for a clean-up without the full purge and gives the deleting 3 ms per tick, or up to 15 ms on a busy server. The search is spread with Unreal's experimental `gc.AllowIncrementalReachability`.
- **Result:** The slowest tick in a clean-up was 40 to 87 ms on Dragontopia. In a second three-hour run on the Island it was 102 to 210 ms and once 396 ms. I also had it clean up every 8 minutes instead of 12 in that run, so the spreading may not be the whole gain.
- **What I'd try in the game:** Spreading the deleting is the safe half and is already in the engine: ask for a clean-up without the full purge, and give `IncrementalPurgeGarbage` a small limit per tick. I'd be more careful with the spread search. It relies on `TObjectPtr` to notice pointers that change while it runs, so an object that is only moved into a raw pointer meanwhile could be deleted while it's still in use. I had 44 clean-ups in two long runs without a crash, but that doesn't rule it out.

### 5. Loading a piece of the map

`ULevelStreaming::RequestLevel`

- **What happens:** ARK asks for every piece with the option to block until it's loaded (264 of 264 counted).
- **Cost:** 5 ms on average and up to 170 ms. After teleports up to 660 ms in one tick.
- **What I changed:** Pieces more than 150 m from every player load in the background. Closer ones still block, so there is ground after a teleport.
- **Result:** Ticks over 50 ms went from 0.3-0.5% to 0.1-0.2% on Dragontopia. After 40 teleports over 1 km the ground was always there. My scripted players can't fall, so I could only check that the ground was there.
- **What I'd try in the game:** The same, plus a check for awake creatures and vehicles far from every player. They could reach a place before its ground is loaded.

### 6. Waking creatures

`ABasePrimalWorldSettings::Tick`, `stasis.UnstasisBudgetMs`

- **What happens:** When a player arrives somewhere, the creatures there come out of stasis. The server has a time limit for this, which wakes the nearest first. It was 100 ms on Dragontopia and 0 on the Island, which means no limit. I haven't checked the other maps.
- **Cost:** After teleports on the Island, single ticks took 0.3 to 1.2 s. About half of that was waking creatures.
- **What I changed:** The limit is 20 ms on every map. It climbs to 100 ms when creatures have waited for more than half a second.
- **Result on the Island:** The longest ticks in the measured part were 84 and 94 ms, against 294 and 634 ms without a limit. This was a short test, with 3 to 8 teleports per round and no simulated clients.
- **Result on Dragontopia:** With the limit fixed at 20 ms, ticks over 100 ms after teleports went from 1.7-2.1% to 0.9-1.2%. Half of the creatures within 100 m were awake after 0.8 to 0.9 s instead of 0.7 s, and 90% after 1.0 to 2.7 s instead of about 1 s. I added the climbing after that.
- **What I'd try in the game:** Use the limit on every map, lower than 100 ms, and raise it while creatures are waiting.

### 7. Full spawn zones

`ANPCZoneManager::CheckDecreaseNPC`

- **What happens:** A zone with too many wild creatures removes up to 15 in one tick.
- **Cost:** Up to 98 ms.
- **What I changed:** The zone stops after 3 ms and goes on at its next check.
- **Result:** Ticks over 35 ms in which this took more than 5 ms went from 0.4% to none on Dragontopia.
- **What I'd try in the game:** The same.

### 8. Two things on Dragontopia

The shield belongs to the map. Bee queens are in the base game, but I only measured them here.

- **Shield check:** `DT_DayCycle.EI_ApplySphere` searches 6 km around itself once a second with `UVictoryCore::ServerOctreeOverlapActorsClass`, then skips the wild creatures in Blueprint. It took 15 to 35 ms. When the search only returns players and tames it takes under 0.5 ms, and the same ones are charged.
- **Bee queens:** `Bee_Queen_Character_BP_C.Init` searches all tree parts within 120 m for a hive spot, 9 to 13 ms on average and up to 39 ms. Looking within 40 m first took 3.7 ms on average. Just as many queens found a place.

## What I haven't solved

- **Saving:** Every save stops the server for 0.3 to 0.7 s on the Island and 0.6 to 0.8 s on Dragontopia. I haven't touched saving at all.
- **Removing a physics body:** `FChaosEngineInterface::ReleaseActor` sometimes takes 17 to 53 ms, about once a minute, and up to 300 ms after teleports. The game thread is busy that whole time, so it isn't waiting for a lock. I don't know yet which step inside it is the slow one, so if anyone recognizes it, please tell me.
- **Teleporting far:** On Dragontopia this still causes ticks of several hundred ms. Part of that is my own test tool doing the teleport, and most of the rest is waiting for the pieces of map around the player.
- **`-StasisKeepControllers`:** I tried this launch option on the Island and the average tick went from 24 to 185 ms, with 3 simulated players flying around and the faster sorting on. I'd leave it off on a full map.

## How it was measured

**Timing.** I wrote a small profiling plugin for [AsaApi](https://github.com/ArkServerApi/AsaApi). It hooks functions by name, from AsaApi's list of the server's functions, and reads `QueryPerformanceCounter` before and after each call. When one timed function runs inside another, its time is taken off the outer one so nothing is counted twice. It only counts the game thread. Actor and component updates are timed at `FActorTickFunction::ExecuteTick` and `FActorComponentTickFunction::ExecuteTick`, and added up by class.

A tick is the length of the engine's tick function, without the wait for the next one. On Dragontopia that means about 4,600 timed calls per tick, which I estimate adds 0.5 ms to each tick, with or without the plugin.

**Load.** I don't have a server full of people to test on, so I scripted some. They gather, craft, build, fight, ride, breed, tame and die in a fixed order, each in its own place. Except in the Island teleport test, each one also has one of Unreal's simulated clients, so the server has to do the work of sending to it.

**Comparing.** I can turn each change on and off while the server runs. The two main tables come from one session per map, in the order on, off, off, on, for about a minute each. The world keeps changing during a session, so the average tick can be a few ms different for the same setting. The times of single functions are much steadier.

Some of the findings are weaker than the main tables. The garbage collection numbers compare separate runs, and I measured the two waking settings on Dragontopia one after the other. Most of findings 3 to 8 were measured with an earlier plugin of mine that has the same changes.

**What the functions do.** I worked this out from their names, their arguments, the calls they make, and reading the compiled server program. I could have some of the details wrong, but the timings don't depend on them.

**What this can't show.** I haven't tested with real players, a full server, large bases on Dragontopia, a server that runs for days, or other hardware.

**Repeating it.** You don't need the plugin for the largest cost: profile `PrepareForReplication` on Dragontopia with a few players connected. If you want to compare both ways, the plugin has a switch for each change, `arkperf <feature> off` and `on` over RCON while the server runs, and `arkperf sorting` shows how long the sorting takes. I haven't published the profiling plugin.
