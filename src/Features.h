// Every feature, in the order of config.json and the README.
#pragma once

#include "Feature.h"

Feature& SortingFeature();           // features/Sorting.cpp
Feature& CrowdSharingFeature();      // features/CrowdSharing.cpp
Feature& SpreadDeletingFeature();    // features/SpreadCleanup.cpp
Feature& SpreadSearchFeature();      // features/SpreadCleanup.cpp
Feature& WakingCreaturesFeature();   // features/WakingCreatures.cpp
Feature& MapPieceRemovalFeature();   // features/MapPieceRemoval.cpp
Feature& BackgroundLoadingFeature(); // features/BackgroundLoading.cpp
Feature& PhysicsBodiesFeature();     // features/PhysicsBodies.cpp
Feature& SpawnZonesFeature();        // features/SpawnZones.cpp
Feature& BeeHivesFeature();          // features/BeeHives.cpp
Feature& WideSearchesFeature();      // features/WideSearches.cpp
Feature& PlayersCheckedFeature();    // features/PlayersChecked.cpp
Feature& SkipIdleUpdatesFeature();   // features/SkipIdleUpdates.cpp

const std::vector<Feature*>& AllFeatures();
