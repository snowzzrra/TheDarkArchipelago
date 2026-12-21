#include "maykr.h"

#include <windows.h>
#include <algorithm>
#include <fstream>
#include <format>

namespace maykr {
namespace {
Json identity(const Room& room) {
    return {{"game", game}, {"seed", room.seed}, {"team", room.team}, {"slot", room.slot},
            {"player", room.player}, {"options", room.options}};
}
}

Campaign::Campaign(const Catalog& catalog, Room id, fs::path account)
    : catalog(catalog), room(std::move(id)), locations(catalog.locations(room.options)), account(account) {
    loadout = room.options.at("loadout").get<std::vector<Id>>();
    if (!room.options.value("split_shield_saw_capabilities", true))
        loadout.insert(loadout.end(), catalog.shield_capabilities.begin(), catalog.shield_capabilities.end());
    const auto directory = account / component(room.seed) /
        (std::to_string(room.team) + "-" + std::to_string(room.player));
    fs::create_directories(directory);
    file = directory / "campaign.json";
    const auto guard = CreateFileW((account / "active.lock").c_str(), GENERIC_WRITE, 0, nullptr,
                                   OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (guard == INVALID_HANDLE_VALUE) throw std::runtime_error("Campaign profile is busy or unavailable.");
    try {
        const bool existing = fs::exists(file);
        if (existing) {
            auto data = Json::parse(std::ifstream(file));
            if (data.at("room") != identity(room)) throw CampaignConflict("Campaign identity or settings changed.");
            auto& saved = data.at("progress");
            auto& held = saved.at("uncertain");
            if (held.is_number_integer()) {
                const auto index = held.get<int64_t>();
                if (index < -1) throw std::runtime_error("Invalid recovery index.");
                held = index < 0 ? Json::array() : Json::array({index});
            }
            if (!held.is_array()) throw std::runtime_error("Invalid recovery list.");
            progress = saved.get<Progress>();
            if (saved.contains("observed_scouts")) {
                saved.at("observed_scouts").get_to(observed_scouts);
                for (Id id : observed_scouts)
                    if (!locations.contains(id) || !std::ranges::any_of(catalog.scout_strings,
                            [id](const auto& entry) { return entry.second == id; }))
                        throw std::runtime_error("Invalid scout history.");
            }
            if (saved.contains("gold_piles")) saved.at("gold_piles").get_to(gold_piles);
            for (Id pile : gold_piles)
                if (!catalog.pile_groups.contains(pile) || !locations.contains(catalog.pile_groups.at(pile)))
                    throw std::runtime_error("Invalid Gold pile history.");
            if (saved.contains("check_order")) {
                saved.at("check_order").get_to(check_order);
                if (check_order.size() != progress.local.size() ||
                    std::set<Id>(check_order.begin(), check_order.end()) != progress.local)
                    throw std::runtime_error("Invalid check order.");
            } else {
                auto remaining = progress.local;
                for (const auto& r : progress.history)
                    if (r.player == room.player && remaining.erase(r.location)) check_order.push_back(r.location);
                check_order.insert(check_order.end(), remaining.begin(), remaining.end());
            }
            if (saved.contains("purchase")) {
                purchase = saved.at("purchase").get<Purchase>();
                if (progress.save.empty() || !locations.contains(purchase->id) || progress.local.contains(purchase->id) ||
                    purchase->before < catalog.prices.at(purchase->id).amount)
                    throw std::runtime_error("Invalid pending Shrine payment.");
            }
            death_interval = saved.value("death_interval", 1);
            deaths = saved.value("deaths", 0);
            if (death_interval < 1 || death_interval > 99 || deaths < 0 || deaths >= death_interval)
                throw std::runtime_error("Invalid DeathLink count.");
            if (saved.contains("credit_targets")) saved.at("credit_targets").get_to(credit_targets);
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
            for (auto [index, target] : credit_targets)
                if (!progress.uncertain.contains(index) || target < 0 ||
                    delivery(index, progress.steps.at(index)).kind != Action::currency)
                    throw std::runtime_error("Invalid pending credit.");
        }
        if (progress.save == "simulation") reservation = progress.save;
        else {
            const auto local = directory / "native.json";
            if (fs::exists(local)) {
                if (Json::parse(std::ifstream(local)) != identity(room))
                    throw CampaignConflict("Unexpected owner of the room's native save.");
                reservation = "AUTOSAVE0";
            }
            for (char digit = '0'; digit <= '9'; ++digit) {
                const auto name = std::string("AUTOSAVE") + digit;
                const auto path = reservation_path(name);
                if (fs::exists(path) && Json::parse(std::ifstream(path), nullptr, false) == identity(room)) {
                    if (!reservation.empty()) throw CampaignConflict("Multiple saves reserved for this campaign.");
                    reservation = name;
                    legacy = true;
                }
            }
            if (!progress.save.empty() && progress.save != reservation)
                throw CampaignConflict("Restore the reservation matching this campaign.");
        }
        if (!existing) {
            if (!reservation.empty())
                throw MissingHistory("Missing campaign.json for " + reservation +
                    ". Restore the matching campaign history from backup before playing.");
            if (fs::exists(directory / "campaign.json.tmp"))
                throw std::runtime_error("Incomplete first campaign write. Inspect the temporary file.");
            save();
        }
        for (size_t i = 0; i < progress.history.size(); ++i)
            if (applied(i)) owned.insert(catalog.items.at(progress.history[i].item).name);
        lock = guard;
    } catch (...) {
        CloseHandle(guard);
        throw;
    }
}

Campaign::~Campaign() {
    if (write.valid()) write.wait();
    CloseHandle(lock);
}

bool Campaign::persisted() const {
    if (!write.valid()) return true;
    if (write.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    write.get();
    return true;
}

void Campaign::save() {
    auto snapshot = [file = file, room = identity(room), progress = progress, order = check_order, piles = gold_piles,
                     observed = observed_scouts,
                     purchase = purchase, deaths = deaths, interval = death_interval, targets = credit_targets] {
        Json saved = progress;
        saved["check_order"] = order;
        if (!observed.empty()) saved["observed_scouts"] = observed;
        if (!piles.empty()) saved["gold_piles"] = piles;
        if (purchase) saved["purchase"] = *purchase;
        if (deaths) {
            saved["death_interval"] = interval;
            saved["deaths"] = deaths;
        }
        if (!targets.empty()) saved["credit_targets"] = targets;
        if (progress.uncertain.size() <= 1)
            saved["uncertain"] = progress.uncertain.empty() ? -1 : int64_t(*progress.uncertain.begin());
        store(file, {{"room", room}, {"progress", std::move(saved)}});
    };
    if (submit) write = submit(std::move(snapshot));
    else snapshot();
}

fs::path Campaign::reservation_path(const std::string& native) const {
    if (native.size() != 9 || !native.starts_with("AUTOSAVE") || native.back() < '0' || native.back() > '9')
        throw std::runtime_error("Invalid native save name.");
    return account / ("save-" + component(native) + ".json");
}

bool Campaign::owns_save(const std::string& native) const {
    if (native == "simulation") return true;
    const auto path = legacy ? reservation_path(native) : directory() / "native.json";
    return fs::exists(path) && Json::parse(std::ifstream(path), nullptr, false) == identity(room);
}

bool Campaign::reserve(const std::string& native, bool occupied) {
    if (occupied) return selected(native) && owns_save(native);
    if (purchase || (!reservation.empty() && (!selected(native) || !owns_save(native)))) return false;
    if (reservation.empty() && native != "simulation") {
        if (native != "AUTOSAVE0") return false;
        auto reserve_slot = [this] {
            const auto path = directory() / "native.json";
            if (fs::exists(path)) throw CampaignConflict("Native save already reserved.");
            store(path, identity(room));
        };
        if (submit) write = submit(std::move(reserve_slot));
        else reserve_slot();
    }
    progress.save.clear();
    observed_balances.clear();
    reservation = native;
    restore = true;
    return true;
}

void Campaign::confirm(const Frame& frame) {
    if (!ready || !progress.save.empty() || !selected(frame.save) || !accessible(frame.chapter)) return;
    progress.save = frame.save;
    save();
}

void Campaign::observe_scouts(const std::set<Id>& ids) {
    const auto before = observed_scouts.size();
    for (Id id : ids)
        if (locations.contains(id) && !collected(id)) observed_scouts.insert(id);
    if (observed_scouts.size() != before) save();
}

void Campaign::acknowledge(const std::set<Id>& checked) {
    if (!std::ranges::includes(locations, checked)) throw std::runtime_error("Unknown server location.");
    if (reported != checked) shown_chapter = 0;
    reported = checked;
    const auto before = progress.pending;
    std::ranges::set_intersection(before, checked, std::inserter(confirmed, confirmed.end()));
    progress.pending.clear();
    std::ranges::set_difference(progress.local, checked, std::inserter(progress.pending, progress.pending.end()));
    if (before != progress.pending) save();
}

void Campaign::reconcile(size_t first, const std::vector<Receipt>& items, const std::set<Id>& checked) {
    auto& history = progress.history;
    if (first > server_order.size()) throw std::runtime_error("Missing server item index.");
    if (!first) {
        for (Id id : loadout)
            if (std::ranges::count_if(items, [id](const Receipt& r) { return r.item == id && r.location == -2; }) != 1)
                throw CampaignConflict("Starting inventory does not match the room.");
    }
    // delivery steps and wallet snapshots use permanent local indices
    auto order = first ? server_order : std::vector<size_t>{};
    auto absent = missing;
    if (!first)
        for (size_t i = 0; i < history.size(); ++i) absent.insert(i);
    std::map<Receipt, std::deque<size_t>> unmatched;
    for (auto i : absent) unmatched[history[i]].push_back(i);
    std::set<std::pair<int, Id>> sources;
    for (const auto& r : history)
        if (r.location >= 0) sources.emplace(r.player, r.location);
    std::vector<Receipt> added;
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& r = items[i];
        if (first + i < order.size()) {
            const auto position = order.begin() + first + i;
            const auto end = order.begin() + std::min(order.size(), first + items.size());
            const auto match = std::find_if(position, end, [&](size_t j) { return history[j] == r; });
            if (match == end) throw CampaignConflict("Conflicting server item overlap.");
            std::iter_swap(position, match);
            continue;
        }
        auto& matches = unmatched[r];
        if (!matches.empty()) {
            order.push_back(matches.front());
            absent.erase(matches.front());
            matches.pop_front();
            continue;
        }
        if (r.location >= 0 && !sources.emplace(r.player, r.location).second)
            throw CampaignConflict("Conflicting receipt for location " + std::to_string(r.location) + ".");
        if (!catalog.items.contains(r.item))
            throw std::runtime_error("Unsupported item ID " + std::to_string(r.item));
        if (catalog.items.at(r.item).family == "secret_key" && !room.options.value("add_secret_keys_to_pool", true))
            throw std::runtime_error("Unexpected randomized Secret Key.");
        order.push_back(history.size() + added.size());
        added.push_back(r);
    }
    if (!first) {
        for (auto i : absent) {
            const auto& r = history[i];
            if (r.location == -2 || (r.player == room.player && checked.contains(r.location)))
                throw CampaignConflict("Check and item history disagree at index " + std::to_string(i) + ".");
        }
    }
    server_order = std::move(order);
    missing = std::move(absent);
    if (!added.empty()) {
        history.insert(history.end(), added.begin(), added.end());
        save();
    }
    acknowledge(checked);
    ready = true;
}

bool Campaign::applied(size_t index) const {
    return index < progress.next || progress.delivered.contains(index);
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
    const auto id = catalog.chapters.at(chapter).mission_complete;
    if (locations.contains(id)) record(id);
    else save();
    if (chapter == room.options.at("chapters").back()) {
        notices.push_front({Notice::victory, "Campaign complete", "All objectives secured"});
        next_notice = {};
    }
}

Id Campaign::check_id(Id source) const {
    auto group = catalog.pile_groups.find(source);
    if (group != catalog.pile_groups.end() && locations.contains(group->second)) return group->second;
    return source;
}

bool Campaign::collected(Id source) const {
    const auto id = check_id(source);
    return gold_piles.contains(source) || progress.local.contains(id) || reported.contains(id);
}

std::string ChapterChecks::text() const {
    return total ? std::format("{}/{}", found, total) : std::string{};
}

ChapterChecks Campaign::chapter_checks(int number) const {
    ChapterChecks checks;
    const auto& chapter = catalog.chapters.at(number);
    for (Id id : chapter.locations) {
        if (id == chapter.mission_complete || !locations.contains(id)) continue;
        ++checks.total;
        if (progress.local.contains(id) || reported.contains(id)) ++checks.found;
    }
    return checks;
}

void Campaign::signal(const Frame& frame, const std::string& command, int spent) {
    if (!ready || !frame.chapter || frame.save.empty()) return;
    confirm(frame);
    if (frame.save != progress.save || !accessible(frame.chapter)) return;
    if (command.starts_with("tda_recover ")) {
        for (auto i : progress.uncertain) {
            const auto prefix = "tda_recover " + std::to_string(i) + " ";
            if (staged == i) continue;
            if (command != prefix + "applied" && command != prefix + "retry") continue;
            progress.uncertain.erase(i);
            credit_targets.erase(i);
            observed_balances.erase(i);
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
    if (source == catalog.checks.end()) return;
    const auto id = check_id(source->second);
    if (!locations.contains(id)) return;
    if (id != source->second) {
        if (collected(source->second)) return;
        gold_piles.insert(source->second);
        if (!std::ranges::includes(gold_piles, catalog.gold_groups.at(id))) {
            save();
            return;
        }
    }
    auto price = catalog.prices.find(id);
    if (price != catalog.prices.end() && (!chapter.shrine || spent != price->second.amount)) return;
    record(id);
}

bool Campaign::begin_purchase(const Frame& frame, Id id, int balance) {
    if (!ready || purchase || !selected(frame.save) || !frame.chapter || !accessible(frame.chapter) ||
        !catalog.chapters.at(frame.chapter).shrine || !locations.contains(id) || progress.local.contains(id) ||
        balance < catalog.prices.at(id).amount) return false;
    confirm(frame);
    if (frame.save != progress.save) return false;
    purchase = Purchase{id, balance};
    paying = true;
    save();
    return true;
}

void Campaign::end_purchase(bool paid, int balance) {
    paying = false;
    const auto [id, before] = purchase.value();
    if (paid && balance == before - catalog.prices.at(id).amount) {
        if (log) log(std::format("Shrine debit confirmed for {}: {} -> {}.", id, before, balance));
        purchase.reset();
        record(id);
    } else if (!paid && balance == before) {
        purchase.reset();
        save();
    }
}

void Campaign::record(Id id) {
    if (!progress.local.insert(id).second) return;
    shown_chapter = 0;
    check_order.push_back(id);
    if (auto price = catalog.prices.find(id); price != catalog.prices.end()) {
        for (auto& [index, target] : credit_targets) {
            if (delivery(index, progress.steps.at(index)).key != price->second.stat) continue;
            target = std::max(0, target - price->second.amount);
            observed_balances.erase(index);
        }
    }
    if (!reported.contains(id)) {
        progress.pending.insert(id);
    }
    save();
}

void Campaign::missions(const Chapter& chapter, Engine& engine) {
    Counts totals;
    for (const auto& [id, values] : chapter.physical)
        if (progress.local.contains(id) || gold_piles.contains(id))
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
    owned.insert(item.name);
    progress.delivered.insert(index);
    while (progress.delivered.erase(progress.next)) ++progress.next;
}

Action Campaign::delivery(size_t index, size_t step) const {
    const auto& history = progress.history;
    const Id id = history.at(index).item;
    const auto& item = catalog.items.at(id);
    auto action = item.actions.at(step);
    if (action.formation_size > 1) action.receipt = index;
    if (action.kind == Action::unlock) {
        const auto mode = room.options.value("mastery_requirements", "original");
        action.amount = mode == "quarter" ? 4 : mode == "half" ? 2 : 1;
    }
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
            if (action.kind != Action::perk && action.kind != Action::activate && action.kind != Action::block &&
                action.kind != Action::unlock && (action.kind != Action::give || action.key.starts_with("ammo/"))) continue;
            if (!engine.restore(action)) restored = false;
        }
    }
    return restored;
}

int Campaign::previous_balance(const std::string& stat) const {
    int total = 0;
    for (size_t i = 0; i < progress.history.size(); ++i) {
        if (!applied(i)) continue;
        for (const auto& action : catalog.items.at(progress.history[i].item).actions)
            if (action.kind == Action::currency && action.key == stat) total += action.amount;
    }
    for (auto id : progress.local) {
        auto price = catalog.prices.find(id);
        if (price != catalog.prices.end() && price->second.stat == stat) total -= price->second.amount;
    }
    return total;
}

void Campaign::reconcile_credits(Engine& engine) {
    for (auto i : progress.uncertain) {
        if (missing.contains(i) || staged == i) continue;
        auto action = delivery(i, progress.steps.at(i));
        if (action.kind != Action::currency) continue;
        auto target = credit_targets.find(i);
        if (target == credit_targets.end()) {
            // reconstruct a missing snapshot from paid checks and delivered receipts
            target = credit_targets.emplace(i, std::max(0, previous_balance(action.key) + action.amount)).first;
            save();
            if (!persisted()) return;
        }
        const int balance = engine.settled_balance(action);
        if (balance < 0) {
            observed_balances.erase(i);
            continue;
        }
        if (balance < target->second) {
            auto [last, first] = observed_balances.try_emplace(i, balance);
            if (first || last->second != balance) {
                last->second = balance;
                continue;
            }
            // a checkpoint can also roll back unrelated funds
            action.amount = std::min(action.amount, target->second - balance);
            if (target->second != balance + action.amount) {
                target->second = balance + action.amount;
                save();
                if (!persisted()) return;
            }
            observed_balances.erase(i);
            if (engine.apply(action) != Result::applied) return;
        }
        credit_targets.erase(i);
        observed_balances.erase(i);
        progress.uncertain.erase(i);
        complete(i);
        save();
        return;
    }
}

void Campaign::deliver(const Frame& frame, bool playable, Engine& engine) {
    if (progress.next == progress.history.size() || !persisted()) return;
    // recheck playability and the wallet after the intent reaches disk
    auto prepared = std::exchange(staged, std::nullopt);
    int prepared_target = -1;
    if (prepared) {
        progress.uncertain.erase(*prepared);
        if (auto credit = credit_targets.extract(*prepared)) prepared_target = credit.mapped();
        if (!progress.steps.at(*prepared)) progress.steps.erase(*prepared);
    }
    auto apply = [&](size_t i) {
        if (progress.uncertain.contains(i)) return false;
        if (auto retry = retries.find(i); retry != retries.end()) {
            if (Clock::now() < retry->second) return false;
            retries.erase(retry);
        }
        const auto action = delivery(i, progress.steps.contains(i) ? progress.steps.at(i) : 0);
        if (action.kind == Action::surge && Clock::now() < next_shot) return false;
        if (action.kind == Action::currency) {
            const int before = engine.settled_balance(action);
            if (before < 0) return false;
            credit_targets[i] = before + action.amount;
        }
        const auto result = engine.attempt(action, [&] {
            progress.steps.try_emplace(i, 0);
            progress.uncertain.insert(i);
            if (prepared == i && (action.kind != Action::currency || credit_targets.at(i) == prepared_target))
                return true;
            save();
            return persisted();
        });
        if (result == Result::saving) {
            staged = i;
            return true;
        }
        if (result == Result::pending || result == Result::uncertain) return true;
        credit_targets.erase(i);
        const bool attempted = progress.uncertain.erase(i);
        if (result == Result::applied) complete(i);
        else if (attempted && !progress.steps.at(i)) progress.steps.erase(i);
        if (prepared || attempted || result == Result::applied) save();
        if (result == Result::applied) {
            if (action.kind == Action::surge) next_shot = Clock::now() + std::chrono::milliseconds(850);
            return true;
        }
        retries[i] = Clock::now() + std::chrono::seconds(2);
        return true;
    };
    for (size_t i = progress.next; i < progress.history.size(); ++i) {
        if (missing.contains(i)) continue;
        if (!applied(i) && catalog.items.at(progress.history[i].item).family == "chapter_access") {
            complete(i);
            save();
        }
    }
    if (!playable) {
        if (prepared) save();
        return;
    }
    for (Id starter : loadout) {
        for (size_t i = progress.next; i < progress.history.size(); ++i) {
            if (missing.contains(i)) continue;
            const auto& r = progress.history[i];
            if (r.location == -2 && r.item == starter && !applied(i)) {
                if (apply(i)) return;
                break;
            }
        }
    }
    for (size_t i = progress.next; i < progress.history.size(); ++i) {
        if (missing.contains(i) || applied(i) || progress.uncertain.contains(i)) continue;
        const auto& receipt = progress.history[i];
        if (receipt.location == -2 && std::find(loadout.begin(), loadout.end(), receipt.item) != loadout.end()) continue;
        const auto& item = catalog.items.at(receipt.item);
        if (item.chapter && frame.chapter != item.chapter) continue;
        if (item.trap && room.options.value("trap_safety", true) && !frame.safe_combat) continue;
        if (item.family == "powerup" && (!in_combat || (i < waiting_end && !ready_powerups.contains(i)))) continue;
        if (std::ranges::any_of(item.needs, [&](const auto& name) { return !owns(name); })) continue;
        if (item.actions.front().kind == Action::currency && std::ranges::any_of(progress.uncertain, [&](size_t held) {
            auto action = delivery(held, progress.steps.at(held));
            return action.kind == Action::currency && action.key == item.actions.front().key;
        })) continue;
        if (apply(i)) return;
    }
    if (prepared) save();
}

void Campaign::received(size_t index, std::string detail) {
    const auto& history = progress.history;
    const auto id = history.at(index).item;
    const auto& item = catalog.items.at(id);
    if (item.filler) {
        auto last = std::find_if(notices.rbegin(), notices.rend(), [](const Notice& n) { return n.kind == Notice::received; });
        if (last != notices.rend() && last->index + last->copies == index && history[last->index].item == id) {
            ++last->copies;
            if (last->detail != detail) last->detail = "From multiple players";
            return;
        }
    }
    Notice notice{Notice::received, item.name, std::move(detail), index};
    if (item.family == "weapon" || item.family == "melee") {
        for (size_t i = progress.next; i < index; ++i) {
            const auto& upgrade = catalog.items.at(history[i].item);
            if (!applied(i) && upgrade.family == "upgrade" && std::ranges::find(upgrade.needs, item.name) != upgrade.needs.end())
                notice.stored.push_back(i);
        }
        std::erase_if(notices, [&](const Notice& n) { return std::ranges::binary_search(notice.stored, n.index); });
    }
    notices.push_back(std::move(notice));
}

void Campaign::announce(const Frame& frame, Engine& engine) {
    using namespace std::chrono_literals;
    const auto now = Clock::now();
    if (notices.empty() || now < next_notice || !frame.playing || !frame.hud_visible) return;
    auto item_at = [&](size_t i) -> const Item& { return catalog.items.at(progress.history.at(i).item); };
    auto current = notices.end();
    auto filler = notices.end();
    for (auto it = notices.begin(); it != notices.end(); ++it) {
        if (!it->stored.empty() &&
            (!applied(it->index) || !std::ranges::all_of(it->stored, [&](size_t i) { return applied(i); }))) {
            if (!it->waiting_shown && frame.chapter && !catalog.chapters.at(frame.chapter).slayer) {
                it->waiting_shown = true;
                engine.announce({Notice::received, it->title, "Waiting for a Slayer chapter"});
                next_notice = now + 2800ms;
                return;
            }
            continue;
        }
        if (it->kind != Notice::received || !item_at(it->index).filler) {
            current = it;
            break;
        }
        if (filler == notices.end()) filler = it;
    }
    if (current == notices.end()) {
        if (filler == notices.end() || now < filler->queued + 400ms) return;
        current = filler;
    }
    auto& notice = *current;
    if (notice.kind == Notice::received) {
        const auto i = notice.index;
        const auto& item = item_at(i);
        const auto sender = notice.detail;
        if (!notice.stored.empty()) {
            const auto activated = notice.stored.size();
            notice.detail = "+" + std::to_string(activated) + (activated == 1 ? " upgrade activated" : " upgrades activated");
        }
        if (notice.copies > 1) notice.title += " x" + std::to_string(notice.copies);
        if (!applied(i)) {
            auto missing = std::ranges::find_if(item.needs, [&](const auto& name) { return !owns(name); });
            if (missing != item.needs.end())
                notice.detail = "Waiting for " + *missing;
            else if (item.family == "secret_key" && item.chapter != frame.chapter)
                notice.detail = "Waiting for " + catalog.chapters.at(item.chapter).name;
            else if (!frame.chapter || !catalog.chapters.at(frame.chapter).slayer)
                notice.detail = "Waiting for a Slayer chapter";
            else if (item.tiers)
                notice.detail = "Applying capacity upgrade";
            else if (item.family == "powerup" && (!in_combat || (i < waiting_end && !ready_powerups.contains(i)))) {
                notice.kind = Notice::ready;
                notice.detail = "Waiting for the next fight";
            } else if (item.trap && room.options.value("trap_safety", true) && !frame.safe_combat)
                notice.detail = "Waiting for safe combat";
            else if (item.family == "life_sigil" && retries.contains(i))
                notice.detail = "Waiting for a free Life Sigil slot";
        }
        if (sender.starts_with("From ") && notice.detail != sender) notice.detail = sender + " - " + notice.detail;
    }
    engine.announce(notice);
    notices.erase(current);
    next_notice = now + 2800ms;
}

void Campaign::counters(const Frame& frame, Engine& engine) {
    const auto left = deaths_left();
    if (!frame.chapter || (frame.chapter == shown_chapter && left == shown_deaths)) return;
    engine.counters(chapter_checks(frame.chapter).text(), left);
    shown_deaths = left;
    shown_chapter = frame.chapter;
}

void Campaign::set_death_interval(int interval) {
    if (interval == death_interval) return;
    death_interval = interval;
    if (std::exchange(deaths, 0)) save();
}

void Campaign::died() {
    in_combat = false;
    restore = true;
    shown_chapter = 0;
    if (Clock::now() < suppress_until) {
        if (log) log("DeathLink kill confirmed. Echo suppressed.");
    } else if (online && (death_armed || link)) {
        if (log) log(std::format("Local death {}/{}.", deaths + 1, death_interval));
        deaths = (deaths + 1) % death_interval;
        if (!deaths) ++outgoing;
        if (death_interval > 1) save();
    } else if (log) {
        log("Local death outside active DeathLink.");
    }
    death_armed = false;
    suppress_until = {};
}

void Campaign::tick(const Frame& frame, Engine& engine) {
    const auto now = Clock::now();
    confirm(frame);
    const bool bound = !frame.save.empty() && frame.save == progress.save;
    if (!bound || last_chapter != frame.chapter || last_player != frame.player) {
        in_combat = false;
        shown_chapter = 0;
        observed_balances.clear();
        last_chapter = frame.chapter;
        last_player = frame.player;
        death_armed = false;
        restore = true;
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
    const bool active = frame.playing && accessible(frame.chapter);
    const bool playable = active && catalog.chapters.at(frame.chapter).slayer;
    if (active && frame.difficulty >= 0 && frame.difficulty <= 5) {
        death_difficulty = frame.difficulty;
        if (!wants_death_link()) {
            death_armed = false;
            incoming = 0;
        }
    }
    if (purchase && playable) {
        if (paying) return;
        const auto& price = catalog.prices.at(purchase->id);
        const auto paid = engine.purchased(price);
        const int balance = engine.settled_balance({Action::currency, price.stat});
        if (!paid || balance < 0) return;
        end_purchase(*paid, balance);
        if (purchase) {
            prompt("Shrine payment and balance disagree. Restore the matching save and campaign.json.");
            return;
        }
    }
    if (frame.playing) {
        const bool fighting = playable && frame.combat;
        if (fighting && !in_combat) {
            waiting_end = progress.history.size();
            ready_powerups.clear();
            for (size_t i = progress.next; i < waiting_end && ready_powerups.size() < 3; ++i)
                if (!applied(i) && !progress.uncertain.contains(i) &&
                    catalog.items.at(progress.history[i].item).family == "powerup") ready_powerups.insert(i);
        }
        in_combat = fighting;
    }
    const bool can_try = now >= next_try;
    // retry missing gear independently of pending receipts
    if (playable && restore && can_try) {
        restore = !restore_inventory(frame.chapter, engine);
        if (restore) next_try = now + std::chrono::seconds(2);
    }
    if (playable && persisted()) reconcile_credits(engine);
    last_prompt.clear();
    if (!playable) {
        if (frame.playing) death_armed = false;
        deliver(frame, false, engine);
        if (frame.playing) counters(frame, engine);
        announce(frame, engine);
        return;
    }
    link = frame.difficulty == death_difficulty && wants_death_link();
    // a fatal hit can take control away before the death callback
    death_armed = link && online;
    const auto& chapter = catalog.chapters.at(frame.chapter);
    if (!chapter.missions.empty() && now >= next_mission) {
        missions(chapter, engine);
        next_mission = now + std::chrono::seconds(1);
    }
    if (online && link && incoming && now >= suppress_until) {
        --incoming;
        if (engine.death(room.options.at("death_link_mode") == "hardcore"))
            suppress_until = now + std::chrono::seconds(8);
        return;
    }
    if (can_try) deliver(frame, true, engine);
    counters(frame, engine);
    announce(frame, engine);
}
}
