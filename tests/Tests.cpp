// What can be tested without ARK: how creatures are divided into crowds, and reading config.json. Run it with test.ps1.
#include "API/ARK/Ark.h"
#include "Config.h"
#include "Crowds.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <windows.h>

namespace
{
    int g_failed = 0, g_checked = 0;
    void Check(bool good, const std::string& what)
    {
        ++g_checked;
        if (good) return;
        ++g_failed;
        std::printf("FAILED: %s\n", what.c_str());
    }

    using Crowds::Mover;
    using Jobs = std::vector<std::vector<int>>;
    constexpr double kMeter = 100.0;

    // The job each move is in. Every move has to be in exactly one, in ARK's order
    std::vector<int> JobOf(const Jobs& jobs, std::size_t moves, const std::string& what)
    {
        std::vector<int> job_of(moves, -1);
        std::size_t total = 0;
        for (std::size_t j = 0; j < jobs.size(); ++j)
        {
            Check(!jobs[j].empty() && std::is_sorted(jobs[j].begin(), jobs[j].end()), what + ": a job is empty or out of order");
            for (const int number : jobs[j]) { ++total; if (number >= 0 && number < static_cast<int>(moves)) job_of[number] = static_cast<int>(j); }
        }
        Check(total == moves && std::find(job_of.begin(), job_of.end(), -1) == job_of.end(), what + ": a move is missing or there twice");
        return job_of;
    }

    // Compares every pair, the slow and certain way
    void CheckApart(const std::vector<Mover>& movers, double distance, int most, const std::string& what)
    {
        const Jobs jobs = Crowds::Jobs(movers, distance, most);
        Check(jobs.size() <= static_cast<std::size_t>(most), what + ": too many jobs");
        const std::vector<int> job_of = JobOf(jobs, movers.size(), what);
        int wrong = 0;
        for (std::size_t a = 0; a < movers.size(); ++a)
        {
            if (movers[a].Carrier >= 0) wrong += job_of[movers[a].Number] != job_of[movers[movers[a].Carrier].Number];
            for (std::size_t b = a + 1; b < movers.size(); ++b)
                wrong += Crowds::Close(movers[a], movers[b], distance) && job_of[movers[a].Number] != job_of[movers[b].Number];
        }
        Check(wrong == 0, what + ": " + std::to_string(wrong) + " pairs too close in different jobs");
    }

    std::vector<Mover> At(std::initializer_list<Mover> movers)
    {
        std::vector<Mover> list = movers;
        for (std::size_t i = 0; i < list.size(); ++i) list[i].Number = static_cast<int>(i);
        return list;
    }

    void TestCrowds()
    {
        const auto jobs = [](std::initializer_list<Mover> movers) { return Crowds::Jobs(At(movers), 50 * kMeter, 64).size(); };
        Check(jobs({ {} }) == 1, "one creature is one job");
        Check(jobs({ { 0, 0 }, { 49 * kMeter, 0 } }) == 1, "49 m apart is one crowd");
        Check(jobs({ { 0, 0 }, { 51 * kMeter, 0 } }) == 2, "51 m apart is two");
        Check(jobs({ { 0, 0 }, { 40 * kMeter, 0 }, { 80 * kMeter, 0 } }) == 1, "a chain is one crowd");
        Check(jobs({ { 0, 0, 5 * kMeter }, { 59 * kMeter, 0, 5 * kMeter } }) == 1, "their size counts");
        Check(jobs({ { 0, 0, 5 * kMeter }, { 61 * kMeter, 0, 5 * kMeter } }) == 2, "but not more than that");
        Check(jobs({ { 0, 0, 300 * kMeter }, { 340 * kMeter, 0 }, { 360 * kMeter, 0 } }) == 1, "a giant one reaches far, and that one the next");
        Check(jobs({ { 0, 0, 300 * kMeter }, { 360 * kMeter, 0 } }) == 2, "and not further");
        Check(jobs({ { 0, 0 }, { 200 * kMeter, 0, 0, 0, 0 } }) == 1, "what stands on a far away part of a ship goes with it");
        Check(jobs({ { -1, -1 }, { 1, 1 } }) == 1, "across zero");

        std::mt19937 random(1);
        const auto number = [&](double from, double to) { return std::uniform_real_distribution<double>(from, to)(random); };
        for (int round = 0; round < 300; ++round)
        {
            std::vector<Mover> movers(1 + random() % 400);
            const double area = number(50, 5000) * kMeter;
            const int players = 1 + random() % 10;
            std::vector<std::pair<double, double>> places;
            for (int i = 0; i < players; ++i) places.push_back({ number(-area, area), number(-area, area) });
            for (std::size_t i = 0; i < movers.size(); ++i)
            {
                const auto& [x, y] = places[random() % players];
                movers[i] = { x + number(-120, 120) * kMeter, y + number(-120, 120) * kMeter, number(0, 1) < 0.03 ? number(10, 80) * kMeter : number(0, 10) * kMeter, static_cast<int>(i) };
                if (i && random() % 20 == 0) movers[i].Carrier = static_cast<int>(random() % i);
                if (round % 3 == 0) movers[i].Reach = number(9, 10) * kMeter; // the most that isn't compared with everyone
            }
            // A move's number isn't its place in the list
            std::vector<int> numbers(movers.size());
            for (std::size_t i = 0; i < numbers.size(); ++i) numbers[i] = static_cast<int>(i);
            std::shuffle(numbers.begin(), numbers.end(), random);
            for (std::size_t i = 0; i < numbers.size(); ++i) movers[i].Number = numbers[i];
            CheckApart(movers, number(40, 200) * kMeter, 1 + random() % 64, "round " + std::to_string(round));
        }

        // Two alone, only just too close, in every direction and place
        for (int i = 0; i < 20000; ++i)
        {
            const double distance = number(40, 200) * kMeter, first = number(0, 30) * kMeter, second = number(0, 10) * kMeter;
            const double x = number(-5000, 5000) * kMeter, y = number(-5000, 5000) * kMeter, way = number(0, 6.2832), apart = (distance + first + second) * 0.999;
            const Jobs both = Crowds::Jobs({ { x, y, first, 0 }, { x + std::cos(way) * apart, y + std::sin(way) * apart, second, 1 } }, distance, 64);
            if (both.size() != 1) { Check(false, "two just too close"); break; }
        }

        for (const double side : { 50.0, 150.0, 3000.0 })
        {
            std::vector<Mover> movers(2000);
            for (int i = 0; i < 2000; ++i) movers[i] = { number(0, side) * kMeter, number(0, side) * kMeter, 2 * kMeter, i };
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < 20; ++i) Crowds::Jobs(movers, 50 * kMeter, 6);
            std::printf("2000 creatures in %.0f x %.0f m: %.2f ms\n", side, side, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20);
        }
    }

    std::string g_file;
    Config Read(const std::string& text)
    {
        std::ofstream(g_file, std::ios::binary) << text;
        g_log.clear();
        Config config;
        config.Load();
        return config;
    }
    bool SortingOn(const Config& config) { return !config.Broken() && config.Block("Sorting").YesNo("Enabled", true); }

    void TestConfig(const std::string& shipped)
    {
        g_folder = (std::filesystem::temp_directory_path() / "arkperf-tests").string();
        const std::string plugin = g_folder + "/ArkApi/Plugins/" PROJECT_NAME;
        std::filesystem::create_directories(plugin);
        g_file = plugin + "/config.json";
        std::filesystem::remove(g_file);
        { Config config; config.Load(); Check(SortingOn(config), "no file: defaults"); }

        Check(!SortingOn(Read(R"({"Sorting": {"Enabled": false}})")), "off");
        Check(!SortingOn(Read(R"({"sorting": {"enabled": false}})")), "off, with the wrong capitals");
        { const Config config = Read("{ // why\n\"Sorting\": {\"Enabled\": false /* it crashed */}}"); Check(!config.Broken() && !SortingOn(config), "comments"); }
        Check(!SortingOn(Read(R"({"Sorting": {"Enabled": "true"}})")), "text instead of true counts as off");
        Check(!SortingOn(Read(R"({"Sorting": false})")), "not a block");
        Check(SortingOn(Read("{}")), "empty: defaults");
        for (const char* bad : { "", "{", "[]", R"({"Sorting": {"Enabled": true},})", "{} x" }) Check(Read(bad).Broken(), std::string("not readable: ") + bad);
        const Limits limits{ 2, 60 };
        Check(Read(R"({"Sorting": {"SleepingEvery": 500}})").Block("Sorting").Number("SleepingEvery", 30, limits) == 60, "too high");
        Check(Read(R"({"Sorting": {"SleepingEvery": "8"}})").Block("Sorting").Number("SleepingEvery", 30, limits) == 30, "not a number");

        // The same name twice
        Check(!Read(R"({"Sorting": {"Enabled": false}, "Sorting": {"Enabled": true}})").Block("Sorting").YesNo("Enabled", true), "a block twice: off");
        Check(!Read(R"({"Sorting": {"Enabled": true}, "sorting": {"Enabled": false}})").Block("Sorting").YesNo("Enabled", true), "a block twice, other capitals: off");
        Check(!Read(R"({"Sorting": {"Enabled": false, "enabled": true}})").Block("Sorting").YesNo("Enabled", true), "Enabled twice: off");
        {
            const Config config = Read(R"({"BeeHives": {"Enabled": true}, "Sorting": {"Enabled": true, "Enabled": true}, "WideSearches": {"Scripts": [{"Class": "A"}, {"Class": "B"}]}})");
            Check(config.Block("BeeHives").YesNo("Enabled", false) && !config.Block("Sorting").YesNo("Enabled", true), "Enabled twice: only that feature is off");
            Check(config.Block("WideSearches").YesNo("Enabled", true) && config.Block("WideSearches").Find("Scripts"), "the same name in two items of a list is fine");
            Check(Read(R"({"Sorting": {"Note": "a", "Note": "b", "Enabled": true, "SideEffects": {"Enabled": "x", "Enabled": "y"}}})").Block("Sorting").YesNo("Enabled", false), "a note twice: still on");
        }

        Read(R"({"Sorting": {"Enabled": false}})");
        const HANDLE lock = CreateFileA(g_file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        { Config config; config.Load(); Check(config.Broken(), "in use by another program: everything off"); }
        CloseHandle(lock);

        // The file that comes with the plugin
        std::ifstream file(shipped);
        const std::string text{ std::istreambuf_iterator<char>(file), {} };
        const Config config = Read(text);
        Check(!text.empty() && !config.Broken(), "the shipped config.json");
        std::set<std::string> on;
        for (const char* name : { "Sorting", "CrowdSharing", "SpreadDeleting", "SpreadSearch", "WakingCreatures", "MapPieceRemoval", "BackgroundLoading", "PhysicsBodies", "SpawnZones", "BeeHives", "WideSearches", "PlayersChecked", "SkipIdleUpdates" })
        {
            Check(config.Block(name).Find("Enabled"), std::string("shipped: a block for ") + name);
            if (config.Block(name).YesNo("Enabled", false)) on.insert(name);
        }
        Check(on.size() == 10 && !on.contains("SpreadSearch") && !on.contains("PlayersChecked") && !on.contains("SkipIdleUpdates"), "shipped: what's on");
        Check(config.Block("CrowdSharing").Number("FromMoves", 0, { 32, 256 }) == 128, "shipped: FromMoves");
        std::filesystem::remove(g_file);
    }
}

int main(int count, char** arguments)
{
    TestCrowds();
    TestConfig(count > 1 ? arguments[1] : "configs/config.json");
    std::printf("%d checks, %d failed\n", g_checked, g_failed);
    return g_failed != 0;
}
