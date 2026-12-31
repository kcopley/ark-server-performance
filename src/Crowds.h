// Which creatures may not move at the same moment, and the jobs that follow from it. Used by CrowdSharing.
// Nothing here needs ARK, so tests/Tests.cpp can try it out on its own.
#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

namespace Crowds
{
    struct Mover
    {
        double X = 0.0, Y = 0.0; // seen from above, in cm
        double Reach = 0.0;      // its size, plus how far it can get in this tick
        int Number = 0;          // of its move. ARK's own order
        int Carrier = -1;        // the mover it stands on or hangs from, by place in the list. -1 is none
    };

    // Creatures in the same crowd have the same head. Two crowds are joined by giving them one head.
    class Heads
    {
    public:
        explicit Heads(int count) : m_head(count) { for (int i = 0; i < count; ++i) m_head[i] = i; }
        // Follows the links to the one that stands for the whole crowd, and shortens them on the way.
        int Find(int i)
        {
            while (m_head[i] != i) i = m_head[i] = m_head[m_head[i]];
            return i;
        }
        void Join(int a, int b) { m_head[Find(a)] = Find(b); }

    private:
        std::vector<int> m_head;
    };

    constexpr double kUsualReach = 1000.0; // cm. The few with more are compared with everyone

    inline bool Close(const Mover& a, const Mover& b, double distance)
    {
        const double dx = a.X - b.X, dy = a.Y - b.Y, least = distance + a.Reach + b.Reach;
        return dx * dx + dy * dy < least * least;
    }

    // Joins everyone whose edges are, or can get, closer than distance. Works with small squares: everyone in one is closer
    // than that, so they are one crowd without comparing. That keeps a thousand creatures in one spot cheap.
    inline Heads Find(const std::vector<Mover>& movers, double distance)
    {
        const int count = static_cast<int>(movers.size());
        Heads heads(count);
        const double size = distance / 1.5; // corner to corner is a little less than distance
        const int range = static_cast<int>(std::ceil((distance + 2.0 * kUsualReach) / size)); // squares

        struct Place { long long X, Y; int Who; };
        std::vector<Place> places(count);
        for (int i = 0; i < count; ++i)
            places[i] = { static_cast<long long>(std::floor(movers[i].X / size)), static_cast<long long>(std::floor(movers[i].Y / size)), i };
        const auto before = [](const Place& a, const Place& b) { return a.X != b.X ? a.X < b.X : a.Y < b.Y; };
        std::sort(places.begin(), places.end(), before);

        struct Square { long long X, Y; int From, To; }; // To is after the last one
        std::vector<Square> squares;
        for (int i = 0; i < count; ++i)
        {
            if (squares.empty() || squares.back().X != places[i].X || squares.back().Y != places[i].Y) squares.push_back({ places[i].X, places[i].Y, i, i });
            else heads.Join(places[i].Who, places[squares.back().From].Who);
            squares.back().To = i + 1;
        }
        const auto join = [&](const Square& a, const Square& b)
        {
            if (heads.Find(places[a.From].Who) == heads.Find(places[b.From].Who)) return;
            for (int i = a.From; i < a.To; ++i)
                for (int k = b.From; k < b.To; ++k)
                    if (Close(movers[places[i].Who], movers[places[k].Who], distance)) return heads.Join(places[i].Who, places[k].Who);
        };
        const auto square_before = [](const Square& a, const Square& b) { return a.X != b.X ? a.X < b.X : a.Y < b.Y; };
        for (std::size_t i = 0; i < squares.size(); ++i)
        {
            const Square& square = squares[i];
            for (int column = 0; column <= range; ++column)
            {
                // Only the ones after it, because the ones before it have already looked at this one
                const long long x = square.X + column;
                const Square first{ x, square.Y - range, 0, 0 };
                std::size_t k = column == 0 ? i + 1 : std::lower_bound(squares.begin() + i, squares.end(), first, square_before) - squares.begin();
                for (; k < squares.size() && squares[k].X == x && squares[k].Y <= square.Y + range; ++k) join(square, squares[k]);
            }
        }
        for (int i = 0; i < count; ++i)
        {
            if (movers[i].Reach > kUsualReach)
                for (int k = 0; k < count; ++k)
                    if (Close(movers[i], movers[k], distance)) heads.Join(i, k);
            if (movers[i].Carrier >= 0) heads.Join(i, movers[i].Carrier);
        }
        return heads;
    }

    // One job per crowd, the biggest first so that no core is left with a big one at the end. With more crowds than most,
    // each crowd left over joins the job that has the least to do. One job always runs on one core, so that's safe.
    // Within a job the moves keep ARK's order, so what carries a creature moves before it.
    inline std::vector<std::vector<int>> Jobs(const std::vector<Mover>& movers, double distance, int most)
    {
        Heads heads = Find(movers, distance);
        std::map<int, std::vector<int>> crowds;
        for (std::size_t i = 0; i < movers.size(); ++i) crowds[heads.Find(static_cast<int>(i))].push_back(movers[i].Number);
        std::vector<std::vector<int>> jobs;
        for (auto& [head, crowd] : crowds) jobs.push_back(std::move(crowd));
        const auto bigger = [](const std::vector<int>& a, const std::vector<int>& b) { return a.size() > b.size(); };
        std::sort(jobs.begin(), jobs.end(), bigger);
        if (jobs.size() > static_cast<std::size_t>(most))
        {
            const auto smaller = [](const std::vector<int>& a, const std::vector<int>& b) { return a.size() < b.size(); };
            for (std::size_t i = most; i < jobs.size(); ++i)
            {
                std::vector<int>& least = *std::min_element(jobs.begin(), jobs.begin() + most, smaller);
                least.insert(least.end(), jobs[i].begin(), jobs[i].end());
            }
            jobs.resize(most);
            std::sort(jobs.begin(), jobs.end(), bigger);
        }
        for (std::vector<int>& job : jobs) std::sort(job.begin(), job.end());
        return jobs;
    }
}
