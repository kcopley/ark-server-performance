# Where ARK's server time goes

I've been looking at what the ASA dedicated server spends its time on, mostly on Dragontopia and the Island. This is what I found, which functions it comes from, and what I think could be changed in the game itself.

I tried most of these changes in a server plugin, [ArkServerPerformance](https://github.com/kcopley/ark-server-performance). Nearly all of it was measured with scripted players, so treat the numbers with a grain of salt, since a full server will look different.

Disclosure: I do use Claude Code in my development.

- **ARK build:** 27643206, December 2026
- **Server:** Ryzen 7 8745HS (8 cores, 16 threads), 32 GB, Windows 11, capped at 30 ticks per second
- **Load:** scripted players on a private test server. See [How it was measured](#how-it-was-measured)

## Summary

The game thread is what holds the server back. My server is capped at 30 ticks per second, so each tick has 33.3 ms before it falls behind.

With 8 scripted players and v0.3.1 of the plugin, four rounds of about a minute each way:

| | Dragontopia, ARK | Dragontopia, plugin | Island, ARK | Island, plugin |
|---|---|---|---|---|
| Average tick | 66 ms | 28 ms | 42 ms | 31 ms |
| Ticks over 33.3 ms | 99.9% | 9.5% | 99.9% | 19% |
| Ticks over 50 ms | 99.8% | 0.5% | 9.3% | 0.2% |
| Ticks over 100 ms | 1.8% | 0.1% | none | none |
| Longest tick | 430 ms | 183 ms | 77 ms | 60 ms |
| Average tick on 4 cores, two rounds | 59 ms | 26 ms | 41 ms | 31 ms |

- **Dragontopia:** a new world with about 83,000 creatures, no bases and 3 mods, none of which add creatures.
- **Island:** a copy of a world people had played in, with about 31,000 creatures and 12 mods. No garbage collection ran in these rounds, so its long tick isn't in the table (see finding 4). Nobody teleported. With the plugin, the Island ends up with the longer average tick of the two. I think that's mostly because about 870 creatures were updated per tick there, against 180 on Dragontopia, where ARK lets idle creatures skip updates.

If I could only point at a few things, it would be these. The first three shorten the average tick, and the others mostly get rid of the long ones:

| | Function | Problem | Possible fix |
|---|---|---|---|
| 1 | `UReplicationGraphNode_GridSpatialization2D::PrepareForReplication` | Every creature on the map is checked every tick, even in stasis | Only check the ones that moved/active creatures |
| 2 | `UDeferredMovementContext::Process` | Moves are split by map square, so a few squares near players get nearly all of them | Split by groups of nearby creatures, instead |
| 3 | `UWorld::RemoveFromWorld` | Every creature is told to check its ground for each piece of map that unloads | Tell awake creatures only, once per tick, because inactive ones haven't moved and won't move |
| 4 | `TryCollectGarbage` | The whole clean-up runs in one tick | Let Unreal delete over several ticks |
| 5 | `ULevelStreaming::RequestLevel` | The server waits until a piece of map is loaded, even far from players | Only wait when a player is close |
| 6 | `ABasePrimalWorldSettings::Tick` | Waking creatures has no time limit on the Island, and 100 ms per tick on Dragontopia | Use the limit everywhere, but lower, with a queue system that climbs if the queue grows too long. |
| 9 | `FChaosEngineInterface::ReleaseActor` | Removed physics bodies pile up for a minute, then all get deleted in one tick | Delete them every few hundred |

## Where a tick goes

This is the average time on the game thread per tick, in ms, from the same rounds. Each row leaves out the time of other functions I timed that run inside it.

| | Dragontopia, ARK | Dragontopia, plugin | Island, ARK | Island, plugin |
|---|---|---|---|---|
| `UNetDriver::ServerReplicateActors` | 33.2 | 6.1 | 17.2 | 8.2 |
| Creature moves: their queue, and waiting for other cores | 8.9 | 3.9 | 6.3 | 3.4 |
| `ABasePrimalWorldSettings::DuringPhysxTick` (what is near a player) | 2.1 | 2.3 | 1.6 | 1.6 |
| `UWorld::Tick`, apart from everything else timed | 2.0 | 1.9 | 1.6 | 1.8 |
| `UWorld::RemoveFromWorld` | 1.7 | under 0.1 | 0 | 0 |
| `FTimerManager::Tick` (includes the shield in finding 8) | 1.5 | 0.2 | 0.2 | 0.2 |
| `FTickTaskManager::RunTickGroup` | 1.3 | 1.3 | 1.0 | 1.1 |
| `UWorldPartitionSubsystem::UpdateStreamingStateInternal` | 0.7 | 0.5 | under 0.1 | under 0.1 |
| `APrimalCharacter::Tick` | 0.6 | 0.4 | 1.7 | 1.7 |
| `USkeletalMeshComponent::CompleteParallelAnimationEvaluation` | 0.8 | 0.4 | 0.9 | 0.9 |
| Everything else, about 200 items | about 13 | about 11 | about 12 | about 12 |

## Findings

In findings 3, 5, 6, 7 and 9 the faster sorting was already on, so the percentages are for that one change on top of it. The numbers move by a few ms from one session to the next, so I'd only compare them within one finding.

### 1. Sorting creatures for replication

`UReplicationGraphNode_GridSpatialization2D::PrepareForReplication`, called from `UShooterReplicationGraph::ServerReplicateActors`

- **What happens:** It goes through every creature in the grid's list and works out its grid squares again, every tick. Nearly all of them are in stasis and don't move. On the Island, only 49 of ~31,000 moved in one second (measured on the previous build, 27595253), leaving a lot of room.
- **Cost:** About 30 ms per tick on Dragontopia and 10 ms on the Island. It goes up fairly linearly with the number of creatures.
- **What I changed:** Awake creatures are sorted every tick, the ones in stasis every 30th tick. Creatures that wake up or teleport are sorted right away. ARK's own code still does the sorting. In code, we hook in right before the sort and split the inactive creatures into 30 buckets, one for each tick. The buckets that aren't due are hidden from ARK by clearing their "in use" bits in the grid's list. ARK then sorts the awake ones and the one bucket that is due, and afterwards we put the hidden ones back. The hidden ones stay in the grid squares they were already in, so they are still sent to players as before.
- **Result:** 30 to 2.7 ms on Dragontopia and 10.3 to 1.5 ms on the Island, measured with [SleeperSort](https://github.com/kcopley/ark-sleeper-sort), which is this one change as its own plugin. The admin of a live Dragontopia server reported 65.2 to 6.8 ms with SleeperSort, on other hardware.
- **What I'd try in the game:** Mark an entry when its creature moves, and only go through the marked ones. The cost would then follow the number of creatures that move. Everything that moves an actor has to set the mark, including teleports. The grid node's dormancy support (`AddActor_Dormancy`), which treats dormant actors as static, might also work for creatures in stasis, but I haven't tried that.
- **Also tried:** Unreal has a setting for pausing this step (`Net.RepGraph.Spatial.PauseDynamic`), but it made no difference for me on build 27595253. As far as I can tell, ARK's code doesn't read it anymore. `UShooterReplicationGraph.DormantGrid` looks like it could be a better place to start, but I haven't tried it.

### 2. Moving creatures on several cores

`UDeferredMovementContext::Process`, `FDeferredMovementThreadPool::ParallelFor`

- **What happens:** With more than 256 moves in a tick, spread over at least 750 m from corner to corner, the area they're in is split into 4 x 4 to 25 x 25 squares, depending on the number of moves. The squares run on several cores in four rounds, which is meant to keep neighbours from running together. Creatures gather around players, so most of the moves end up in a few squares and the game thread sits waiting for those. With 256 moves or fewer, one core does everything.
- **Wrong squares at the edge:** The row and column are combined into one number first, and only that number is limited, so a creature at the far edge of the area gets counted in a square on the other side. I think that's why I saw creatures as close as 32 m move on different cores at the same moment.
- **Bumping:** Most of what a move does to other creatures is held back with `AddPostMoveFunction` until all the moves are done. `ConditionalPushEncroachedPawns` doesn't do that, however. It calls `NotifyBumpedPawn` right away on the worker core, which can run Blueprint events and buffs.
- **Cost:** 6.0 ms of game thread time on Dragontopia with 8 players, where ARK's own sharing ran in some of the ticks. 3.5 ms with 4 players, where it never did.
- **What I changed:** Creatures less than 50 m apart, directly or through others, form a crowd. From v0.3.1 their size and speed are added to that, and riders are always in one crowd with what carries them. Each crowd runs on one core, and all crowds run in one round. It starts above 128 moves (64 up to v0.3) and uses up to 6 cores. This balances out the threading to utilize them more evenly.
- **Result:** The time the game thread spends on moves:

| 8 players, starting above 64 moves | Time |
|---|---|
| ARK's own way | 6.0 ms |
| 2 cores | 5.3 ms |
| 3 cores | 4.5 ms |
| 4 cores | 4.0 ms |
| 6 cores | 3.6 ms |
| 8 cores | 3.8 ms |
| No limit | 3.1 ms |

I measured the 6-core and 8-core rows a bit later in the same session, when no limit gave 3.4 ms.

| 4 players, no limit on cores | Time |
|---|---|
| ARK's own way | 3.5 ms |
| Starting above 256 moves | 3.2 ms (never reached) |
| Starting above 128 moves | 2.7 ms |
| Starting above 64 moves | 1.8 ms |

- **CPU use:** With 8 players the whole server used 1.5 cores with ARK's way of moving creatures, and 1.7 with crowds and no limit. The plugin's other features were on in both.
- **What I'd try in the game:** Split by distance between creatures instead of by square, and start at a lower number. I'd also hold back the bumps until all the moves are done, same as the rest. There is some risk in this. More creatures move at the same moment, and usually closer together than with ARK's squares, so anything a move touches outside of its own creature should be checked first.

### 3. Unloading a piece of the map

`UWorld::RemoveFromWorld`

- **What happens:** For each piece of map (a streamed level), it goes through every pawn in the world to have it check for the ground again, in stasis or not.
- **Cost:** 20 to 40 ms at a time with 85,000 creatures.
- **What I changed:** Awake creatures and players are told once per tick, for all pieces together. A creature in stasis is told when it wakes up.
- **Result:** Ticks over 35 ms went from 11% to about 4% on Dragontopia (one round without it, two with it).
- **What I'd try in the game:** The same as what was changed. A creature in stasis isn't moving, so it doesn't need to know about the ground until it wakes up.

### 4. Garbage collection

`TryCollectGarbage(EObjectFlags, bool)`, `IncrementalPurgeGarbage(bool, double)`

- **What happens:** ARK asks for a full purge, so the search for unused objects and all the deleting happen in one tick. The full purge is a hardcoded `true` in two places, `UEngine::ConditionalCollectGarbage` and `UEngine::PerformGarbageCollectionAndCleanupActors`. The clean-ups that Unreal's level streaming asks for aren't full ones, however. ARK also works out `gc.UnreachableObjectsFullPurgeThreshold`, but doesn't seem to use the result.
- **Cost:** About 190 to 410 ms on Dragontopia, about once a minute with players moving around. 3.6 to 5.1 s in a three-hour run on the Island with a clean-up every 12 minutes.
- **Why it's so often on Dragontopia:** Unreal also asks for one when 64 unloaded pieces of map are waiting (`s.ContinuouslyIncrementalGCWhileLevelsPendingPurge`). I tried 512, which gave fewer of them, but one took 1.3 s, so raising the number doesn't help by itself.
- **What I changed:** The plugin asks for a clean-up without the full purge and gives the deleting 3 ms per tick, or up to 15 ms on a busy server. From v0.2, a clean-up that takes more than 20 seconds gets more time per tick until it's done, up to 25 ms. The search can be spread with Unreal's experimental `gc.AllowIncrementalReachability`. It was on for the results below, but it's off by default from v0.2.
- **Result:** The slowest tick in a clean-up was 40 to 87 ms on Dragontopia. In a second three-hour run on the Island it was 102 to 210 ms and once 396 ms. I also had it clean up every 8 minutes instead of 12 in that run, so the spreading may not be the whole gain.
- **With the current defaults:** Spreading the search is off, so it still runs in one tick. In a three-hour run on the Island, that took about 200 ms at first and 440 to 950 ms in the last half hour. I was also rendering on the same PC at the time, so that could be part of it.
- **What I'd try in the game:** Spreading the deleting is the safe half and is already in the engine: ask for a clean-up without the full purge, and give `IncrementalPurgeGarbage` a small limit per tick. I'd be more careful with the spread search. It relies on `TObjectPtr` to notice pointers that change while it runs, so an object that is only moved into a raw pointer meanwhile could be deleted while it's still in use. I had 66 clean-ups in three long runs without a crash, but that doesn't rule it out. It does, however, have significant benefit to help avoid long ticks and had clear benefits to using both. I would also use a climbing queue system similar to the creature wake system to ensure that high-load servers can still properly clear out garbage. The plugin has one from v0.2.

### 5. Loading a piece of the map

`ULevelStreaming::RequestLevel`

- **What happens:** ARK asks for every piece with the option to block until it's loaded (264 of 264 counted).
- **Cost:** 5 ms on average and up to 170 ms. After teleports up to 660 ms in one tick.
- **What I changed:** Pieces more than 150 m from every player load in the background. Closer ones still block, so there is ground after a teleport. From v0.2, the server also waits for the rest of a piece if a player gets close while it's still loading.
- **Result:** Ticks over 50 ms went from 0.3-0.5% to 0.1-0.2% on Dragontopia. In about 420 teleports over 1 km, some of them with ARK's own loading, there was no ground under the player 4 times. At least one of those was with ARK's own loading, so I don't think it comes from this change. My scripted players can't fall, so I could only check that the ground was there. I did check creatures, however: about 15,700 woke up with this on and 14,700 with it off, and about as many fell (9.7 and 9.2 per 1,000) or disappeared (14 and 19) either way.
- **What I'd try in the game:** The same, plus a check for awake creatures and vehicles far from every player. They could reach a place before its ground is loaded. The same goes for creatures that wake up there, even though I didn't see a difference in my test.

### 6. Waking creatures

`ABasePrimalWorldSettings::Tick`, `stasis.UnstasisBudgetMs`

- **What happens:** When a player arrives somewhere, the creatures there come out of stasis. The server has a time limit for this, which wakes the nearest first. It was 100 ms on Dragontopia and 0 on the Island, which means no limit. I haven't checked the other maps. There is also `stasis.UnstasisMinPerSecond`, for how many wake per second at the least, but I haven't tested it.
- **Cost:** After teleports on the Island, single ticks took 0.3 to 1.2 s. About half of that was waking creatures.
- **What I changed:** The limit is 20 ms on every map. It climbs to 100 ms when creatures have waited for more than half a second.
- **Result on the Island:** The longest ticks in the measured part were 84 and 94 ms, against 294 and 634 ms without a limit. This was a short test, with 3 to 8 teleports per round and no simulated clients.
- **Result on Dragontopia:** With the limit fixed at 20 ms, ticks over 100 ms after teleports went from 1.7-2.1% to 0.9-1.2%. Half of the creatures within 100 m were awake after 0.8 to 0.9 s instead of 0.7 s, and 90% after 1.0 to 2.7 s instead of about 1 s. I added the climbing after that.
- **What I'd try in the game:** Use the limit on every map, lower than 100 ms, and raise it while creatures are waiting.

### 7. Full spawn zones

`ANPCZoneManager::CheckDecreaseNPC`

- **What happens:** A zone with too many wild creatures removes up to 15 in one tick.
- **Cost:** Up to 98 ms.
- **What I changed:** The zone stops after 3 ms and goes on at its next check. From v0.2, all zones share those 3 ms, and it climbs to 10 ms if they stay too full.
- **Result:** Ticks over 35 ms in which this took more than 5 ms went from 0.4% to none on Dragontopia.
- **What I'd try in the game:** The same.

### 8. Two things on Dragontopia

The shield belongs to the map. Bee queens are in the base game, but I only measured them here.

- **Shield check:** `DT_DayCycle.EI_ApplySphere` searches 6 km around itself once a second with `UVictoryCore::ServerOctreeOverlapActorsClass`, then skips the wild creatures in Blueprint. It took 15 to 35 ms. When the search only returns players and tames it takes under 0.5 ms, and the same ones are charged.
- **Bee queens:** `Bee_Queen_Character_BP_C.Init` searches all tree parts within 120 m for a hive spot, 9 to 13 ms on average and up to 39 ms. Looking within 40 m first took 3.7 ms on average. About as many queens found a place, though that was only a few minutes of them.

### 9. Deleting removed physics bodies

`FChaosEngineInterface::ReleaseActor`

- **What happens:** When something with collision is removed, its physics body goes on a list. Once 60 seconds have passed since the last time, the next removal deletes everything on the list at once. Unloading pieces of the map fills it up quickly.
- **Cost:** 150 to 383 ms in one tick on Dragontopia after teleports, with 250,000 to 560,000 bodies on the list. In ordinary play it was 12 to 44 ms, and once 125 ms in a round soon after teleports. It's only 5 to 14 ms on the Island, where the list stays much shorter.
- **What I changed:** When there are 500 on the list, the next removal empties it. ARK's own code still does the deleting. The plugin only sets the time of the last one back to 0, so ARK thinks the 60 seconds are over. This is new in v0.3.
- **Result:** Emptying the list took at most 2.1 ms at a time on both maps, apart from the first time after I switched it on, when everything already there had to go (up to 168 ms). So that one long part is gone, but other things still make long ticks after teleports. The longest ones were 0.6 to 0.9 s with and without it. In a three-hour run on the Island it emptied the list 2,106 times. The first one took 79 ms for 92,000 bodies, and the rest took at most 5.4 ms each, though there can be a few in one tick. It doesn't make the average tick shorter either. I switched it on and off every 10 seconds on Dragontopia, and the average was 23.6 ms with it and 23.5 ms without, which is within what I can measure (about 1 ms).
- **What I'd try in the game:** The same, since it's only one check. I'd look at one thing first: with 40 or more active physics bodies, the server also starts a task on another core when it empties the list, and I couldn't find where it waits for that. There were no active ones on my server, so it never came up, but emptying the list more often would make it matter more.

## How it was measured

**Timing.** I wrote a small profiling plugin for [AsaApi](https://github.com/ArkServerApi/AsaApi). It hooks functions by name, from AsaApi's list of the server's functions, and reads `QueryPerformanceCounter` before and after each call. When one timed function runs inside another, its time is taken off the outer one so nothing is counted twice. It only counts the game thread. Actor and component updates are timed at `FActorTickFunction::ExecuteTick` and `FActorComponentTickFunction::ExecuteTick`, and added up by class.

A tick is the length of the engine's tick function, without the wait for the next one. On Dragontopia that means about 5,000 timed calls per tick, which I estimate adds 0.5 ms to each tick, with or without the plugin. Just a ballpark, but it's universally used so the gains still reflect.

**Load.** I don't have a server full of people to test on, so I scripted some. They gather, craft, build, fight, ride, breed, tame and die in a fixed order, each in its own place. Except in the Island teleport test, each one also has one of Unreal's simulated clients, so the server has to do the work of sending to it.

**Comparing.** I can turn each change on and off while the server runs. The two main tables come from one session per map, in the order on, off, off, on, twice, for about a minute each. The world keeps changing during a session, so the average tick can be a few ms different for the same setting. The times of single functions are much steadier.

Some of the findings are weaker than the main tables. The garbage collection numbers compare separate runs, and I measured the two waking settings on Dragontopia one after the other. Most of findings 3 to 8 were measured with an earlier plugin of mine that has the same changes. In my tests before v0.3.1, all of the simulated clients also followed the same player by mistake. In the main tables, each one follows its own.

**What the functions do.** I worked this out from their names, their arguments, the calls they make, and reading the compiled server program. I could have some of the details wrong, but the timings don't depend on them.

**A full server.** I ran one test on Dragontopia with 60 scripted players and v0.3, four rounds each way. The average tick was 137 to 160 ms with ARK's way and 99 to 104 ms with the plugin. Nearly every tick was over 100 ms with ARK's way, and 41 to 50% of them with the plugin. The single longest one (1.3 s) was with the plugin on.

**What this can't show.** I haven't tested with real players, large bases on Dragontopia, a server that runs for days, or other hardware.

**Repeating it.** Profile `PrepareForReplication` on Dragontopia with a few players connected. If you want to compare both ways, the plugin has a switch for each change, `arkperf <feature> off` and `on` over RCON while the server runs, and `arkperf sorting` shows how long the sorting takes. I haven't published the profiling plugin, however, but I'm happy to provide it upon request.
