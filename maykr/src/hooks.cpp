#include "engine.h"

#include <windows.h>
#include <MinHook.h>
#include <intrin.h>
#include <algorithm>
#include <cstring>
#include <format>
#include <fstream>
#include <optional>
#include <thread>

namespace maykr {
void log_line(std::string_view message) noexcept {
    try {
        SYSTEMTIME time;
        GetLocalTime(&time);
        const auto line = std::format("[{:04}-{:02}-{:02} {:02}:{:02}:{:02} pid={}] {}\n",
            time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, GetCurrentProcessId(), message);
        OutputDebugStringA(line.c_str());
        static std::mutex output;
        std::scoped_lock guard(output);
        const auto root = local_folder();
        fs::create_directories(root);
        std::ofstream(root / "maykr.log", std::ios::app) << line;
    } catch (...) {
        OutputDebugStringA("[Maykr] Cannot write maykr.log.\n");
    }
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

struct Event {
    Frame origin;
    std::string command;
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
    Runtime runtime{executable().parent_path() / "catalog.json"};
    Game engine{runtime.catalog};
    Localized localized;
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
    EndButton end_button;
    MapChange map_change;
    Lookup lookup;
    Inventory inventory;
    std::atomic_flag pumping{};
    std::mutex mutex;
    std::deque<Event> events;
    Ptr map = nullptr;
    Frame frame;
    uint64_t account = 0;
    int previous_state = 0;
    std::set<std::string> test_commands;
    std::optional<ResumeRequest> pending_resume;

    void cancel_resume() {
        std::scoped_lock guard(mutex);
        pending_resume.reset();
    }

    void resume_campaign(Ptr menu) {
        engine.clear_notification();
        engine.set_tutorials_disabled(true);
        resume(menu, 1);
        log_line("Continue dispatched.");
    }

    void submit_resume(Clock::time_point now) {
        ResumeRequest request;
        {
            std::scoped_lock guard(mutex);
            if (!pending_resume || now - pending_resume->created < 120ms) return;
            request = std::move(*pending_resume);
            pending_resume.reset();
            if (frame.chapter || now - request.created > 1s || runtime.stopped) {
                log_line("Continue canceled after menu transition or timeout.");
                return;
            }
        }
        const auto menu = engine.campaign_menu();
        const auto slot = engine.menu_save();
        if (!menu || menu != request.menu || slot.save != request.slot.save ||
            slot.chapter != request.slot.chapter || !can_continue(menu)) {
            log_line("Continue canceled after selection changed.");
            return;
        }
        if (access("Resume", slot.save, slot.chapter).open) resume_campaign(menu);
    }

    bool disable_tutorials() const {
        return !runtime.stopped && (runtime.connected || playing_ap);
    }

    Campaign* selected(const std::string& save) const {
        auto c = runtime.campaign.get();
        if (runtime.stopped || !c || !c->ready || save.empty()) return nullptr;
        return c->selected(save) ? c : nullptr;
    }

    const char* stop_reason() const {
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
            else if (save.empty()) reason = "Could not read the campaign slot. Select the save again.";
            else if (!c->selected(save)) {
                reason = "Open Campaign and select the Archipelago save for this room.";
                notify = true;
            } else if (!chapter) reason = "This map is unavailable. Select a chapter from this room.";
            else if (!c->accessible(chapter)) reason = "Chapter locked. Select an unlocked chapter for this room.";
            else {
                if (!button) engine.randomize_keys = c->room.options.value("add_secret_keys_to_pool", true);
                result.open = true;
                result.finished = c->progress.finished.contains(chapter);
                result.next = chapter == c->destination();
            }
        }
        if (!result.open) blocked(action, save, chapter, reason, notify);
        else log_line(std::format("{} allowed (save {}, chapter {}).", action, save, chapter));
        return result;
    }

    void enqueue(std::string command, Ptr source, std::string_view via) {
        std::scoped_lock guard(mutex);
        const bool valid = frame.chapter && !frame.save.empty() && (!source || source == map);
        log_line(std::format("Received via {}: {} (chapter {}, save {}, {}).", via, command,
                             frame.chapter, frame.save, valid ? "queued" : "wrong map or save"));
        if (!valid) return;
        if (events.size() >= 1024) throw std::runtime_error("Too many pending console events.");
        events.push_back({frame, std::move(command)});
    }

    void update() {
        auto current = engine.frame();
        {
            std::scoped_lock guard(mutex);
            if (current.save != frame.save) engine.clear_notification();
            if (map != engine.map || current.save != frame.save) {
                previous_state = 0;
                test_commands.clear();
                environment_only = nullptr;
            }
            map = engine.map;
            if (current.chapter && (current.chapter != frame.chapter || current.save != frame.save))
                log_line(std::format("Campaign map entered (save {}, chapter {}).", current.save, current.chapter));
            frame = current;
        }
        std::unique_lock guard(runtime.mutex, std::try_to_lock);
        if (!guard) return;
        auto c = runtime.campaign.get();
        if (!c || !c->ready || runtime.stopped) {
            playing_ap = false;
            engine.set_tutorials_disabled(disable_tutorials());
            if (waiting_for_client) {
                waiting_for_room = true;
                engine.notify("Open DOOM The Dark Ages Client in Archipelago and connect to your slot. Maykr will retry automatically.");
            }
            return;
        }
        if (waiting_for_room) {
            waiting_for_room = false;
            engine.notify("Archipelago connected. Open Campaign to see your save.");
        }
        playing_ap = current.chapter && selected(current.save);
        if (playing_ap) engine.combat_frame(current, c->room.options.value("trap_safety", true));
        engine.set_tutorials_disabled(disable_tutorials());
        std::deque<Event> batch;
        {
            std::scoped_lock lock(mutex);
            batch.swap(events);
        }
        bool exit = false;
        for (const auto& event : batch) {
            if (!selected(event.origin.save)) {
                log_line("Ignored command for an unselected save: " + event.command);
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
                    const Id id = check->second;
                    log_line(std::format("Check {}: {}.", id, c->progress.local.contains(id)
                        ? (c->progress.pending.contains(id) ? "pending" : "confirmed") : "rejected"));
                } else if (event.command.starts_with("tda_check ")) log_line("Unknown pickup for this chapter.");
            }
        }
        if (current.playing && playing_ap && runtime.catalog.chapters.at(current.chapter).slayer) {
            for (const auto& name : test_commands) engine.test_command(name);
            test_commands.clear();
        }
        if (current.save == c->progress.save && !current.save.empty()) {
            auto& pending = c->progress.finishing;
            auto done = std::find_if(pending.begin(), pending.end(), [&](int n) {
                return engine.completed(runtime.catalog.chapters.at(n).completion);
            });
            if (done != pending.end()) c->finish(*done);
            if ((engine.player_state == 6 || engine.player_state == 7) &&
                previous_state != 6 && previous_state != 7) c->died();
        }
        previous_state = engine.player_state;
        const bool linking = c->progress.save.empty();
        c->tick(current, engine);
        const auto candidate = playing_ap && !exit ? engine.contact(current, *c) : nullptr;
        if (linking && !c->progress.save.empty()) log_line("Linked campaign to " + current.save + ".");
        const bool slayer = current.player && playing_ap && runtime.catalog.chapters.at(current.chapter).slayer;
        engine.set_throw_damage(!slayer || !c->room.options.value("split_shield_saw_capabilities", true) ||
                                c->owns("Shield Throw Damage"));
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

constexpr char ap_save[] = "AUTOSAVE0";

void campaign_slots(Ptr screen) {
    auto& b = *bridge;
    std::string save;
    bool reserved = false;
    try {
        {
            std::scoped_lock guard(b.runtime.mutex);
            auto c = b.runtime.campaign.get();
            if (b.runtime.stopped) b.engine.notify(b.stop_reason());
            else if (c && c->ready) {
                reserved = !c->reserved_save().empty();
                save = reserved ? c->reserved_save() : ap_save;
            }
            else if (!b.waiting_for_client) b.engine.notify("Archipelago is syncing. Reopen Campaign once connected.");
        }
        if (!reserved && !save.empty() && b.engine.save_exists(save)) {
            b.engine.notify("The Archipelago slot is occupied. Connect to its original room and restart the game.");
            save.clear();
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
        std::string reason;
        {
            std::scoped_lock guard(b.runtime.mutex);
            auto c = b.runtime.campaign.get();
            if (b.runtime.stopped) reason = b.stop_reason();
            else if (!c || !c->ready) reason = "Wait for Archipelago to connect before starting a campaign.";
            else if (save != (c->reserved_save().empty() ? ap_save : c->reserved_save()))
                reason = "Select the Archipelago save in Campaign.";
            else {
                selected = b.engine.launch_option(c->room.options.at("starting_chapters").front());
                if (!selected) reason = "Cannot find the starting chapter. Check the installed mod and catalog.";
                else if (b.engine.occupied(menu) || b.engine.save_exists(save) || !c->reserve(save, false)) {
                    selected = nullptr;
                    reason = "This slot contains a save. Reopen Campaign and use Continue.";
                } else {
                    b.engine.randomize_keys = c->room.options.value("add_secret_keys_to_pool", true);
                }
            }
        }
        if (!selected) return b.blocked("New Game", save, 0, reason);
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
        const auto slot = b.engine.menu_save();
        if (requested_save && (slot.save != requested_save || !b.can_continue(menu)))
            return b.blocked("Continue", slot.save, slot.chapter, "Could not load this slot. Select the save again.");
        if (!b.access("Continue", slot.save, slot.chapter).open) return;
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
            const auto access = b.access("Select", b.engine.selected_save(save),
                                         map ? b.runtime.catalog.chapter(map) : 0, true);
            open = access.open;
            current = open && current && !access.finished;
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
    if ((caller != b.engine.replay_return && caller != b.engine.replay_fallback) ||
        !data || *reinterpret_cast<int*>(data + 0x70) != 1)
        return b.lookup(data, map, checkpoint);
    b.cancel_resume();
    // the replay command only reads the permission byte at +38
    struct Permission { unsigned char unused[0x38]{}; unsigned char allowed; };
    static Permission allowed{{}, 1}, denied{{}, 0};
    try {
        const int chapter = map ? b.runtime.catalog.chapter(map) : 0;
        const auto save = b.engine.selected_save(data);
        if (save != b.engine.selected_save()) {
            b.blocked("Replay", save, chapter, "The selected save changed. Open Chapter Select again.");
            return reinterpret_cast<Ptr>(&denied);
        }
        if (!b.access("Replay", save, chapter).open) return reinterpret_cast<Ptr>(&denied);
        b.engine.clear_notification();
        b.engine.set_tutorials_disabled(true);
        return reinterpret_cast<Ptr>(&allowed);
    } catch (...) {
        b.blocked("Replay", {}, 0, "Could not verify the selected chapter.");
        return reinterpret_cast<Ptr>(&denied);
    }
}

void end_button(Ptr screen, Ptr entry, const char* map, const char* checkpoint, int type, bool active, bool next, bool locked) {
    auto& b = *bridge;
    if (type == 1) {
        try {
            const int n = map ? b.runtime.catalog.chapter(map) : 0;
            const auto access = b.access("End screen", b.engine.selected_save(), n, true);
            locked = !access.open;
            next = access.next;
            active = next || access.finished;
            if (next) *reinterpret_cast<int*>(screen + 0x288) = n - 1;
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
            if (!b.access("Map change", b.engine.selected_save(), b.runtime.catalog.chapter(map)).open) return false;
        } catch (...) {
            b.blocked("Map change", {}, 0, "Could not verify the destination chapter.");
            return false;
        }
    }
    return b.map_change(command);
}

void inventory(Ptr actor, bool restore) {
    auto& b = *bridge;
    Id weapon = 0;
    try {
        const auto save = b.engine.selected_save();
        std::scoped_lock guard(b.runtime.mutex);
        if (auto c = b.selected(save)) weapon = c->room.options.at("loadout").front();
    } catch (...) { b.runtime.fail("Cannot resolve the starting weapon."); }
    b.engine.start_inventory(actor, restore, weapon, b.inventory);
}

void command(const Args* args, Ptr source) {
    if (bridge->runtime.stopped || !args || args->count < 1 || args->count > 3) return;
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
        if (args->count == 1) for (const auto* name : {"noclip", "killai", "notarget"}) {
            if (_stricmp(args->values[0], name)) continue;
            try { b.enqueue(name, nullptr, "console"); }
            catch (...) { b.runtime.fail("Cannot queue a test command."); }
            return;
        }
        if (args->count == 3 && !std::strcmp(args->values[0], "tda_recover")) return command(args, nullptr);
    }
    b.execute_args(system, args, source);
}

Ptr find_graph(Ptr decls) {
    return bridge->engine.compile_graph(decls) ? nullptr : bridge->find_graph(decls);
}

Ptr load_graph(Ptr decls) {
    return bridge->engine.compile_graph(decls) ? nullptr : bridge->load_graph(decls);
}

void node(Ptr first, Ptr second, Ptr context) {
    auto& b = *bridge;
    if (!b.runtime.stopped) {
        try {
            auto text = b.engine.fixed_command(context);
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

bool purchase(Ptr request) {
    auto& b = *bridge;
    if (!request) return b.purchase(request);
    const Price* price = nullptr;
    Ptr actor = nullptr;
    int before = -1;
    try {
        const auto command = b.engine.identify_purchase(request, actor);
        if (command.empty()) return b.purchase(request);
        if (b.runtime.stopped) return false;
        const auto id = b.runtime.catalog.checks.at({0, command});
        price = &b.runtime.catalog.prices.at(id);
        before = b.engine.wallet(actor, *price);
        std::scoped_lock guard(b.runtime.mutex, b.mutex);
        auto c = b.selected(b.frame.save);
        if (!c || !c->begin_purchase(b.frame, id, before)) {
            log_line(std::format("Shrine refused {}. Balance {}, cost {}.", command, before, price->amount));
            return false;
        }
    } catch (...) {
        b.runtime.fail("Cannot save the pending Shrine payment.");
        return false;
    }
    const bool paid = b.purchase(request);
    try {
        const int after = b.engine.wallet(actor, *price);
        std::scoped_lock guard(b.runtime.mutex);
        b.runtime.campaign->end_purchase(paid, after);
        log_line(std::format("Shrine {} -{}: {} -> {}.", price->stat, price->amount, before, after));
        if (paid && after != before - price->amount) log_line("Shrine debit mismatch. Check withheld.");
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

Ptr localized(Ptr decl, Ptr text, Ptr language, int variant) {
    auto& b = *bridge;
    auto result = b.localized(decl, text, language, variant);
    if (b.runtime.stopped || !decl) return result;
    const char* path = *reinterpret_cast<const char**>(decl + 8);
    if (!path) return result;
    try {
        if (!b.playing_ap) {
            if (!std::strcmp(path, "ui/mainmenu/campaign_save_slot_new"))
                b.engine.append_scout(result, "Archipelago");
            return result;
        }
        if (b.engine.feed_text(path, result)) return result;
        const auto& names = b.runtime.catalog.scout_strings;
        auto match = names.find(path);
        if (match == names.end()) return result;
        auto labels = b.runtime.scouts.load();
        if (labels) {
            auto label = labels->find(match->second);
            if (label != labels->end()) b.engine.append_scout(result, label->second);
        }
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
        } else b.engine.set_tutorials_disabled(false);
    } catch (const std::exception& e) { b.runtime.fail(e.what()); }
    b.pumping.clear();
}

void install(Bridge& b) {
    const auto status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) throw std::runtime_error("Cannot initialize Maykr hooks.");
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
    hook("pump", b.engine.pump, pump, b.original);
    hook("executeArgs", b.engine.execute_args, execute_args, b.execute_args);
    hook("logic", b.engine.logic, node, b.execute);
    hook("findGraph", b.engine.find_graph, find_graph, b.find_graph);
    hook("loadGraph", b.engine.load_graph, load_graph, b.load_graph);
    hook("initUse", b.engine.init_use, init_use, b.init_use);
    hook("pickup", b.engine.pickup, pickup, b.pick_up);
    hook("reward", b.engine.reward_user, reward_user, b.reward_user);
    hook("purchase", b.engine.purchase, purchase, b.purchase);
    hook("chargeTarget", b.engine.charge_target, charge_target, b.charge_target);
    hook("projectileSpeed", b.engine.projectile_speed, projectile_speed, b.projectile_speed);
    hook("canRevive", b.engine.can_revive, revive, b.can_revive);
    hook("overlay", b.engine.overlay, overlay, b.overlay);
    hook("campaignSlots", b.engine.campaign_slots, campaign_slots, b.campaign_slots);
    hook("newGame", b.engine.new_game, new_game, b.new_game);
    hook("continueSlot", b.engine.continue_slot, continue_slot, b.continue_slot);
    hook("canContinue", b.engine.can_continue, can_continue, b.can_continue);
    hook("continue", b.engine.resume, resume, b.resume);
    hook("chapterButton", b.engine.chapter_button, chapter_button, b.chapter_button);
    hook("replay", b.engine.lookup, lookup, b.lookup);
    hook("endButton", b.engine.end_button, end_button, b.end_button);
    hook("mapChange", b.engine.map_change, map_change, b.map_change);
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
    log_line("Maykr started in DOOMTheDarkAges.exe.");
    const bool supported = supported_build();
    auto root = local_folder();
    if (!supported) {
        log_line("Unsupported build. No hooks installed.");
        return;
    }
    log_line("Loading catalog.json and checking signatures.");
    auto pending = std::make_unique<Bridge>();
    pending->runtime.log = log_line;
    log_line("Waiting for Steam account.");
    for (int attempt = 0; attempt < 1200 && !pending->account; ++attempt) {
        std::this_thread::sleep_for(100ms);
        pending->account = steam_account();
    }
    if (!pending->account) throw std::runtime_error("Steam account unavailable.");
    log_line("Steam account ready. Preparing hooks.");
    bridge = pending.release();
    install(*bridge);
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
