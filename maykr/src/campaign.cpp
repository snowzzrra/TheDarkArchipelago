#include "maykr.h"

#include <windows.h>
#include <algorithm>
#include <fstream>

namespace maykr {
namespace {
Json identity(const Room& room) {
    return {{"game", game}, {"seed", room.seed}, {"team", room.team}, {"slot", room.slot},
            {"player", room.player}, {"options", room.options}};
}
}

Campaign::Campaign(const Catalog& catalog, Room id, fs::path account)
    : catalog(catalog), room(std::move(id)), locations(catalog.locations(room.options)), account(account) {
    const auto directory = account / component(room.seed) /
        (std::to_string(room.team) + "-" + std::to_string(room.player));
    fs::create_directories(directory);
    file = directory / "campaign.json";
    const auto guard = CreateFileW((account / "active.lock").c_str(), GENERIC_WRITE, 0, nullptr,
                                   OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (guard == INVALID_HANDLE_VALUE) throw std::runtime_error("Campaign profile is busy or unavailable.");
    try {
        if (fs::exists(file)) {
            auto data = Json::parse(std::ifstream(file));
            if (data.at("room") != identity(room)) throw std::runtime_error("Campaign identity or settings changed.");
            progress = data.at("progress").get<Progress>();
            if (progress.next > progress.history.size() || progress.uncertain < -1 ||
                (progress.uncertain >= 0 && !progress.steps.contains(progress.uncertain)) ||
                !std::ranges::includes(locations, progress.local) ||
                !std::ranges::includes(progress.local, progress.pending))
                throw std::runtime_error("Invalid local campaign progress.");
            const auto chapters = room.options.at("chapters").get<std::set<int>>();
            if (!std::ranges::includes(chapters, progress.finished) ||
                !std::ranges::includes(chapters, progress.finishing))
                throw std::runtime_error("Invalid chapter progress.");
            for (auto index : progress.delivered)
                if (index <= progress.next || index >= progress.history.size())
                    throw std::runtime_error("Invalid delivery index.");
            for (const auto& [index, step] : progress.steps)
                if (applied(index) || step >= catalog.items.at(progress.history.at(index).item).actions.size())
                    throw std::runtime_error("Invalid delivery step.");
            if (!progress.save.empty()) bind(progress.save);
        } else {
            if (fs::exists(directory / "campaign.json.tmp"))
                throw std::runtime_error("Incomplete first campaign write. Inspect the temporary file.");
            save();
        }
        if (progress.save.empty()) {
            for (char digit = '0'; digit <= '9'; ++digit) {
                const auto name = std::string("AUTOSAVE") + digit;
                const auto path = reservation_path(name);
                if (fs::exists(path) && Json::parse(std::ifstream(path), nullptr, false) == identity(room)) {
                    if (!reservation.empty()) throw std::runtime_error("Multiple saves reserved for this campaign.");
                    reservation = name;
                }
            }
        }
        lock = guard;
    } catch (...) {
        CloseHandle(guard);
        throw;
    }
}

Campaign::~Campaign() { CloseHandle(lock); }

void Campaign::save() const {
    store(file, {{"room", identity(room)}, {"progress", progress}});
}

fs::path Campaign::reservation_path(const std::string& native) const {
    return account / ("save-" + component(native) + ".json");
}

bool Campaign::can_bind(const std::string& native) const {
    if (native.empty()) return false;
    if (!reservation.empty() && !selected(native)) return false;
    if (!progress.save.empty() && progress.save != native) return false;
    if (native == "simulation") return true;
    const auto path = reservation_path(native);
    if (!fs::exists(path)) return progress.save.empty() && reservation.empty();
    return Json::parse(std::ifstream(path)) == identity(room);
}

void Campaign::reserve(const std::string& native) {
    if (!can_bind(native)) throw std::runtime_error("Missing or conflicting native save reservation.");
    if (native != "simulation") {
        const auto path = reservation_path(native);
        if (!fs::exists(path)) store(path, identity(room));
    }
    reservation = native;
}

void Campaign::bind(const std::string& native) {
    reserve(native);
    if (progress.save.empty()) {
        progress.save = native;
        save();
        messages.emplace_back("Campaign save linked.");
    }
}

void Campaign::acknowledge(const std::set<Id>& checked) {
    if (!std::ranges::includes(locations, checked)) throw std::runtime_error("Unknown server location.");
    reported = checked;
    const auto before = progress.pending;
    progress.pending.clear();
    std::ranges::set_difference(progress.local, checked, std::inserter(progress.pending, progress.pending.end()));
    if (before != progress.pending) save();
}

void Campaign::reconcile(size_t first, const std::vector<Receipt>& items, const std::set<Id>& checked) {
    auto& history = progress.history;
    if (first > history.size() || (!first && items.size() < history.size()))
        throw std::runtime_error("Server history is shorter than this campaign.");
    for (size_t i = 0; i < items.size(); ++i) {
        if (!catalog.items.contains(items[i].item))
            throw std::runtime_error("Unsupported item ID " + std::to_string(items[i].item));
        if (first + i < history.size() && history[first + i] != items[i])
            throw std::runtime_error("Server item history conflicts with this campaign.");
    }
    if (!first) {
        for (Id id : room.options.at("loadout"))
            if (std::ranges::count_if(items, [id](const Receipt& r) { return r.item == id && r.location == -2; }) != 1)
                throw std::runtime_error("Starting inventory does not match the room.");
    }
    const auto old = history.size();
    for (size_t i = old; i < first + items.size(); ++i) {
        const auto& item = items[i - first];
        history.push_back(item);
        if ((ready || old > 0) && item.location != -2 && !(item.player == room.player && item.location > 0))
            announce.insert(i);
    }
    if (old != history.size()) save();
    acknowledge(checked);
    if (!ready) waiting.insert(progress.pending.begin(), progress.pending.end());
    ready = true;
}

bool Campaign::applied(size_t index) const {
    return index < progress.next || progress.delivered.contains(index);
}

bool Campaign::owns(const std::string& name) const {
    for (size_t i = 0; i < progress.history.size(); ++i)
        if (applied(i) && catalog.items.at(progress.history[i].item).name == name) return true;
    return false;
}

bool Campaign::accessible(int number) const {
    const auto& options = room.options;
    const auto& chapters = options.at("chapters");
    auto current = std::find(chapters.begin(), chapters.end(), number);
    if (current == chapters.end()) return false;
    const auto& starts = options.at("starting_chapters");
    if (std::find(starts.begin(), starts.end(), number) != starts.end()) return true;
    if (options.at("chapter_order") != "chapter_access")
        return current != chapters.begin() && progress.finished.contains((current - 1)->get<int>());
    if (number == chapters.back() && !options.at("goal_chapter_as_item").get<bool>())
        return std::all_of(chapters.begin(), current, [&](int n) { return progress.finished.contains(n); });
    return owns(catalog.items.at(catalog.chapters.at(number).access).name);
}

int Campaign::destination() const {
    for (int n : room.options.at("chapters"))
        if (accessible(n) && !progress.finished.contains(n)) return n;
    return 0;
}

bool Campaign::goal() const {
    return progress.finished.contains(room.options.at("chapters").back().get<int>());
}

void Campaign::finish(int chapter) {
    if (!progress.finishing.erase(chapter)) return;
    progress.finished.insert(chapter);
    save();
}

void Campaign::signal(const Frame& frame, const std::string& command) {
    if (!ready || !frame.chapter || frame.save.empty()) return;
    if (progress.save.empty() && selected(frame.save) && frame.playing &&
        command == "tda_bind " + frame.save && accessible(frame.chapter)) {
        bind(frame.save);
        return;
    }
    if (frame.save != progress.save || !accessible(frame.chapter)) return;
    if (progress.uncertain >= 0) {
        const auto prefix = "tda_recover " + std::to_string(progress.uncertain) + " ";
        if (command == prefix + "applied" || command == prefix + "retry") {
            auto index = size_t(progress.uncertain);
            progress.uncertain = -1;
            if (command == prefix + "applied") complete(index);
            save();
            return;
        }
    }
    if (command == "tda_finish") {
        if (!progress.finished.contains(frame.chapter) && progress.finishing.insert(frame.chapter).second) save();
        return;
    }
    const auto& chapter = catalog.chapters.at(frame.chapter);
    if (!chapter.slayer || (command.starts_with("tda_buy ") && !chapter.shrine)) return;
    auto source = catalog.checks.find({command.starts_with("tda_check ") ? frame.chapter : 0, command});
    if (source == catalog.checks.end() || !locations.contains(source->second)) return;
    record(source->second);
}

void Campaign::record(Id id) {
    if (!progress.local.insert(id).second) return;
    if (!reported.contains(id)) {
        progress.pending.insert(id);
        waiting.insert(id);
    }
    save();
}

void Campaign::missions(const Chapter& chapter, Engine& engine) {
    Counts totals;
    for (const auto& [id, values] : chapter.physical)
        if (progress.local.contains(id))
            for (const auto& [kind, count] : values) totals[kind] += count;
    for (const auto& mission : chapter.missions) {
        if (progress.local.contains(mission.location)) continue;
        if (mission.collect.empty() ? engine.completed(mission.quest) :
            std::ranges::all_of(mission.collect, [&](const auto& need) { return totals[need.first] >= need.second; }))
            record(mission.location);
    }
}

void Campaign::complete(size_t index) {
    const auto& receipt = progress.history.at(index);
    const auto& item = catalog.items.at(receipt.item);
    if (++progress.steps[index] < item.actions.size()) return;
    progress.steps.erase(index);
    progress.delivered.insert(index);
    while (progress.delivered.erase(progress.next)) ++progress.next;
    if (announce.erase(index)) messages.emplace_back(((receipt.flags & 4) ? "Mystery Item" : item.name) + " RECEIVED");
}

void Campaign::deliver(int chapter, Engine& engine) {
    auto apply = [&](size_t i) {
        const auto& item = catalog.items.at(progress.history[i].item);
        const auto& action = item.actions.at(progress.steps[i]);
        // a crash after the effect needs a save check before we can retry it
        progress.uncertain = static_cast<int>(i);
        save();
        const auto result = engine.apply(action);
        if (result == Result::uncertain) return true;
        progress.uncertain = -1;
        if (result == Result::applied) complete(i);
        save();
        if (result == Result::applied) return true;
        next_try = Clock::now() + std::chrono::seconds(2);
        return false;
    };
    for (size_t i = progress.next; i < progress.history.size(); ++i) {
        if (!applied(i) && catalog.items.at(progress.history[i].item).family == "chapter_access") {
            complete(i);
            save();
        }
    }
    if (!chapter) return;
    const auto& loadout = room.options.at("loadout");
    for (Id starter : loadout) {
        for (size_t i = progress.next; i < progress.history.size(); ++i) {
            const auto& r = progress.history[i];
            if (r.location == -2 && r.item == starter && !applied(i)) {
                if (apply(i)) return;
                break;
            }
        }
    }
    for (size_t i = progress.next; i < progress.history.size(); ++i) {
        if (applied(i)) continue;
        const auto& receipt = progress.history[i];
        if (receipt.location == -2 && std::find(loadout.begin(), loadout.end(), receipt.item) != loadout.end()) continue;
        const auto& item = catalog.items.at(receipt.item);
        if (item.chapter && chapter != item.chapter) continue;
        if (std::ranges::any_of(item.needs, [&](const auto& name) { return !owns(name); })) continue;
        if (apply(i)) return;
    }
}

void Campaign::died() {
    if (link && Clock::now() >= suppress_until) outgoing = true;
    suppress_until = {};
    link = false;
}

void Campaign::tick(const Frame& frame, Engine& engine) {
    const auto now = Clock::now();
    const bool bound = !frame.save.empty() && frame.save == progress.save;
    if (!bound || last_chapter != frame.chapter || last_player != frame.player) {
        last_chapter = frame.chapter;
        last_player = frame.player;
        restore = true;
        incoming = {};
        suppress_until = {};
    }
    link = false;
    if (!ready || frame.save.empty()) return;
    auto prompt = [&](std::string text) {
        if (text != last_prompt) engine.notify(text);
        last_prompt = std::move(text);
    };
    if (!bound) {
        if (!frame.playing || !frame.chapter) return;
        if (progress.save.empty() && can_bind(frame.save))
            prompt("Use a dedicated AP save only. To link this save, enter tda_bind " + frame.save);
        else if (progress.save.empty()) prompt("This save belongs to another campaign.");
        else prompt("Different save. Load " + progress.save + " to play this campaign.");
        return;
    }
    if (progress.uncertain >= 0) {
        const auto i = progress.uncertain;
        const auto& item = catalog.items.at(progress.history.at(i).item);
        prompt("Check " + item.name + " (" + item.actions.at(progress.steps.at(i)).key +
               "). Enter tda_recover " + std::to_string(i) + " applied or tda_recover " + std::to_string(i) + " retry.");
        return;
    }
    last_prompt.clear();
    if (!frame.playing || !accessible(frame.chapter) || !catalog.chapters.at(frame.chapter).slayer) {
        incoming = {};
        deliver(0, engine);
        return;
    }
    link = frame.death_link && room.options.at("death_link").get<bool>();
    const auto& chapter = catalog.chapters.at(frame.chapter);
    if (!chapter.missions.empty() && now >= next_mission) {
        missions(chapter, engine);
        next_mission = now + std::chrono::seconds(1);
    }
    if (link && incoming > now) {
        incoming = {};
        if (engine.death(room.options.at("death_link_mode") == "hardcore"))
            suppress_until = now + std::chrono::seconds(8);
        return;
    }
    if (!messages.empty() && now >= next_message) {
        engine.notify(messages.front());
        messages.pop_front();
        next_message = now + std::chrono::seconds(2);
    }
    if (now < next_try) return;
    if (restore) {
        restore = false;
        for (const auto& [id, item] : catalog.items) {
            if (item.actions.empty() || (item.actions.front().kind != Action::block &&
                !(item.family == "secret_key" && item.chapter == frame.chapter)) || !owns(item.name)) continue;
            if (engine.apply(item.actions.front()) != Result::applied) {
                restore = true;
                next_try = now + std::chrono::seconds(2);
            }
        }
    }
    deliver(frame.chapter, engine);
}
}
