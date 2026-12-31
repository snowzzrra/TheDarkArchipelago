#include "engine.h"

#include <windows.h>
#include <MinHook.h>
#include <openssl/sha.h>
#include <intrin.h>
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <format>
#include <fstream>
#include <optional>
#include <thread>
#include <utility>

namespace maykr {
namespace {
struct FileQueue {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::packaged_task<void()>> jobs;

    void run() {
        for (;;) {
            std::unique_lock lock(mutex);
            ready.wait(lock, [&] { return !jobs.empty(); });
            auto job = std::move(jobs.front());
            jobs.pop_front();
            lock.unlock();
            job();
        }
    }
};

std::shared_future<void> queue_write(std::function<void()> fn) {
    static auto queue = [] {
        auto files = new FileQueue;
        std::thread(&FileQueue::run, files).detach();
        return files;
    }();
    std::packaged_task<void()> job(std::move(fn));
    auto result = job.get_future().share();
    {
        std::scoped_lock lock(queue->mutex);
        if (queue->jobs.size() >= 512) throw std::runtime_error("Maykr file queue full.");
        queue->jobs.push_back(std::move(job));
    }
    queue->ready.notify_one();
    return result;
}
}

void log_line(std::string_view message) noexcept {
    try {
        SYSTEMTIME time;
        GetLocalTime(&time);
        queue_write([time, message = std::string(message)] {
            static const auto path = local_folder() / "maykr.log";
            static std::ofstream output;
            if (!output.is_open()) {
                fs::create_directories(path.parent_path());
                output.open(path, std::ios::app);
            }
            const auto line = std::format("[{:04}-{:02}-{:02} {:02}:{:02}:{:02} pid={}] {}\n",
                time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, GetCurrentProcessId(), message);
            OutputDebugStringA(line.c_str());
            output << line << std::flush;
        });
    } catch (...) {}
}

namespace {
using namespace std::chrono_literals;
using Localized = Ptr (*)(Ptr, Ptr, Ptr, int);
using Tutorials = bool (*)(Ptr);
using Pump = void (*)(Ptr, Ptr);
using ExecuteArgs = void (*)(Ptr, const Args*, Ptr);
using Node = void (*)(Ptr, Ptr, Ptr);
using Descriptor = Ptr (*)(Ptr);
using Pickup = bool (*)(Ptr, Ptr, bool);
using RewardUser = void (*)(Ptr, Ptr, Ptr, bool);
using Purchase = bool (*)(Ptr);
using AbsorbDamage = float (*)(Ptr, Ptr, Ptr, Ptr, Ptr, float, bool);
using ChargeTarget = bool (*)(Ptr, Ptr, Ptr);
using Revive = bool (*)(Ptr, Ptr, bool);
using Overlay = void (*)(Ptr);
using NewGame = void (*)(Ptr, Ptr, int, bool);
using Continue = void (*)(Ptr, int);
using ContinueSlot = bool (*)(Ptr);
using ChapterButton = void (*)(Ptr, Ptr, Ptr, const char*, const char*, bool, bool);
using EndButton = void (*)(Ptr, Ptr, const char*, const char*, int, bool, bool, bool);
using MapChange = bool (*)(Ptr);
using Lookup = Ptr (*)(Ptr, const char*, const char*);
using Inventory = void (*)(Ptr, bool);

uint64_t steam_account() {
    auto dll = GetModuleHandleW(L"steam_api64.dll");
    if (!dll) return 0;
    auto handle = reinterpret_cast<int(*)()>(GetProcAddress(dll, "SteamAPI_GetHSteamUser"));
    auto user = reinterpret_cast<Ptr(*)()>(GetProcAddress(dll, "SteamAPI_SteamUser_v023"));
    auto id = reinterpret_cast<uint64_t(*)(Ptr)>(GetProcAddress(dll, "SteamAPI_ISteamUser_GetSteamID"));
    if (!handle || !user || !id || !handle()) return 0;
    auto current = user();
    return current ? id(current) : 0;
}

#include "saves.inl"

struct Event {
    Frame origin;
    std::string command;
    bool death = false;
    bool pickup = false;
};

struct ChapterAccess {
    bool open = false, finished = false, next = false;
};

struct ResumeRequest {
    Frame slot;
    Ptr menu;
    Clock::time_point created;
};

bool pickup(Ptr prop, Ptr actor, bool feedback);

struct Bridge {
    Runtime runtime{executable().parent_path() / "catalog.json",
                    executable().parent_path() / "mods/TheDarkArchipelago/darkagesmod.txt"};
    Game engine{runtime.catalog};
    Localized localized;
    int (*paragraphs)(Ptr, Ptr);
    void (*player_killed)(Ptr);
    Tutorials tutorials;
    Descriptor settings_view;
    std::atomic_bool playing_ap = false;
    Pump original;
    ExecuteArgs execute_args;
    Node execute;
    Descriptor find_graph, load_graph;
    Pickup pick_up;
    void (*init_use)(Ptr);
    RewardUser reward_user;
    Purchase purchase;
    void (*armory_rows)(Ptr);
    int (*perk_index)(Ptr, Ptr, int, Ptr*);
    bool (*upgrade_button)(Ptr);
    void (*upgrade_panel)(Ptr);
    Ptr (*panel_quest)(Ptr, Ptr);
    AbsorbDamage absorb_damage;
    ChargeTarget charge_target;
    float (*projectile_speed)(Ptr, Ptr);
    std::atomic<Ptr> environment_only = nullptr;
    Revive can_revive;
    Overlay overlay;
    NewGame new_game;
    void (*campaign_slots)(Ptr);
    std::atomic_bool waiting_for_client = true;
    bool waiting_for_room = false;
    Continue resume;
    ContinueSlot continue_slot;
    bool (*can_continue)(Ptr);
    ChapterButton chapter_button;
    void (*chapter_tile)(Ptr);
    void (*chapter_details)(Ptr);
    EndButton end_button;
    MapChange map_change;
    void (*map_failed)(Ptr);
    Lookup lookup;
    Inventory inventory;
    std::atomic_flag pumping{};
    std::mutex mutex;
    std::deque<Event> events;
    Ptr map = nullptr;
    Frame frame;
    uint64_t account = 0;
    Clock::time_point next_finish{};
    std::set<std::string> test_commands;
    bool playtest_changed = false;
    std::optional<ResumeRequest> pending_resume;
    int detour = 0;
    bool finishing = false;
    Clock::time_point landed{};
    Clock::time_point departed{};

    void cancel_resume() {
        std::scoped_lock guard(mutex);
        pending_resume.reset();
        detour = 0;
    }

    // replay fails on a chapter this save never opened, so continue first and travel from there
    bool open_from_continue(int chapter, const Frame& slot) {
        const auto menu = engine.campaign_menu();
        if (!menu || !can_continue(menu) || !slot.chapter || slot.chapter == chapter) return false;
        std::scoped_lock guard(mutex);
        if (frame.chapter) return false;
        detour = chapter;
        pending_resume = ResumeRequest{slot, menu, Clock::now()};
        log_line(std::format("Opening chapter {} through Continue (chapter {}).", chapter, slot.chapter));
        return true;
    }

    void resume_campaign(Ptr menu) {
        engine.clear_notification();
        engine.set_tutorials_disabled(true);
        resume(menu, 1);
        log_line("Continue dispatched.");
    }

    Frame menu_save() {
        int part = 0;
        {
            std::scoped_lock guard(runtime.mutex);
            if (auto c = selected(engine.selected_save())) part = c->progress.resume;
        }
        return engine.menu_save(part);
    }

    int chapter_at(int position) {
        if (position < 0) return 0;
        std::scoped_lock guard(runtime.mutex);
        auto c = selected(engine.selected_save());
        if (!c) return 0;
        // the game crashes if a card is missing, so chapters outside the room fill the end of the list
        auto order = c->room.options.at("chapters").get<std::vector<int>>();
        const std::set<int> room(order.begin(), order.end());
        for (int n = 1; engine.launch_entry(n); ++n)
            if (!room.contains(n)) order.push_back(n);
        return static_cast<size_t>(position) < order.size() ? order.at(position) : 0;
    }

    int card(Ptr& entry, const char*& map, const char*& checkpoint, int& index) {
        const int number = map ? runtime.catalog.chapter(map, checkpoint ? checkpoint : "") : 0;
        index = engine.launch_index(entry);
        const int shown = chapter_at(index);
        if (!shown) return number;
        // the menu builds cards in display order, but replay needs the original entry
        auto target = runtime.catalog.chapters.contains(shown) ? engine.launch_option(shown)
                                                             : engine.launch_entry(shown);
        if (!target) return 0;
        entry = target;
        map = *reinterpret_cast<const char**>(entry + 0x40);
        checkpoint = *reinterpret_cast<const char**>(entry + 0xd8);
        return shown;
    }

    void submit_resume(Clock::time_point now) {
        ResumeRequest request;
        bool passing = false;
        {
            std::scoped_lock guard(mutex);
            if (!pending_resume || now - pending_resume->created < 120ms) return;
            request = std::move(*pending_resume);
            pending_resume.reset();
            passing = detour != 0;
            if (frame.chapter || now - request.created > 1s || runtime.stopped) {
                detour = 0;
                log_line("Continue canceled after menu transition or timeout.");
                return;
            }
        }
        const auto menu = engine.campaign_menu();
        const auto slot = menu_save();
        if (!menu || menu != request.menu || slot.save != request.slot.save ||
            slot.chapter != request.slot.chapter || !can_continue(menu)) {
            cancel_resume();
            log_line("Continue canceled after selection changed.");
            return;
        }
        if (passing || access("Resume", slot.save, slot.chapter).open) return resume_campaign(menu);
        cancel_resume();
    }

    bool disable_tutorials() const {
        return !runtime.stopped && (runtime.connected || playing_ap);
    }

    Campaign* selected(const std::string& save) const {
        auto c = runtime.campaign.get();
        if (runtime.stopped || !saves.active() || !c || !c->ready || save.empty()) return nullptr;
        return c->selected(save) ? c : nullptr;
    }

    const char* stop_reason() const {
        if (auto message = saves.warning.load()) return message;
        if (runtime.missing_history)
            return "Missing campaign.json. Restore the matching campaign history from backup before playing.";
        if (runtime.conflict)
            return "This save and room don't match. Reconnect to the original room and slot or ask the host to restore the matching .apsave.";
        return "Archipelago stopped. Check the room, slot and password, then restart the game.";
    }

    void blocked(std::string_view action, const std::string& save, int chapter, const std::string& reason,
                 bool notify = true) {
        log_line(std::format("{} blocked (save {}, chapter {}): {}", action, save.empty() ? "unknown" : save,
                             chapter, reason));
        if (notify) engine.notify(reason);
    }

    ChapterAccess access(std::string_view action, const std::string& save, int chapter, bool button = false) {
        std::string reason;
        ChapterAccess result;
        bool notify = !button;
        {
            std::scoped_lock guard(runtime.mutex);
            auto c = runtime.campaign.get();
            if (runtime.stopped) {
                reason = stop_reason();
                notify = true;
            } else if (!c || !c->ready) reason = "Wait for Archipelago to finish syncing.";
            else if (!saves.active()) reason = restart_message;
            else if (save.empty()) reason = "Could not read the campaign slot. Select the save again.";
            else if (!c->selected(save)) {
                reason = "Open Campaign and select the Archipelago save for this room.";
                notify = true;
            } else if (!chapter) reason = "This map is unavailable. Select a chapter from this room.";
            else if (!c->accessible(chapter)) reason = "Chapter locked. Select an unlocked chapter for this room.";
            else {
                if (!button) engine.prepare_pickups(*c);
                result.open = true;
                result.finished = c->progress.finished.contains(chapter);
                result.next = chapter == c->destination();
            }
        }
        if (button) {
            if (notify && !result.open) engine.notify(reason);
            return result;
        }
        if (!result.open) blocked(action, save, chapter, reason, notify);
        else log_line(std::format("{} allowed (save {}, chapter {}).", action, save, chapter));
        return result;
    }

    void enqueue(std::string command, Ptr source, std::string_view via) {
        std::scoped_lock guard(mutex);
        const bool valid = frame.chapter && !frame.save.empty() && (!source || source == map);
        if (is_playtest_command(command)) {
            if (!valid || !playing_ap) return engine.report(playtest_enter);
        } else log_line(std::format("Received via {}: {} (chapter {}, save {}, {}).", via, command,
                                    frame.chapter, frame.save, valid ? "queued" : "wrong map or save"));
        if (!valid) return;
        if (events.size() >= 1024) throw std::runtime_error("Too many pending console events.");
        finishing |= command == "tda_finish";
        events.push_back({frame, std::move(command), false, via == "pickup"});
    }

    void update() {
        auto current = engine.frame();
        playtest_changed |= map != engine.map || current.save != frame.save || current.chapter != frame.chapter ||
                            current.player != frame.player;
        if (current.chapter && !saves.mounted) saves.seal();
        if ((current.playing && !frame.playing) || (current.hud_visible && !frame.hud_visible) ||
            current.save != frame.save || map != engine.map)
            engine.shop_labels({});
        if (!current.playing || !current.hud_visible || current.chapter != frame.chapter || current.save != frame.save)
            engine.hud_active = false;
        int destination = 0;
        bool leaving = false;
        {
            std::scoped_lock guard(mutex);
            destination = detour;
            if (current.save != frame.save) engine.clear_notification();
            if (map != engine.map || current.save != frame.save) {
                test_commands.clear();
                environment_only = nullptr;
                finishing = false;
            }
            leaving = finishing;
            map = engine.map;
            if (!current.player || current.player != frame.player) landed = Clock::now();
            if (current.chapter && (current.chapter != frame.chapter || current.save != frame.save))
                log_line(std::format("Campaign map entered (save {}, chapter {}).", current.save, current.chapter));
            frame = current;
        }
        std::unique_lock guard(runtime.mutex, std::try_to_lock);
        if (!guard) return;
        auto c = runtime.campaign.get();
        auto& test = runtime.playtest;
        const bool changed = std::exchange(playtest_changed, false);
        if (test && changed) {
            test->cancel();
            test->last = 0;
        }
        if (!c || !c->ready || runtime.stopped || !saves.active()) {
            playing_ap = false;
            engine.hud_active = false;
            engine.set_sigil_limit(0);
            engine.set_tutorials_disabled(disable_tutorials());
            if (waiting_for_client) {
                waiting_for_room = true;
                engine.notify("Connect to your slot in the Archipelago client.");
            }
            return;
        }
        if (waiting_for_room) {
            waiting_for_room = false;
            engine.notify("Archipelago connected. Open Campaign to see your save.");
        }
        playing_ap = current.chapter && selected(current.save);
        // the end screen already runs under the name of the next map, which can be locked in this room
        const bool passing = destination || leaving || Clock::now() - departed < 5s;
        if (playing_ap && !passing && !c->accessible(current.chapter)) {
            playing_ap = false;
            guard.unlock();
            engine.exit_level();
            return;
        }
        if (playing_ap) engine.combat_frame(current, c->room.options.at("trap_safety").get<bool>());
        // flying the dragon never counts as playing
        const bool in_control = current.player && (current.playing || !current.on_foot);
        if (destination && playing_ap && in_control && !engine.changing_map() && Clock::now() - landed > 2s) {
            guard.unlock();
            cancel_resume();
            departed = Clock::now();
            return engine.travel(destination, runtime.catalog.chapters.at(destination).checkpoint);
        }
        engine.set_sigil_limit(playing_ap ? c->room.options.at("max_life_sigils").get<int>() : 0);
        engine.set_tutorials_disabled(disable_tutorials());
        std::deque<Event> batch;
        {
            std::scoped_lock lock(mutex);
            batch.swap(events);
        }
        bool exit = false;
        for (const auto& event : batch) {
            if (is_playtest_command(event.command)) {
                if (changed || !playing_ap || current.save != event.origin.save || current.chapter != event.origin.chapter ||
                    current.player != event.origin.player) engine.report(playtest_enter);
                else runtime.playtest_command(current, event.command, [&](const auto& line) { engine.report(line); });
                continue;
            }
            if (!selected(event.origin.save)) {
                log_line("Ignored command for an unselected save: " + event.command);
                continue;
            }
            if (event.death) {
                if (event.origin.save == c->progress.save) c->died();
                continue;
            }
            if (event.command == "noclip" || event.command == "notarget" || event.command == "killai") {
                if (current.save == event.origin.save && current.chapter == event.origin.chapter &&
                    (!event.origin.player || !current.player || current.player == event.origin.player)) {
                    if (!test_commands.insert(event.command).second && event.command != "killai")
                        test_commands.erase(event.command);
                }
            } else if (event.command == "tda_exit") {
                exit = current.save == event.origin.save && current.chapter == event.origin.chapter &&
                    (c->progress.finishing.contains(current.chapter) || c->progress.finished.contains(current.chapter));
            } else {
                c->signal(event.origin, event.command);
                auto check = runtime.catalog.checks.find({
                    event.command.starts_with("tda_check ") ? event.origin.chapter : 0, event.command});
                if (check != runtime.catalog.checks.end()) {
                    if (event.pickup && test && event.origin.save == current.save && event.origin.chapter == current.chapter &&
                        event.origin.player == current.player) {
                        auto stop = std::ranges::find(test->route, check->second, &Playtest::Stop::id);
                        if (stop != test->route.end()) stop->hooked = true;
                    }
                    const Id id = check->second;
                    if (runtime.catalog.replay_graphs.contains(id)) engine.prepare_pickups(*c);
                    const auto status = c->progress.pending.contains(id) ? "pending" :
                        c->reported.contains(id) ? "confirmed" : "rejected";
                    log_line(std::format("Check {}: {}.", id, status));
                } else if (event.command.starts_with("tda_check ")) log_line("Unknown pickup for this chapter.");
            }
        }
        const bool slayer = playing_ap && current.on_foot;
        if (current.playing && slayer) {
            for (const auto& name : test_commands) engine.test_command(name);
            test_commands.clear();
        }
        if (current.save == c->progress.save && !current.save.empty()) {
            auto& pending = c->progress.finishing;
            if (!pending.empty() && Clock::now() >= next_finish) {
                next_finish = Clock::now() + 100ms;
                auto done = std::find_if(pending.begin(), pending.end(), [&](int n) {
                    return engine.completed(runtime.catalog.chapters.at(n).completion);
                });
                if (done != pending.end()) c->finish(*done);
            }
        }
        const bool linking = c->progress.save.empty();
        c->tick(current, engine);
        engine.hud_active = current.playing && current.hud_visible && playing_ap && current.save == c->progress.save;
        if (test && (!playing_ap || exit || !c->online || !runtime.connected || current.save != c->progress.save))
            test->cancel();
        if (test && in_control && test->travel) {
            auto trip = std::move(*test->travel);
            test->cancel();
            guard.unlock();
            return engine.travel(trip.chapter, trip.checkpoint);
        }
        const auto candidate = slayer && !exit ? engine.contact(current, *c) : nullptr;
        if (test && current.playing && slayer && !candidate) engine.visit(*test, *c);
        if (linking && !c->progress.save.empty()) log_line("Linked campaign to " + current.save + ".");
        const bool split = slayer && c->room.options.at("split_shield_saw_capabilities").get<bool>();
        engine.configure_shield(slayer, !split || c->owns("Shield Block"), !split || c->owns("Shield Throw Damage"),
                                !slayer || c->owns("Shield Recall Slam"));
        environment_only = slayer && !c->owns("Shield Charge")
            ? reinterpret_cast<Ptr>(current.player) : nullptr;
        guard.unlock();
        if (candidate && !runtime.stopped) {
            const auto id = candidate->id;
            const bool accepted = engine.collect(*candidate, pickup);
            log_line(std::format("AP contact {} accepted={}", id, accepted));
        }
        if (exit) engine.exit_level();
    }
};

// the game's command table keeps the callbacks until process exit
Bridge* bridge;

void campaign_slots(Ptr screen) {
    auto& b = *bridge;
    saves.seal();
    std::string save;
    bool reserved = false;
    try {
        {
            std::scoped_lock guard(b.runtime.mutex);
            auto c = b.runtime.campaign.get();
            if (b.runtime.stopped) b.engine.notify(b.stop_reason());
            else if (c && c->ready && !saves.active()) b.engine.notify(restart_message);
            else if (c && c->ready) {
                reserved = !c->reserved_save().empty();
                save = reserved ? c->reserved_save() : ap_save;
            }
            else if (!b.waiting_for_client) b.engine.notify("Archipelago is syncing. Reopen Campaign once connected.");
        }
        if (!save.empty()) {
            const auto exists = b.engine.save_exists(save);
            if (!exists) {
                b.engine.notify("Wait for Steam, then reopen Campaign.");
                save.clear();
            } else if ((*exists && !reserved) || *exists == SteamFiles{}.snapshot(saves.prefix + save).empty()) {
                saves.warning = backup_message;
                b.runtime.fail("Campaign slot cache disagrees with Steam or the room reservation.");
                b.engine.notify(backup_message);
                save.clear();
            }
        }
        b.engine.list_campaign(screen, save, b.campaign_slots);
    } catch (...) { b.runtime.fail("Cannot display the Archipelago save."); }
}

void new_game(Ptr menu, Ptr entry, int difficulty, bool extra) {
    auto& b = *bridge;
    b.cancel_resume();
    if (_ReturnAddress() != b.engine.new_game_return || !entry || *reinterpret_cast<int*>(entry + 0x158) != 1)
        return b.new_game(menu, entry, difficulty, extra);
    try {
        const auto save = b.engine.selected_save();
        Ptr selected = nullptr;
        alignas(16) unsigned char start[0x160];
        std::shared_future<void> reservation;
        std::string reason;
        {
            std::scoped_lock guard(b.runtime.mutex);
            auto c = b.runtime.campaign.get();
            if (b.runtime.stopped) reason = b.stop_reason();
            else if (!c || !c->ready) reason = "Wait for Archipelago to connect before starting a campaign.";
            else if (!saves.active()) reason = restart_message;
            else if (save != (c->reserved_save().empty() ? ap_save : c->reserved_save()))
                reason = "Select the Archipelago save in Campaign.";
            else {
                const int first = c->room.options.at("starting_chapters").front();
                selected = b.engine.launch_option(first);
                if (!selected) reason = "Cannot find the starting chapter. Check the installed mod and catalog.";
                else if (b.engine.occupied(menu) || b.engine.save_exists(save).value_or(true) ||
                         !SteamFiles{}.snapshot(saves.prefix + save).empty() || !c->reserve(save, false)) {
                    selected = nullptr;
                    reason = "This slot contains a save. Reopen Campaign and use Continue.";
                } else {
                    reservation = c->pending_write();
                    b.engine.prepare_pickups(*c);
                    // New Game skips the checkpoint in the first part of a shared map, so nothing says which part opened
                    if (!b.runtime.catalog.chapters.at(first).checkpoints.empty()) {
                        std::memcpy(start, selected, sizeof(start));
                        std::memcpy(start + 0xa8, selected + 0xd8, 0x30);
                        selected = start;
                    }
                }
            }
        }
        if (!selected) return b.blocked("New Game", save, 0, reason);
        if (reservation.valid()) reservation.get();
        log_line("New Game reserved " + save + ".");
        b.engine.clear_notification();
        b.engine.set_tutorials_disabled(true);
        b.new_game(menu, selected, difficulty, extra);
    } catch (...) { b.runtime.fail("Cannot start the selected campaign."); }
}

thread_local const char* requested_save = nullptr;

bool continue_slot(Ptr command) {
    auto& b = *bridge;
    b.cancel_resume();
    if (*reinterpret_cast<int*>(command + 0x178) != 1) return b.continue_slot(command);
    const auto previous = requested_save;
    requested_save = *reinterpret_cast<const char**>(command + 0x148);
    const auto result = b.continue_slot(command);
    requested_save = previous;
    return result;
}

bool can_continue(Ptr menu) {
    auto& b = *bridge;
    const auto caller = _ReturnAddress();
    if (b.can_continue(menu)) return true;
    if (caller != b.engine.slot_check && caller != b.engine.continue_check) return false;
    try {
        const auto save = b.engine.selected_save();
        // the slot command checks the previous selection before switching saves
        if (caller == b.engine.slot_check && requested_save && save != requested_save) {
            std::scoped_lock guard(b.runtime.mutex);
            if (b.selected(requested_save)) return true;
        }
        log_line(std::format("Native Continue unavailable (save {}).", save.empty() ? "unknown" : save));
    } catch (...) { log_line("Continue blocked: cannot verify the requested slot."); }
    return false;
}

void resume(Ptr menu, int type) {
    auto& b = *bridge;
    b.cancel_resume();
    if (type != 1) return b.resume(menu, type);
    const bool direct = _ReturnAddress() == b.engine.continue_check + 29;
    try {
        const auto slot = b.menu_save();
        if (requested_save && (slot.save != requested_save || !b.can_continue(menu)))
            return b.blocked("Continue", slot.save, slot.chapter, "Could not load this slot. Select the save again.");
        int chapter = slot.chapter;
        {
            std::scoped_lock guard(b.runtime.mutex);
            if (auto c = b.selected(slot.save)) chapter = c->continue_chapter(slot.chapter);
        }
        if (!b.access("Continue", slot.save, chapter).open) return;
        if (chapter != slot.chapter) {
            if (!b.open_from_continue(chapter, slot))
                b.blocked("Continue", slot.save, chapter, "Could not resume this save. Reopen Campaign.");
            return;
        }
        // let the menu finish selecting the slot before resuming its checkpoint
        if (requested_save || direct) {
            std::scoped_lock guard(b.mutex);
            if (!b.frame.chapter) {
                b.pending_resume = ResumeRequest{slot, menu, Clock::now()};
                log_line(requested_save ? "Continue queued with explicit slot." : "Continue queued with current selection.");
                return;
            }
        }
        b.resume_campaign(menu);
    } catch (...) { b.runtime.fail("Cannot continue the selected campaign."); }
}

void chapter_button(Ptr screen, Ptr save, Ptr entry, const char* map, const char* checkpoint, bool open, bool current) {
    auto& b = *bridge;
    const bool campaign = entry ? *reinterpret_cast<int*>(entry + 0x158) == 1
                                : save && *reinterpret_cast<int*>(save + 0x70) == 1;
    if (campaign) {
        try {
            int index = -1;
            const int n = b.card(entry, map, checkpoint, index);
            const auto access = b.access("Select", b.engine.selected_save(save), n, true);
            open = access.open;
            current = open && !access.finished && (index < 0 ? current : b.menu_save().chapter == n);
        } catch (...) {
            log_line("Select blocked: cannot read the chapter or save.");
            open = current = false;
        }
    }
    b.chapter_button(screen, save, entry, map, checkpoint, open, current);
}

Ptr lookup(Ptr data, const char* map, const char* checkpoint) {
    auto& b = *bridge;
    const auto caller = _ReturnAddress();
    if (caller == b.engine.chapter_button + 0xa2 && data && map && *reinterpret_cast<int*>(data + 0x70) == 1) {
        try {
            const int chapter = b.runtime.catalog.chapter(map, checkpoint ? checkpoint : "");
            std::scoped_lock guard(b.runtime.mutex);
            auto c = b.selected(b.engine.selected_save(data));
            if (c && chapter) {
                const auto checks = c->chapter_checks(chapter);
                if (checks.total) {
                    // the card reads only the fraction at +3c, including for an unvisited map
                    struct Card { unsigned char unused[0x3c]; float fraction; };
                    thread_local Card card{};
                    card.fraction = float(checks.found) / checks.total;
                    return reinterpret_cast<Ptr>(&card);
                }
            }
        } catch (...) { log_line("Cannot read chapter progress."); }
    }
    if ((caller != b.engine.replay_return && caller != b.engine.replay_fallback) ||
        !data || *reinterpret_cast<int*>(data + 0x70) != 1)
        return b.lookup(data, map, checkpoint);
    b.cancel_resume();
    // the replay command only reads the permission byte at +38
    struct Permission { unsigned char unused[0x38]{}; unsigned char allowed; };
    static Permission allowed{{}, 1}, denied{{}, 0};
    try {
        const int chapter = map ? b.runtime.catalog.chapter(map, checkpoint ? checkpoint : "") : 0;
        const auto save = b.engine.selected_save(data);
        if (save != b.engine.selected_save()) {
            b.blocked("Replay", save, chapter, "The selected save changed. Open Chapter Select again.");
            return reinterpret_cast<Ptr>(&denied);
        }
        const auto access = b.access("Replay", save, chapter);
        if (!access.open) return reinterpret_cast<Ptr>(&denied);
        b.engine.clear_notification();
        b.engine.set_tutorials_disabled(true);
        const auto slot = b.menu_save();
        if (b.open_from_continue(chapter, slot)) return reinterpret_cast<Ptr>(&denied);
        if (access.finished || slot.chapter == chapter) return reinterpret_cast<Ptr>(&allowed);
        b.blocked("Replay", save, chapter, "Cannot open this chapter yet. Replay a finished chapter first.");
        return reinterpret_cast<Ptr>(&denied);
    } catch (...) {
        b.blocked("Replay", {}, 0, "Could not verify the selected chapter.");
        return reinterpret_cast<Ptr>(&denied);
    }
}

void end_button(Ptr screen, Ptr entry, const char* map, const char* checkpoint, int type, bool active, bool next, bool locked) {
    auto& b = *bridge;
    if (type == 1) {
        try {
            int index = -1;
            const int n = b.card(entry, map, checkpoint, index);
            const auto access = b.access("End screen", b.engine.selected_save(), n, true);
            locked = !access.open;
            next = access.next;
            active = next || access.finished;
            if (next) *reinterpret_cast<int*>(screen + 0x288) = index < 0 ? n - 1 : index;
        } catch (...) {
            log_line("End screen blocked: cannot read the chapter or save.");
            locked = true;
            active = next = false;
        }
    }
    b.end_button(screen, entry, map, checkpoint, type, active, next, locked);
}

bool map_change(Ptr command) {
    auto& b = *bridge;
    b.cancel_resume();
    const auto map = *reinterpret_cast<const char**>(command + 0x148);
    if (map && (std::string_view(map).starts_with("game/sp/") || std::string_view(map).starts_with("maps/game/sp/"))) {
        try {
            const auto checkpoint = *reinterpret_cast<const char**>(command + 0x178);
            const int n = b.runtime.catalog.chapter(map, checkpoint ? checkpoint : "");
            // the end screen takes the map from the card's position instead of the displayed chapter
            if (n && *reinterpret_cast<Ptr*>(command)) {
                const int shown = b.chapter_at(n - 1);
                const auto& chapters = b.runtime.catalog.chapters;
                if (shown && shown != n && chapters.contains(shown))
                    return b.engine.open_map(shown, chapters.at(shown).checkpoint);
            }
            if (!b.access("Map change", b.engine.selected_save(), n).open) return false;
        } catch (...) {
            b.blocked("Map change", {}, 0, "Could not verify the destination chapter.");
            return false;
        }
    }
    return b.map_change(command);
}

void map_failed(Ptr game) {
    auto& b = *bridge;
    b.cancel_resume();
    const auto reason = *reinterpret_cast<const char**>(game + 0xd3b0);
    log_line(std::format("The game could not open the map: {}", reason && *reason ? reason : "no reason given."));
    b.map_failed(game);
}

void inventory(Ptr actor, bool restore) {
    auto& b = *bridge;
    Id weapon = 0;
    try {
        const auto save = b.engine.selected_save();
        std::scoped_lock guard(b.runtime.mutex);
        if (auto c = b.selected(save)) {
            weapon = c->room.options.at("loadout").front();
            b.engine.set_sigil_limit(c->room.options.at("max_life_sigils").get<int>());
        }
    } catch (...) { b.runtime.fail("Cannot resolve the starting weapon."); }
    b.engine.start_inventory(actor, restore, weapon, b.inventory);
}

void command(const Args* args, Ptr source) {
    if (bridge->runtime.stopped || !args || args->count < 1 || args->count > 32 || !args->values[0]) return;
    if (args->count > 3 && !is_playtest_command(args->values[0])) return;
    try {
        std::string text;
        for (int i = 0; i < args->count; ++i) {
            if (!args->values[i] || strnlen_s(args->values[i], 512) == 512) return;
            if (i) text += ' ';
            text += args->values[i];
        }
        bridge->enqueue(std::move(text), source, "console");
    } catch (...) { bridge->runtime.fail("Cannot queue a console command."); }
}

void execute_args(Ptr system, const Args* args, Ptr source) {
    auto& b = *bridge;
    if (!b.runtime.stopped && b.playing_ap && args && args->count > 0 && args->values[0] && b.engine.accepts(system)) {
        if (is_playtest_command(args->values[0])) return command(args, nullptr);
        if (args->count == 1) for (const auto* name : {"noclip", "killai", "notarget"}) {
            if (_stricmp(args->values[0], name)) continue;
            try { b.enqueue(name, nullptr, "console"); }
            catch (...) { b.runtime.fail("Cannot queue a test command."); }
            return;
        }
    }
    b.execute_args(system, args, source);
}

Ptr find_graph(Ptr decls) {
    return bridge->engine.graph_descriptor(decls, bridge->find_graph);
}

Ptr load_graph(Ptr decls) {
    return bridge->engine.graph_descriptor(decls, bridge->load_graph);
}

void node(Ptr first, Ptr second, Ptr context) {
    auto& b = *bridge;
    if (!b.runtime.stopped) {
        try {
            auto text = b.engine.fixed_command(context);
            if (text.starts_with("tda_part ")) {
                b.engine.loaded_part(std::stoi(text.substr(9)));
                return;
            }
            if (text.starts_with("tda_check ") ||
                text.starts_with("tda_mastery ") || text == "tda_finish" || text == "tda_exit") {
                b.enqueue(std::move(text), nullptr, "logic");
                return;
            }
        } catch (...) { b.runtime.fail("Cannot read the logic event."); }
    }
    b.execute(first, second, context);
}

void reward_user(Ptr system, Ptr quest, Ptr reward, bool notify) {
    auto& b = *bridge;
    std::string command;
    if (_ReturnAddress() == b.engine.purchase_return) {
        try { command = b.engine.purchase_command(quest, reward); }
        catch (...) { b.runtime.fail("Cannot identify the Shrine purchase."); }
    }
    if (command.empty()) return b.reward_user(system, quest, reward, notify);

    // keep the decl intact for the Arsenal and omit perks only from this payout
    alignas(16) unsigned char payment[0xe0];
    std::memcpy(payment, reward, sizeof(payment));
    std::memset(payment + 0x08, 0, 0x18);
    b.reward_user(system, quest, payment, notify);
}

thread_local bool buying_weapon = false;
thread_local bool viewing_equipment = false;

std::string purchase_label(const Campaign& campaign, Id id, const Price& price, const Counts& stats) {
    if (campaign.progress.local.contains(id)) return "{#color(254,182,105)}Purchased{#reset()}";
    if (!price.weapon_stat.empty()) {
        const auto& weapon = campaign.catalog.items.at(price.upgrade).needs.back();
        if (!campaign.owns(weapon)) return "Requires " + weapon;
        if (stats.at(price.weapon_stat) == 0) return "Waiting for weapon unlock";
        if (price.previous && !campaign.progress.local.contains(price.previous)) return "Buy previous tier first";
        const int balance = stats.at(price.stat);
        if (balance >= 0 && balance < price.amount) {
            const auto unit = price.unit == "Ruby" && price.amount > 1 ? "Rubies" : price.unit;
            return std::format("Requires {} {}", price.amount, unit);
        }
    }
    return "Not purchased";
}

void refresh_labels(bool shopping) {
    auto& b = *bridge;
    try {
        Runtime::Scouts labels;
        if (shopping) {
            const auto stats = b.engine.shrine_stats();
            const auto scouts = b.runtime.scouts.load();
            std::unique_lock guard(b.runtime.mutex, std::try_to_lock);
            if (!guard || !b.runtime.campaign) return;
            const auto& progress = b.runtime.campaign->progress;
            std::set<Id> received;
            for (const auto& receipt : progress.history) received.insert(receipt.item);
            for (const auto& [id, price] : b.runtime.catalog.prices) {
                auto& label = labels[id];
                label = purchase_label(*b.runtime.campaign, id, price, stats);
                label += received.contains(price.upgrade) ? "  |  {#color(144,232,221)}Upgrade received{#reset()}"
                                                          : "  |  Awaiting upgrade";
                if (scouts && scouts->contains(id)) label += "\n" + scouts->at(id);
            }
        }
        b.engine.shop_labels(std::move(labels));
    } catch (...) { log_line("Cannot prepare Shrine previews."); }
}

void armory_rows(Ptr widget) {
    auto& b = *bridge;
    const bool shop = b.playing_ap && !b.runtime.stopped && b.engine.shop_view(widget, 0x320);
    refresh_labels(shop);
    const bool previous = std::exchange(buying_weapon, shop);
    b.armory_rows(widget);
    buying_weapon = previous;
}

int perk_index(Ptr comparer, Ptr entries, int count, Ptr* key) {
    auto& b = *bridge;
    const int index = b.perk_index(comparer, entries, count, key);
    if (index >= 0 && _ReturnAddress() == b.engine.armory_return && buying_weapon) {
        try {
            if (b.engine.unpaid_perk(*key)) return -1;
        } catch (...) { log_line("Cannot read the Arsenal purchase state."); }
    }
    return index;
}

bool upgrade_button(Ptr widget) {
    auto& b = *bridge;
    if (b.playing_ap && !b.runtime.stopped) {
        try {
            if (auto owned = b.engine.button_owned(widget)) return *owned;
        } catch (...) { log_line("Cannot read the upgrade button."); }
    }
    return b.upgrade_button(widget);
}

void upgrade_panel(Ptr widget) {
    auto& b = *bridge;
    const bool active = b.playing_ap && !b.runtime.stopped;
    const bool equipment = active && !b.engine.shop_view(widget, 0x240);
    refresh_labels(active && !equipment);
    const bool previous = std::exchange(viewing_equipment, equipment);
    b.upgrade_panel(widget);
    viewing_equipment = previous;
}

Ptr panel_quest(Ptr system, Ptr definition) {
    auto& b = *bridge;
    auto quest = b.panel_quest(system, definition);
    if (quest && _ReturnAddress() == b.engine.panel_return && viewing_equipment) {
        try {
            auto owned = b.engine.upgrade_owned(definition);
            if (!owned || (*owned == (*reinterpret_cast<int*>(quest + 0x10) == 4))) return quest;
            // only the read-only details panel sees this copy
            alignas(16) thread_local unsigned char preview[0xc8];
            std::memcpy(preview, quest, sizeof(preview));
            *reinterpret_cast<int*>(preview + 0x10) = *owned ? 4 : 3;
            return preview;
        } catch (...) { log_line("Cannot read the upgrade details."); }
    }
    return quest;
}

bool purchase(Ptr request) {
    auto& b = *bridge;
    if (!request) return b.purchase(request);
    const Price* price = nullptr;
    Id id = 0;
    Ptr actor = nullptr;
    int before = -1;
    try {
        const auto command = b.engine.identify_purchase(request, actor);
        if (command.empty()) return b.purchase(request);
        if (b.runtime.stopped) return false;
        id = b.runtime.catalog.checks.at({0, command});
        price = &b.runtime.catalog.prices.at(id);
        before = b.engine.slot_stat(actor, price->stat);
        std::unique_lock campaign_lock(b.runtime.mutex);
        std::unique_lock frame_lock(b.mutex);
        auto c = b.selected(b.frame.save);
        if (!c || !c->begin_purchase(b.frame, id, before)) {
            log_line(std::format("Shrine refused {}. Balance {}, cost {}.", id, before, price->amount));
            return false;
        }
        auto pending = c->pending_write();
        frame_lock.unlock();
        campaign_lock.unlock();
        // the native request expires on return, and the debit needs a durable receipt
        if (pending.valid()) pending.get();
    } catch (...) {
        b.runtime.fail("Cannot save the pending Shrine payment.");
        return false;
    }
    const bool paid = b.purchase(request);
    try {
        const int after = b.engine.slot_stat(actor, price->stat);
        std::scoped_lock guard(b.runtime.mutex);
        b.runtime.campaign->end_purchase(paid, after);
        if (paid && after != before - price->amount)
            log_line(std::format("Awaiting Shrine debit for {}. {} {} -> {}, cost {}.", id, price->stat, before, after, price->amount));
    } catch (...) { b.runtime.fail("Cannot verify the Shrine payment."); }
    return paid;
}

void init_use(Ptr prop) {
    auto& b = *bridge;
    try {
        if (!b.runtime.stopped) b.engine.prepare_key(prop);
    } catch (const std::exception& e) { b.runtime.fail(e.what()); }
    b.init_use(prop);
}

bool pickup(Ptr prop, Ptr actor, bool feedback) {
    auto& b = *bridge;
    Ptr map = nullptr;
    std::string text;
    try {
        if (!b.runtime.stopped) {
            std::scoped_lock guard(b.mutex);
            map = b.map;
            // the prop can be removed during pickup
            if (map && b.frame.player == reinterpret_cast<uintptr_t>(actor))
                text = b.engine.pickup_command(prop, b.frame.chapter);
        }
    } catch (...) { b.runtime.fail("Cannot identify the pickup."); }
    const bool collected = b.pick_up(prop, actor, feedback);
    if (collected && !text.empty()) {
        try { b.enqueue(std::move(text), map, "pickup"); }
        catch (...) { b.runtime.fail("Cannot queue the pickup."); }
    }
    return collected;
}

float absorb_damage(Ptr shell, Ptr source, Ptr attacker, Ptr damage, Ptr point, float amount, bool preview) {
    auto& b = *bridge;
    if (!b.runtime.stopped && shell && b.engine.unguarded == shell) return amount;
    return b.absorb_damage(shell, source, attacker, damage, point, amount, preview);
}

bool charge_target(Ptr filter, Ptr target, Ptr actor) {
    auto& b = *bridge;
    if (!b.charge_target(filter, target, actor)) return false;
    return b.runtime.stopped || b.environment_only != actor || !b.engine.targets_ai(target, actor);
}

float projectile_speed(Ptr ai, Ptr projectile) {
    auto& b = *bridge;
    const auto speed = b.projectile_speed(ai, projectile);
    return b.runtime.stopped || !b.playing_ap ? speed : speed * b.engine.tempo.load();
}

Ptr settings_view(Ptr dataset) {
    auto& b = *bridge;
    auto view = b.settings_view(dataset);
    b.engine.show_tutorial_option(dataset, view, b.disable_tutorials());
    return view;
}

bool tutorials(Ptr settings) {
    return !bridge->disable_tutorials() && bridge->tutorials(settings);
}

struct ChapterView {
    Ptr widget;
    bool details;
};
thread_local ChapterView chapter_view{};

template<bool details>
void chapter_progress(Ptr widget) {
    const auto previous = chapter_view;
    chapter_view = {widget, details};
    auto refresh = details ? bridge->chapter_details : bridge->chapter_tile;
    refresh(widget);
    chapter_view = previous;
}

void show_scout(std::string_view name, Ptr text, std::string_view source) {
    auto& b = *bridge;
    const auto& names = b.runtime.catalog.scout_strings;
    auto match = names.find(name);
    if (match == names.end() || !text) return;
    auto labels = b.runtime.scouts.load();
    if (!labels) return;
    auto label = labels->find(match->second);
    if (label == labels->end()) return;
    const auto& [id, reward] = *label;
    const auto& line = *reinterpret_cast<const char**>(text);
    if (!line || reward.empty()) return;
    if (!b.runtime.catalog.prices.contains(id) && std::string_view(line).find(reward) == std::string_view::npos)
        b.engine.append_scout(text, reward);
    if (line && std::string_view(line).find(reward) != std::string_view::npos && b.runtime.observe_scout(id))
        b.runtime.log(std::format("Observed reward for {} via {} ({}).", id, source, name));
}

int paragraphs(Ptr decl, Ptr list) {
    auto& b = *bridge;
    const int count = b.paragraphs(decl, list);
    if (!b.playing_ap || b.runtime.stopped || !decl || !list || count < 1 || count > 32) return count;
    try {
        const auto path = *reinterpret_cast<const char**>(decl + 8);
        // the widget gets a copy of the selected language's paragraphs
        if (path && *reinterpret_cast<int*>(list + 8) == count)
            show_scout(std::string_view(path).substr(0, std::strcspn(path, "$")), Game::last_paragraph(list), "paragraphs");
    } catch (...) { log_line("Cannot format scout paragraphs."); }
    return count;
}

Ptr localized(Ptr decl, Ptr text, Ptr language, int variant) {
    auto& b = *bridge;
    auto result = b.localized(decl, text, language, variant);
    if (!decl) return result;
    const char* path = *reinterpret_cast<const char**>(decl + 8);
    if (!path) return result;
    try {
        const auto name = std::string_view(path).substr(0, std::strcspn(path, "$"));
        if (name == "ui/mainmenu/campaign_select_text_body") {
            if (auto message = saves.warning.load()) b.engine.set_label(result, message);
            else if (b.runtime.stopped) b.engine.set_label(result, b.stop_reason());
            else if (b.waiting_for_client) b.engine.set_label(result, "Connect to your slot in the Archipelago client.");
            else if (b.runtime.connected && !saves.active()) b.engine.set_label(result, restart_message);
            return result;
        }
        if (b.runtime.stopped) return result;
        if (chapter_view.widget && name == "ui/mainmenu/chapter_details/completion_percent") {
            const int chapter = b.engine.menu_chapter(chapter_view.widget, chapter_view.details);
            if (!chapter) return result;
            std::string label;
            {
                std::scoped_lock guard(b.runtime.mutex);
                auto c = b.runtime.campaign.get();
                if (c && c->ready) label = c->chapter_checks(chapter).text();
            }
            b.engine.set_label(result, label);
            return result;
        }
        if (!b.playing_ap) {
            if (!std::strcmp(path, "ui/mainmenu/campaign_save_slot_new"))
                b.engine.append_scout(result, "Archipelago");
            return result;
        }
        show_scout(name, result, "localized");
    } catch (...) { log_line("Cannot format a scout label."); }
    return result;
}

void overlay(Ptr canvas) {
    if (_ReturnAddress() == bridge->engine.overlay_return) {
        try { bridge->engine.paint(canvas); }
        catch (...) { bridge->runtime.fail("Could not draw the notification."); }
    }
    bridge->overlay(canvas);
}

void player_killed(Ptr actor) {
    auto& b = *bridge;
    try {
        if (actor && !actor[0x2dc3] && b.playing_ap && !b.runtime.stopped) {
            std::scoped_lock guard(b.mutex);
            if (b.frame.player == reinterpret_cast<uintptr_t>(actor))
                b.events.push_back({b.frame, {}, true});
        }
    } catch (...) { b.runtime.fail("Cannot queue the player death."); }
    b.player_killed(actor);
}

bool revive(Ptr manager, Ptr damage, bool preview) {
    if (!bridge->runtime.stopped && !preview && damage && bridge->engine.bypass_sigil(manager)) return false;
    return bridge->can_revive(manager, damage, preview);
}

void pump(Ptr system, Ptr map) {
    auto& b = *bridge;
    if (!b.engine.accepts(system) || b.pumping.test_and_set()) {
        b.original(system, map);
        return;
    }
    try { b.engine.register_commands(system, command); }
    catch (...) { b.runtime.fail("Cannot register console commands."); }
    b.original(system, map);
    try {
        if (!b.runtime.stopped) {
            if (steam_account() != b.account) b.runtime.fail("Steam profile changed. Restart the game.");
            else {
                b.update();
                b.submit_resume(Clock::now());
            }
        } else {
            b.engine.set_tutorials_disabled(false);
            b.engine.set_sigil_limit(0);
        }
    } catch (const std::exception& e) { b.runtime.fail(e.what()); }
    b.pumping.clear();
}

void install_save_catalog() {
    saves.catalog = find_save_catalog();
    const auto status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) throw std::runtime_error("Cannot initialize Maykr hooks.");
    if (MH_CreateHook(saves.catalog.enumerate, reinterpret_cast<void*>(enumerate_saves),
                      reinterpret_cast<void**>(&saves.enumerate)) != MH_OK ||
        MH_EnableHook(saves.catalog.enumerate) != MH_OK)
        throw std::runtime_error("Cannot watch the first Steam save list.");
}

void install(Bridge& b) {
    auto hook = []<class T>(const char* name, Ptr address, T handler, T& original) {
        auto result = MH_CreateHook(address, reinterpret_cast<void*>(handler), reinterpret_cast<void**>(&original));
        if (result == MH_OK) result = MH_QueueEnableHook(address);
        if (result != MH_OK)
            throw std::runtime_error(std::format("Cannot prepare hook {} ({}).", name, MH_StatusToString(result)));
        log_line(std::format("Hook {} queued.", name));
    };
    hook("settingsView", b.engine.settings_view, settings_view, b.settings_view);
    hook("tutorialOption", b.engine.tutorials_enabled, tutorials, b.tutorials);
    hook("localized", b.engine.localized, localized, b.localized);
    hook("paragraphs", b.engine.paragraphs, paragraphs, b.paragraphs);
    hook("pump", b.engine.pump, pump, b.original);
    hook("executeArgs", b.engine.execute_args, execute_args, b.execute_args);
    hook("logic", b.engine.logic, node, b.execute);
    hook("findGraph", b.engine.find_graph, find_graph, b.find_graph);
    hook("loadGraph", b.engine.load_graph, load_graph, b.load_graph);
    hook("initUse", b.engine.init_use, init_use, b.init_use);
    hook("pickup", b.engine.pickup, pickup, b.pick_up);
    hook("reward", b.engine.reward_user, reward_user, b.reward_user);
    hook("purchase", b.engine.purchase, purchase, b.purchase);
    hook("armoryRows", b.engine.armory_rows, armory_rows, b.armory_rows);
    hook("perkIndex", b.engine.perk_index, perk_index, b.perk_index);
    hook("upgradeButton", b.engine.upgrade_button, upgrade_button, b.upgrade_button);
    hook("upgradePanel", b.engine.upgrade_panel, upgrade_panel, b.upgrade_panel);
    hook("panelQuest", b.engine.panel_quest, panel_quest, b.panel_quest);
    hook("absorbDamage", b.engine.absorb_damage, absorb_damage, b.absorb_damage);
    hook("chargeTarget", b.engine.charge_target, charge_target, b.charge_target);
    hook("projectileSpeed", b.engine.projectile_speed, projectile_speed, b.projectile_speed);
    hook("playerKilled", b.engine.player_killed, player_killed, b.player_killed);
    hook("canRevive", b.engine.can_revive, revive, b.can_revive);
    hook("overlay", b.engine.overlay, overlay, b.overlay);
    hook("campaignSlots", b.engine.campaign_slots, campaign_slots, b.campaign_slots);
    hook("newGame", b.engine.new_game, new_game, b.new_game);
    hook("continueSlot", b.engine.continue_slot, continue_slot, b.continue_slot);
    hook("canContinue", b.engine.can_continue, can_continue, b.can_continue);
    hook("continue", b.engine.resume, resume, b.resume);
    hook("chapterButton", b.engine.chapter_button, chapter_button, b.chapter_button);
    hook("chapterTile", b.engine.chapter_tile, chapter_progress<false>, b.chapter_tile);
    hook("chapterDetails", b.engine.chapter_details, chapter_progress<true>, b.chapter_details);
    hook("replay", b.engine.lookup, lookup, b.lookup);
    hook("endButton", b.engine.end_button, end_button, b.end_button);
    hook("mapChange", b.engine.map_change, map_change, b.map_change);
    hook("mapFailed", b.engine.map_failed, map_failed, b.map_failed);
    hook("inventory", b.engine.inventory, inventory, b.inventory);
    const auto result = MH_ApplyQueued();
    if (result != MH_OK) {
        MH_DisableHook(MH_ALL_HOOKS);
        throw std::runtime_error(std::format("Cannot activate Maykr hooks ({}).", MH_StatusToString(result)));
    }
    log_line("All Maykr hooks installed.");
}
}

void start() noexcept try {
    const auto name = executable().filename();
    if (!_wcsicmp(name.c_str(), L"idTechLauncher.exe")) {
        log_line("Maykr started in idTechLauncher.exe. Forwarding WinMM only.");
        return;
    }
    if (_wcsicmp(name.c_str(), L"DOOMTheDarkAges.exe")) return;
    log_line("Maykr Core " MAYKR_VERSION " started in DOOMTheDarkAges.exe.");
    const bool supported = supported_build();
    auto root = local_folder();
    if (!supported) {
        log_line("Unsupported build. No hooks installed.");
        return;
    }
    install_save_catalog();
    log_line("Loading catalog.json and checking signatures.");
    auto pending = std::make_unique<Bridge>();
    pending->runtime.log = log_line;
    pending->runtime.select_save = [](const Campaign& campaign) {
        try {
            {
                std::scoped_lock lock(bridge->mutex);
                if (steam_account() != bridge->account || bridge->frame.chapter)
                    throw std::runtime_error("Cannot switch the active Steam profile or campaign.");
            }
            saves.select(campaign, SteamFiles{});
        } catch (...) {
            if (!saves.warning.load()) saves.warning = backup_message;
            saves.ready.notify_all();
            throw;
        }
    };
    pending->runtime.submit = [](std::function<void()> job) {
        return queue_write([job = std::move(job)] {
            static std::exception_ptr failure;
            if (failure) std::rethrow_exception(failure);
            try { job(); }
            catch (...) {
                failure = std::current_exception();
                bridge->runtime.fail("Cannot save campaign progress.");
                throw;
            }
        });
    };
    log_line("Waiting for Steam account.");
    for (int attempt = 0; attempt < 1200 && !pending->account; ++attempt) {
        std::this_thread::sleep_for(100ms);
        pending->account = steam_account();
    }
    if (!pending->account) throw std::runtime_error("Steam account unavailable.");
    log_line("Steam account ready. Preparing hooks.");
    bridge = pending.release();
    const auto& warning = bridge->runtime.catalog.warning;
    if (!warning.empty()) {
        saves.warning = warning.c_str();
        bridge->runtime.fail(warning);
    }
    install(*bridge);
    if (bridge->runtime.stopped) return;
    log_line("Waiting for the local Archipelago client.");
    if (auto cfg = wait_for_client(root, bridge->runtime.stopped)) {
        bridge->waiting_for_client = false;
        log_line("Connecting to Archipelago.");
        bridge->runtime.run(*cfg, root / "campaigns" / std::to_string(bridge->account));
    }
} catch (const Json::exception&) {
    if (bridge) bridge->runtime.stopped = true;
    log_line("Invalid catalog or campaign data.");
} catch (const std::exception& e) {
    if (bridge) bridge->runtime.stopped = true;
    log_line(e.what());
} catch (...) {
    if (bridge) bridge->runtime.stopped = true;
    log_line("Maykr initialization failed.");
}
}
