#include "maykr.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <sstream>

namespace maykr {
bool is_playtest_command(std::string_view line) {
    const auto name = line.substr(0, line.find(' '));
    return std::ranges::any_of(playtest_commands, [name](const char* command) { return name == command; });
}

Playtest::Playtest(const Catalog& catalog, const Json& maps) {
    for (const auto& [number, chapter] : catalog.chapters) {
        const auto& data = maps.at(std::to_string(number));
        auto& names = checkpoints[number];
        data.at("checkpoints").get_to(names);
        if (names.empty() || names.front() != chapter.checkpoint)
            throw std::runtime_error("Invalid playtest checkpoints.");
        for (Id id : chapter.locations) {
            const auto key = std::to_string(id);
            if (!data.at("points").contains(key)) continue;
            auto xyz = data.at("points").at(key).get<std::array<float, 3>>();
            if (!std::ranges::all_of(xyz, [](float v) { return std::isfinite(v); }))
                throw std::runtime_error("Invalid playtest coordinates.");
            points.emplace(id, xyz);
        }
    }
}

void Playtest::cancel() {
    route.clear();
    travel.reset();
    touring = false;
}

void Runtime::playtest_command(const Frame& frame, const std::string& line,
                               const std::function<void(const std::string&)>& output) {
    if constexpr (!MAYKR_PLAYTEST) return;
    if (!playtest || stopped || !campaign || !campaign->ready || !campaign->online || !connected)
        return output(playtest_only);
    auto& test = *playtest;
    auto& c = *campaign;
    if (!c.selected(frame.save) || c.progress.save != frame.save || !c.accessible(frame.chapter))
        return output("Enter the playtest campaign first.");

    std::istringstream args(line);
    std::string command, argument, extra;
    args >> command;
    std::getline(args >> std::ws, argument);
    if (command == "tda_goto") {
        std::istringstream destination(argument);
        int number;
        std::string checkpoint;
        if (!(destination >> number) || !c.accessible(number) || (destination >> checkpoint && destination >> extra))
            return output("Usage: tda_goto CHAPTER [CHECKPOINT]");
        const auto& names = test.checkpoints.at(number);
        size_t index = 0;
        if (checkpoint.empty()) {
            for (size_t i = 0; i < names.size(); ++i) output(std::format("{}  {}", i + 1, names[i]));
        } else {
            const auto end = checkpoint.data() + checkpoint.size();
            const auto parsed = std::from_chars(checkpoint.data(), end, index);
            if (parsed.ec == std::errc{} && parsed.ptr == end && index > 0) --index;
            else index = std::ranges::find(names, checkpoint) - names.begin();
            if (index >= names.size()) return output("Unknown checkpoint. Use tda_goto CHAPTER to list them.");
        }
        test.cancel();
        test.travel = Playtest::Trip{number, names[index]};
        return output(std::format("Requested chapter {} at {}.", number, names[index]));
    }
    if (command == "tda_give") {
        if (_stricmp(argument.c_str(), "all") == 0) argument = "all";
        else {
            auto item = std::ranges::find_if(catalog.items, [&](const auto& pair) {
                return !_stricmp(argument.c_str(), pair.second.name.c_str());
            });
            if (item == catalog.items.end()) return output("Use an exact item name or tda_give all.");
            argument = item->second.name;
        }
        test.requests.push_back({{"give", argument}});
        return output("Requested from the server: " + argument);
    }
    if (!argument.empty()) return output("Unexpected argument.");
    if (command == "tda_reset") {
        test.cancel();
        test.requests.push_back({{"reset", true}});
        return output("Reset requested. Wait for Playtest ready and restart the game.");
    }
    const auto& chapter = catalog.chapters.at(frame.chapter);
    if (command == "tda_missing") {
        int count = 0;
        for (Id id : chapter.locations) {
            if (!c.locations.contains(id) || c.collected(id)) continue;
            output(std::format("{}  {}", id, catalog.location_names.at(id)));
            ++count;
        }
        return output(std::format("{} missing in {}.", count, chapter.name));
    }
    if (command != "tda_next" && command != "tda_tour") return;
    const bool stop = test.touring && command == "tda_tour";
    test.cancel();
    if (stop) return output("Tour stopped.");
    if (!chapter.slayer) return output("This chapter has no Slayer pickups.");
    const bool tour = command == "tda_tour";
    for (const auto& [key, id] : catalog.checks) {
        if (key.first != frame.chapter || !c.locations.contains(id) || c.collected(id)) continue;
        const bool pickup = chapter.pickups.contains(key.second.substr(sizeof("tda_check ") - 1));
        if (tour && !pickup) continue;
        if (!test.points.contains(id)) {
            output("Unavailable: " + catalog.location_names.at(id) + " (no extracted position).");
            continue;
        }
        test.route.push_back({id, test.points.at(id), pickup});
    }
    if (test.route.empty()) return output("No missing physical targets.");
    std::ranges::sort(test.route, {}, &Playtest::Stop::id);
    test.touring = tour;
    if (!tour) {
        auto next = std::ranges::upper_bound(test.route, test.last, {}, &Playtest::Stop::id);
        auto target = next == test.route.end() ? test.route.front() : *next;
        test.last = target.id;
        test.route.assign(1, target);
    } else output(std::format("Tour started for {} pickups. Run tda_tour again to stop.", test.route.size()));
}
}
