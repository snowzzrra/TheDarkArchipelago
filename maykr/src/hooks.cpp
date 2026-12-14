#include "engine.h"

#include <windows.h>
#include <MinHook.h>
#include <intrin.h>
#include <algorithm>
#include <cstring>
#include <format>
#include <fstream>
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
    int spent;
};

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
    RewardUser reward_user;
    Purchase purchase;
    ChargeTarget charge_target;
    std::atomic<Ptr> environment_only = nullptr;
    Revive can_revive;
    Overlay overlay;
    NewGame new_game;
    Continue resume;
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
    bool noclip_requested = false;

    bool disable_tutorials() const {
        return !runtime.stopped && (runtime.connected || playing_ap);
    }

    Campaign* selected(const std::string& save) const {
        auto c = runtime.campaign.get();
        if (runtime.stopped || !c || !c->ready || save.empty()) return nullptr;
        return c->selected(save) ? c : nullptr;
    }

    bool open(const char* name, bool& finished) {
        const auto save = engine.selected_save();
        std::scoped_lock guard(runtime.mutex);
        auto c = selected(save);
        const int n = name ? runtime.catalog.chapter(name) : 0;
        if (!c || !c->accessible(n)) return false;
        finished = c->progress.finished.contains(n);
        return true;
    }

    void enqueue(std::string command, Ptr source, std::string_view via, int spent = 0) {
        std::scoped_lock guard(mutex);
        const bool valid = frame.chapter && !frame.save.empty() && (!source || source == map);
        log_line(std::format("Received via {}: {} (chapter {}, save {}, {}).", via, command,
                             frame.chapter, frame.save, valid ? "queued" : "wrong map or save"));
        if (!valid) return;
        if (events.size() >= 1024) throw std::runtime_error("Too many pending console events.");
        events.push_back({frame, std::move(command), spent});
    }

    void update() {
        auto current = engine.frame();
        {
            std::scoped_lock guard(mutex);
            if (current.save != frame.save) engine.clear_notification();
            if (map != engine.map || current.save != frame.save) {
                previous_state = 0;
                noclip_requested = false;
                environment_only = nullptr;
            }
            map = engine.map;
            frame = current;
        }
        std::unique_lock guard(runtime.mutex, std::try_to_lock);
        if (!guard) return;
        auto c = runtime.campaign.get();
        if (!c || !c->ready || runtime.stopped) {
            playing_ap = false;
            engine.set_tutorials_disabled(disable_tutorials());
            return;
        }
        playing_ap = current.chapter && selected(current.save);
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
            if (event.command == "noclip") {
                if (current.save == event.origin.save && current.chapter == event.origin.chapter &&
                    (!event.origin.player || !current.player || current.player == event.origin.player))
                    noclip_requested = !noclip_requested;
            } else if (event.command == "tda_exit") {
                exit = current.save == event.origin.save && current.chapter == event.origin.chapter &&
                    (c->progress.finishing.contains(current.chapter) || c->progress.finished.contains(current.chapter));
            } else {
                c->signal(event.origin, event.command, event.spent);
                auto check = runtime.catalog.checks.find({
                    event.command.starts_with("tda_check ") ? event.origin.chapter : 0, event.command});
                if (check != runtime.catalog.checks.end()) {
                    const Id id = check->second;
                    log_line(std::format("Check {}: {}.", id, c->progress.local.contains(id)
                        ? (c->progress.pending.contains(id) ? "pending" : "confirmed") : "rejected"));
                } else if (event.command.starts_with("tda_check ")) log_line("Unknown pickup for this chapter.");
            }
        }
        if (noclip_requested && current.playing && playing_ap) {
            noclip_requested = false;
            engine.toggle_noclip();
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
        if (linking && !c->progress.save.empty()) log_line("Linked campaign to " + current.save + ".");
        environment_only = current.player && selected(current.save) && current.chapter &&
            runtime.catalog.chapters.at(current.chapter).slayer && !c->owns("Shield Charge")
            ? reinterpret_cast<Ptr>(current.player) : nullptr;
        guard.unlock();
        if (exit) engine.exit_level();
    }
};

// the game's command table keeps the callbacks until process exit
Bridge* bridge;

void new_game(Ptr menu, Ptr entry, int difficulty, bool extra) {
    auto& b = *bridge;
    if (_ReturnAddress() != b.engine.new_game_return || !entry || *reinterpret_cast<int*>(entry + 0x158) != 1)
        return b.new_game(menu, entry, difficulty, extra);
    try {
        const auto save = b.engine.selected_save();
        Ptr selected = nullptr;
        std::string reason;
        {
            std::scoped_lock guard(b.runtime.mutex);
            auto c = b.runtime.campaign.get();
            if (b.runtime.stopped) reason = "Check maykr.log and reconnect to Archipelago.";
            else if (!c || !c->ready) reason = "Wait for Archipelago to connect before starting a campaign.";
            else if (save.empty()) reason = "Select an empty campaign slot before starting New Game.";
            else {
                selected = b.engine.launch_option(c->room.options.at("starting_chapters").front());
                if (!selected) reason = "Cannot find the starting chapter. Check the installed mod and catalog.";
                else if (!c->reserve(save, b.engine.occupied(menu))) {
                    selected = nullptr;
                    reason = save + " contains a save outside this room. Choose an empty slot.";
                }
            }
        }
        if (!selected) return b.engine.notify(reason);
        log_line("New Game reserved " + save + ".");
        b.engine.clear_notification();
        b.engine.set_tutorials_disabled(true);
        b.new_game(menu, selected, difficulty, extra);
    } catch (...) { b.runtime.fail("Cannot start the selected campaign."); }
}

void resume(Ptr menu, int type) {
    auto& b = *bridge;
    if (type != 1) return b.resume(menu, type);
    try {
        const auto save = b.engine.selected_save();
        const int chapter = b.engine.saved_chapter();
        {
            std::scoped_lock guard(b.runtime.mutex);
            auto c = b.runtime.campaign.get();
            if (b.runtime.stopped || !c || !c->ready)
                return b.engine.notify("Connect to Archipelago before continuing.");
            if (!c->selected(save)) {
                if (!c->reserved_save().empty())
                    return b.engine.notify("Choose Continue on " + c->reserved_save() + " for this room.");
                return b.engine.notify("Start a new game in an empty campaign slot.");
            }
            if (!c->accessible(chapter))
                return b.engine.notify("Select an unlocked chapter on the linked Archipelago save.");
        }
        b.engine.set_tutorials_disabled(true);
        b.resume(menu, type);
    } catch (...) { b.runtime.fail("Cannot continue the selected campaign."); }
}

void chapter_button(Ptr screen, Ptr save, Ptr entry, const char* map, const char* checkpoint, bool open, bool current) {
    auto& b = *bridge;
    if (entry && *reinterpret_cast<int*>(entry + 0x158) == 1) {
        bool finished = false;
        try { open = b.open(map, finished); }
        catch (...) { open = false; }
        current = open && current && !finished;
    }
    b.chapter_button(screen, save, entry, map, checkpoint, open, current);
}

Ptr lookup(Ptr data, const char* map, const char* checkpoint) {
    auto& b = *bridge;
    const auto caller = _ReturnAddress();
    if ((caller != b.engine.replay_return && caller != b.engine.replay_fallback) ||
        !data || *reinterpret_cast<int*>(data + 0x70) != 1)
        return b.lookup(data, map, checkpoint);
    // the replay command only reads the permission byte at +38
    struct Permission { unsigned char unused[0x38]{}; unsigned char allowed = 1; };
    static Permission permission;
    try {
        bool finished = false;
        if (!b.open(map, finished)) return nullptr;
        b.engine.set_tutorials_disabled(true);
        return reinterpret_cast<Ptr>(&permission);
    } catch (...) { return nullptr; }
}

void end_button(Ptr screen, Ptr entry, const char* map, const char* checkpoint, int type, bool active, bool next, bool locked) {
    auto& b = *bridge;
    if (type == 1) {
        try {
            const auto save = b.engine.selected_save();
            std::scoped_lock guard(b.runtime.mutex);
            auto c = b.selected(save);
            const int n = map ? b.runtime.catalog.chapter(map) : 0;
            locked = !c || !c->accessible(n);
            next = !locked && n == c->destination();
            active = next || (!locked && c->progress.finished.contains(n));
            if (next) *reinterpret_cast<int*>(screen + 0x288) = n - 1;
        } catch (...) { locked = true; active = next = false; }
    }
    b.end_button(screen, entry, map, checkpoint, type, active, next, locked);
}

bool map_change(Ptr command) {
    auto& b = *bridge;
    const auto map = *reinterpret_cast<const char**>(command + 0x148);
    if (map && (std::string_view(map).starts_with("game/sp/") || std::string_view(map).starts_with("maps/game/sp/"))) {
        bool finished = false;
        try {
            if (!b.open(map, finished)) {
                b.engine.notify("Chapter locked. Choose an unlocked chapter from the campaign menu.");
                return false;
            }
        } catch (...) { return false; }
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
        if (args->count == 1 && !_stricmp(args->values[0], "noclip")) {
            try { b.enqueue("noclip", nullptr, "console"); }
            catch (...) { b.runtime.fail("Cannot queue noclip."); }
            return;
        }
        if (args->count == 3 && !std::strcmp(args->values[0], "tda_recover")) return command(args, nullptr);
    }
    b.execute_args(system, args, source);
}

Ptr find_graph(Ptr decls) {
    return Game::compile_graph(decls) ? nullptr : bridge->find_graph(decls);
}

Ptr load_graph(Ptr decls) {
    return Game::compile_graph(decls) ? nullptr : bridge->load_graph(decls);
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
    if (!request || b.runtime.stopped) return b.purchase(request);
    std::string command;
    const Price* price = nullptr;
    Ptr actor = nullptr;
    int before = -1;
    try {
        command = b.engine.identify_purchase(request, actor);
        if (!command.empty()) {
            const auto id = b.runtime.catalog.checks.at({0, command});
            price = &b.runtime.catalog.prices.at(id);
            before = b.engine.wallet(actor, *price);
        }
    } catch (...) {
        b.runtime.fail("Cannot read the Shrine price.");
        return false;
    }
    if (price && before < price->amount) {
        log_line(std::format("Shrine refused {}. Balance {}, cost {}.", command, before, price->amount));
        return false;
    }
    const bool paid = b.purchase(request);
    if (!paid || !price) return paid;
    try {
        const int after = b.engine.wallet(actor, *price);
        log_line(std::format("Shrine {} -{}: {} -> {}.", price->stat, price->amount, before, after));
        if (after == before - price->amount) b.enqueue(std::move(command), nullptr, "shrine", before - after);
        else log_line("Shrine debit mismatch. Check withheld.");
    } catch (...) { b.runtime.fail("Cannot verify the Shrine payment."); }
    return paid;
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
    if (!b.playing_ap || b.runtime.stopped || !decl) return result;
    const char* path = *reinterpret_cast<const char**>(decl + 8);
    if (!path) return result;
    try {
        if (std::string_view(path) == "archipelago/item") {
            b.engine.item_text(result);
            return result;
        }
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
    if (!bridge->runtime.stopped && _ReturnAddress() == bridge->engine.overlay_return) {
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
            else b.update();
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
    hook("pickup", b.engine.pickup, pickup, b.pick_up);
    hook("reward", b.engine.reward_user, reward_user, b.reward_user);
    hook("purchase", b.engine.purchase, purchase, b.purchase);
    hook("chargeTarget", b.engine.charge_target, charge_target, b.charge_target);
    hook("canRevive", b.engine.can_revive, revive, b.can_revive);
    hook("overlay", b.engine.overlay, overlay, b.overlay);
    hook("newGame", b.engine.new_game, new_game, b.new_game);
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
    auto request = root / "connection.json";
    if (!fs::exists(request)) {
        log_line("No connection.json. No hooks installed.");
        return;
    }
    log_line("Reading connection.json.");
    const auto cfg = connection(request, true);
    log_line("Consumed connection.json.");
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
    log_line("Connecting to Archipelago.");
    bridge->runtime.run(cfg, root / "campaigns" / std::to_string(bridge->account));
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
