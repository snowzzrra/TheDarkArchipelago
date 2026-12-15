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
            auto& saved = data.at("progress");
            auto& held = saved.at("uncertain");
            if (held.is_number_integer()) {
                const auto index = held.get<int64_t>();
                if (index < -1) throw std::runtime_error("Invalid recovery index.");
                held = index < 0 ? Json::array() : Json::array({index});
            }
            if (!held.is_array()) throw std::runtime_error("Invalid recovery list.");
            progress = saved.get<Progress>();
            if (progress.next > progress.history.size() ||
                !std::ranges::all_of(progress.uncertain, [&](size_t i) { return progress.steps.contains(i); }) ||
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
            if (!progress.save.empty()) {
                if (owns_save(progress.save)) reservation = progress.save;
                else progress.save.clear();
            }
        } else {
            if (fs::exists(directory / "campaign.json.tmp"))
                throw std::runtime_error("Incomplete first campaign write. Inspect the temporary file.");
            save();
        }
        if (progress.save.empty()) {
            for (char digit = '0'; digit <= '9'; ++digit) {
                const auto name = std::string("AUTOSAVE") + digit;
                if (owns_save(name)) {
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
    Json saved = progress;
    // older clients can safely resume a single interrupted delivery
    if (progress.uncertain.size() <= 1)
        saved["uncertain"] = progress.uncertain.empty() ? -1 : int64_t(*progress.uncertain.begin());
    store(file, {{"room", identity(room)}, {"progress", std::move(saved)}});
}

fs::path Campaign::reservation_path(const std::string& native) const {
    if (native.size() != 9 || !native.starts_with("AUTOSAVE") || native.back() < '0' || native.back() > '9')
        throw std::runtime_error("Invalid native save name.");
    return account / ("save-" + component(native) + ".json");
}

bool Campaign::owns_save(const std::string& native) const {
    if (native == "simulation") return true;
    const auto path = reservation_path(native);
    return fs::exists(path) && Json::parse(std::ifstream(path), nullptr, false) == identity(room);
}

bool Campaign::reserve(const std::string& native, bool occupied) {
    if (occupied) return selected(native) && owns_save(native);
    if (native != "simulation") store(reservation_path(native), identity(room));
    if (!reservation.empty() && !selected(native) && reservation != "simulation" && owns_save(reservation))
        fs::remove(reservation_path(reservation));
    progress.save.clear();
    verifying_credit = -1;
    reservation = native;
    restore = true;
    return true;
}

void Campaign::confirm(const Frame& frame) {
    if (!ready || !progress.save.empty() || !selected(frame.save) || !accessible(frame.chapter)) return;
    progress.save = frame.save;
    save();
}

void Campaign::acknowledge(const std::set<Id>& checked) {
    if (!std::ranges::includes(locations, checked)) throw std::runtime_error("Unknown server location.");
    reported = checked;
    const auto before = progress.pending;
    std::ranges::set_intersection(before, checked, std::inserter(confirmed, confirmed.end()));
    progress.pending.clear();
    std::ranges::set_difference(progress.local, checked, std::inserter(progress.pending, progress.pending.end()));
    if (before != progress.pending) save();
}

void Campaign::reconcile(size_t first, const std::vector<Receipt>& items, const std::set<Id>& checked) {
    auto& history = progress.history;
    if (first > history.size())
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
    if (!first && items.size() < old) {
        // a server autosave can predate local checks whose rewards have not started
        std::set<Id> missing;
        for (size_t i = items.size(); i < old; ++i) {
            const auto& r = history[i];
            if (applied(i) || progress.steps.contains(i) || r.player != room.player ||
                !progress.local.contains(r.location) || checked.contains(r.location) ||
                !missing.insert(r.location).second)
                throw std::runtime_error("Server history is shorter than this campaign.");
        }
        history.resize(items.size());
        std::erase_if(retries, [&](const auto& retry) { return retry.first >= history.size(); });
        std::erase_if(notices, [&](const Notice& n) { return n.index != size_t(-1) && n.index >= history.size(); });
        progress.pending.insert(missing.begin(), missing.end());
    }
    for (size_t i = old; i < first + items.size(); ++i) history.push_back(items[i - first]);
    if (old != history.size()) save();
    acknowledge(checked);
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
    if (progress.finished.contains(number)) return true;
    const auto& starts = options.at("starting_chapters");
    if (std::find(starts.begin(), starts.end(), number) != starts.end()) return true;
    if (options.at("chapter_order") != "chapter_access")
        return current != chapters.begin() && progress.finished.contains((current - 1)->get<int>());
    if (number == chapters.back() && !options.at("goal_chapter_as_item").get<bool>())
        return std::all_of(chapters.begin(), current, [&](int n) { return progress.finished.contains(n); });
    const auto access = catalog.chapters.at(number).access;
    return std::ranges::find(progress.history, access, &Receipt::item) != progress.history.end();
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
    if (chapter == room.options.at("chapters").back()) {
        notices.push_front({Notice::victory, "Campaign complete", "All objectives secured"});
        next_notice = {};
    }
}

void Campaign::signal(const Frame& frame, const std::string& command, int spent) {
    if (!ready || !frame.chapter || frame.save.empty()) return;
    confirm(frame);
    if (frame.save != progress.save || !accessible(frame.chapter)) return;
    if (command.starts_with("tda_recover ") && verifying_credit < 0) {
        for (auto i : progress.uncertain) {
            const auto prefix = "tda_recover " + std::to_string(i) + " ";
            if (command != prefix + "applied" && command != prefix + "retry") continue;
            progress.uncertain.erase(i);
            reviews.erase(i);
            std::erase_if(notices, [&](const Notice& notice) {
                return notice.kind == Notice::review && notice.index == i;
            });
            if (command == prefix + "applied") complete(i);
            save();
            return;
        }
    }
    if (command == "tda_finish") {
        if (!progress.finished.contains(frame.chapter) && progress.finishing.insert(frame.chapter).second) save();
        return;
    }
    const auto& chapter = catalog.chapters.at(frame.chapter);
    if (!chapter.slayer) return;
    auto source = catalog.checks.find({command.starts_with("tda_check ") ? frame.chapter : 0, command});
    if (source == catalog.checks.end() || !locations.contains(source->second)) return;
    auto price = catalog.prices.find(source->second);
    if (price != catalog.prices.end() && (!chapter.shrine || spent != price->second.amount)) return;
    record(source->second);
}

void Campaign::record(Id id) {
    if (!progress.local.insert(id).second) return;
    if (!reported.contains(id)) {
        progress.pending.insert(id);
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
}

Action Campaign::delivery(size_t index, size_t step) const {
    const auto& history = progress.history;
    const Id id = history.at(index).item;
    const auto& item = catalog.items.at(id);
    auto action = item.actions.at(step);
    if (item.tiers) {
        const auto tier = 1 + std::count_if(history.begin(), history.begin() + index,
            [id](const Receipt& r) { return r.item == id; });
        action.key += std::to_string(std::min<int>(item.tiers, static_cast<int>(tier)));
    }
    return action;
}

bool Campaign::restore_inventory(int chapter, Engine& engine) const {
    bool restored = true;
    for (size_t i = 0; i < progress.history.size(); ++i) {
        const auto& item = catalog.items.at(progress.history[i].item);
        if (item.chapter && item.chapter != chapter) continue;
        size_t count = item.actions.size();
        if (!applied(i)) {
            auto steps = progress.steps.find(i);
            if (steps == progress.steps.end()) continue;
            count = steps->second;
        }
        for (size_t step = 0; step < count; ++step) {
            auto action = delivery(i, step);
            // a checkpoint can predate the unlock, but spent items must stay spent
            if (action.kind == Action::currency || action.kind == Action::sigil ||
                action.kind == Action::ammo || action.key.starts_with("ammo/")) continue;
            if (!engine.restore(action)) restored = false;
        }
    }
    return restored;
}

void Campaign::deliver(int chapter, Engine& engine) {
    auto apply = [&](size_t i) {
        if (progress.uncertain.contains(i)) return false;
        if (auto retry = retries.find(i); retry != retries.end()) {
            if (Clock::now() < retry->second) return false;
            retries.erase(retry);
        }
        progress.steps.try_emplace(i, 0);
        const auto action = delivery(i, progress.steps.at(i));
        // a crash after the effect needs a save check before we can retry it
        progress.uncertain.insert(i);
        save();
        const auto result = engine.apply(action);
        if (result == Result::pending) verifying_credit = static_cast<int>(i);
        if (result == Result::pending || result == Result::uncertain) return true;
        progress.uncertain.erase(i);
        if (result == Result::applied) complete(i);
        else if (!progress.steps.at(i)) progress.steps.erase(i);
        save();
        if (result == Result::applied) return true;
        retries[i] = Clock::now() + std::chrono::seconds(2);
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
        if (applied(i) || progress.uncertain.contains(i)) continue;
        const auto& receipt = progress.history[i];
        if (receipt.location == -2 && std::find(loadout.begin(), loadout.end(), receipt.item) != loadout.end()) continue;
        const auto& item = catalog.items.at(receipt.item);
        if (item.chapter && chapter != item.chapter) continue;
        if (std::ranges::any_of(item.needs, [&](const auto& name) { return !owns(name); })) continue;
        if (item.family == "currency" && std::ranges::any_of(progress.uncertain, [&](size_t held) {
            auto action = delivery(held, progress.steps.at(held));
            return action.kind == Action::currency && action.key == item.actions.front().key;
        })) continue;
        if (apply(i)) return;
    }
}

void Campaign::died() {
    restore = true;
    if (link && Clock::now() >= suppress_until) outgoing = true;
    suppress_until = {};
    link = false;
}

void Campaign::tick(const Frame& frame, Engine& engine) {
    const auto now = Clock::now();
    confirm(frame);
    const bool bound = !frame.save.empty() && frame.save == progress.save;
    if (!bound || last_chapter != frame.chapter || last_player != frame.player) {
        verifying_credit = -1;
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
        if (reservation.empty()) prompt("Start a new game in an empty campaign slot.");
        else prompt("Load " + reservation + " to play this campaign.");
        return;
    }
    if ((frame.playing || goal()) && !notices.empty() && now >= next_notice) {
        engine.announce(notices.front());
        notices.pop_front();
        next_notice = now + std::chrono::milliseconds(1650);
    }
    if (verifying_credit >= 0) {
        const size_t i = verifying_credit;
        const auto result = engine.verify_credit(delivery(i, progress.steps.at(i)));
        if (result != Result::pending) verifying_credit = -1;
        if (result == Result::applied) {
            progress.uncertain.erase(i);
            complete(i);
            save();
        }
    }
    const bool playable = frame.playing && accessible(frame.chapter) && catalog.chapters.at(frame.chapter).slayer;
    const bool can_try = now >= next_try && verifying_credit < 0;
    // retry missing gear independently of pending receipts
    if (playable && restore && can_try) {
        restore = !restore_inventory(frame.chapter, engine);
        if (restore) next_try = now + std::chrono::seconds(2);
    }
    if (playable) {
        for (auto i : progress.uncertain) {
            if (int(i) == verifying_credit) continue;
            if (!reviews.insert(i).second) continue;
            const auto& item = catalog.items.at(progress.history.at(i).item);
            notices.push_back({Notice::review, item.name, "Verify inventory  /  tda_recover " + std::to_string(i) + " applied or retry", i});
        }
    }
    last_prompt.clear();
    if (!playable) {
        incoming = {};
        deliver(0, engine);
        return;
    }
    link = frame.difficulty >= 0 && frame.difficulty <= 3 && room.options.at("death_link").get<bool>();
    if (!link) incoming = {};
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
    if (can_try) deliver(frame.chapter, engine);
}
}
