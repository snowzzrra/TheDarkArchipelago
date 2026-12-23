#include "maykr.h"
#include "wswrap.hpp"

#include <algorithm>
#include <ctime>
#include <iostream>
#include <stdexcept>

namespace {
using namespace maykr;
using wswrap::WS;

const Room room{"A", "Atlan", 0, 1, {
    {"world_version", "0.1.1"}, {"campaign", "campaign/main"}, {"chapter_order", "chapter_access"},
    {"chapters", {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}}, {"starting_chapters", {2}}, {"goal_chapter_as_item", false},
    {"split_shield_saw_capabilities", true}, {"add_secret_keys_to_pool", true}, {"max_life_sigils", 99},
    {"mastery_requirements", "original"}, {"trap_safety", true}, {"deaths_before_sending", 1},
    {"loadout", {51000001, 51000021, 51000031}}, {"death_link", false}, {"death_link_mode", "soft"}
}};
const Frame hebeth{"AUTOSAVE0", 2, true};
const std::vector<Receipt> start{{51000001, -2, 1}, {51000021, -2, 1}, {51000031, -2, 1}};
constexpr Id gold = 51000061, sigil = 51000052, khalim = 51000081;
constexpr auto pickup = "tda_check objective_pickup_gold_gold_medium_1";
constexpr auto chest = "tda_check s1_facility_v2_gold_target_melee_gold_large_melee_475136550";
constexpr auto wallet = "STAT_PLAYER_CURRENCY_GOLD";

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

void expect_rejection(auto action) {
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Unexpectedly accepted invalid campaign data.");
}

struct Profile {
    fs::path path = fs::current_path() / ("maykr-test-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Profile() { require(fs::create_directory(path), "Cannot create isolated profile."); }
    ~Profile() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

struct PowerLoss {};
struct Save final : Engine {
    Counts effects;
    std::vector<std::string> messages;
    int lives = 0;
    bool wait_for_credit = false;
    enum { normal, before, after } interrupt = normal;

    Result apply(const Action& action) override {
        if (interrupt == before) throw PowerLoss{};
        effects[action.key] += action.amount;
        if (action.kind == Action::sigil) ++lives;
        if (interrupt == after) throw PowerLoss{};
        if (wait_for_credit && action.kind == Action::currency) return Result::pending;
        return Result::applied;
    }
    int settled_balance(const Action& action) override {
        if (wait_for_credit && effects.contains(action.key)) return -1;
        return effects[action.key];
    }
    bool restore(const Action& action) override {
        if (!effects.contains(action.key)) apply(action);
        return true;
    }
    void notify(const std::string& text) override { messages.push_back(text); }
    bool death(bool) override { return false; }

    void play(Campaign& campaign, const Frame& frame = hebeth) {
        for (int i = 0; i < 30; ++i) {
            Clock::current += std::chrono::milliseconds(10);
            campaign.tick(frame, *this);
        }
    }
};

void bind_save(Campaign& campaign, const Frame& frame = hebeth) {
    require(campaign.reserve(frame.save, false), "Empty save slot was rejected.");
    Save game;
    campaign.tick({frame.save, frame.chapter, false}, game);
    require(campaign.progress.save == frame.save, "Save was not linked.");
}

using Step = std::function<void(Runtime&, WS&)>;
void session(const fs::path& catalog, const fs::path& profile, std::initializer_list<Step> steps) {
    Runtime runtime(catalog);
    runtime.log = [](const auto& text) { std::cout << text << '\n'; };
    auto next = steps.begin();
    std::exception_ptr failure;
    WS::step = [&](WS& socket) {
        try { (*next++)(runtime, socket); }
        catch (...) { failure = std::current_exception(); }
        if (failure || next == steps.end()) runtime.stopped = true;
    };
    runtime.run({"ws://test.invalid:38281", room.slot, ""}, profile);
    WS::step = {};
    if (failure) std::rethrow_exception(failure);
    require(next == steps.end(), "Session ended early.");
}

void login(Runtime& runtime, WS& socket, const std::set<Id>& checked = {}) {
    const int previous = socket.syncs;
    auto missing = runtime.catalog.locations(room.options);
    for (Id id : checked) missing.erase(id);
    Json player{{"team", room.team}, {"slot", room.player}, {"name", room.slot}, {"alias", room.slot}};
    Json sender{{"team", room.team}, {"slot", 2}, {"name", "Alice"}, {"alias", "Ana"}};
    Json slot{{"name", room.slot}, {"game", game}, {"type", 1}, {"group_members", Json::array()}};
    Json info{{"cmd", "RoomInfo"}, {"seed_name", room.seed}, {"time", 1.0}, {"games", {game}},
              {"version", {{"major", 0}, {"minor", 6}, {"build", 7}}}};
    Json connected{{"cmd", "Connected"}, {"team", room.team}, {"slot", room.player}, {"players", {player, sender}},
                   {"slot_info", {{std::to_string(room.player), slot}}}, {"slot_data", room.options},
                   {"missing_locations", missing}, {"checked_locations", checked}};
    socket.receive(Json::array({info, connected}).dump());
    require(runtime.campaign && !runtime.campaign->ready && socket.syncs == previous + 1, "Expected initial Sync.");
}

void receive(WS& socket, const std::vector<Receipt>& items, int index = 0) {
    Json packet{{"cmd", "ReceivedItems"}, {"index", index}, {"items", items}};
    socket.receive(Json::array({packet}).dump());
}

void checks(const fs::path& catalog, const fs::path& profile) {
    session(catalog, profile, {
        [&](Runtime& r, WS& socket) {
            login(r, socket);
            receive(socket, start);
            bind_save(*r.campaign);
            r.campaign->signal(hebeth, chest);
            r.campaign->signal(hebeth, chest);
        },
        [&](Runtime& r, WS& socket) {
            require(socket.checks == std::vector<Id>{51101001}, "Repeated chest check.");
            socket.disconnect();
            r.campaign->signal(hebeth, pickup);
            r.campaign->signal(hebeth, pickup);
            socket.connect();
            login(r, socket);
            socket.disconnect();
            require(r.campaign->ready, "Interrupted Sync disabled offline play.");
        }
    });
    session(catalog, profile, {
        [](Runtime& r, WS& socket) { login(r, socket, {51101001}); },
        [](Runtime&, WS& socket) {
            require(socket.checks.empty(), "Sent checks before history verification.");
            receive(socket, start);
        },
        [](Runtime& r, WS& socket) {
            r.campaign->signal(hebeth, pickup);
            require(socket.checks == std::vector<Id>{51101002}, "Incorrect offline replay.");
        },
        [](Runtime&, WS& socket) {
            socket.receive(R"([{"cmd":"RoomUpdate","checked_locations":[51101002]}])");
        },
        [](Runtime& r, WS& socket) {
            require(socket.checks.size() == 1 && r.campaign->progress.pending.empty(), "Check was not reconciled.");
        }
    });
}

void equipment(const fs::path& path, const fs::path& profile) {
    Catalog catalog(path);
    const std::string key = "tda_check sandbox_game_pickup_secret_door_key_1_1370916971";
    const Frame village{"AUTOSAVE0", 1, true};
    for (bool split : {false, true}) for (bool keys : {false, true}) {
        auto slot = room;
        slot.seed = std::to_string(split) + std::to_string(keys);
        slot.options["starting_chapters"] = {1};
        slot.options["split_shield_saw_capabilities"] = split;
        slot.options["add_secret_keys_to_pool"] = keys;
        Campaign campaign(catalog, slot, profile);
        auto history = start;
        if (!split) {
            expect_rejection([&] { campaign.reconcile(0, history, {}); });
            history.insert(history.end(), {{51000033, -2, 1}, {51000035, -2, 1}, {51000032, -2, 1}});
        }
        history.push_back({51000036, 101, 2});
        campaign.reconcile(0, history, {});
        bind_save(campaign, village);
        Save save;
        save.play(campaign, village);
        for (auto name : {"Shield Block", "Shield Parry", "Shield Throw Damage", "Shield Saw"})
            require(campaign.owns(name) == !split, "Shield capability did not respect the starting equipment.");
        if (split) {
            campaign.reconcile(history.size(), {{51000035, 102, 2}}, {});
            save.play(campaign, village);
            require(campaign.owns("Shield Saw") && !campaign.owns("Shield Block"), "Incorrect shield prerequisite.");
        }
        campaign.signal(village, key);
        require(campaign.locations.contains(51100006) == keys && campaign.progress.pending.contains(51100006) == keys,
                "Secret Key check does not match the room.");
        if (keys) {
            require(!save.effects.contains("map_objects/keycard/secret"), "Key check granted a local key.");
            campaign.reconcile(campaign.progress.history.size(), {{51000053, 103, 2}}, {});
            save.play(campaign, village);
            require(save.effects["map_objects/keycard/secret"] == 1, "Missing Secret Key delivery.");
        }
    }
}

void delivery(const fs::path& path, const fs::path& profile) {
    auto history = start;
    history.insert(history.end(), {{gold, 101, 2}, {sigil, 102, 2}, {khalim, -1, 0}});
    Save save;
    session(path, profile, {
        [&](Runtime& r, WS& socket) {
            login(r, socket);
            receive(socket, history);
            bind_save(*r.campaign);
            const auto& first = r.campaign->notices.front();
            require(first.kind == Notice::received && first.title == "500 Gold" && first.detail == "From Ana",
                    "Expected the room receipt and sender before the inventory update.");
            save.wait_for_credit = true;
            save.play(*r.campaign);
            require(save.effects[wallet] == 500 && save.lives == 1, "Pending credit blocked another reward.");
            save.wait_for_credit = false;
            save.play(*r.campaign);
            require(save.lives == 1 && save.effects[wallet] == 500, "Missing item delivery.");
            require(save.messages == std::vector<std::string>{"500 Gold"}, "Expected one item receipt.");
            require(r.campaign->accessible(1), "Access item did not open Khalim.");
            --save.lives;
            receive(socket, {{gold, 104, 2}}, 7);
            require(!r.campaign->ready && socket.syncs == 2, "History gap did not request Sync.");
            save.play(*r.campaign);
            require(save.effects[wallet] == 500, "Applied an item across a gap.");
        },
        [&](Runtime& r, WS& socket) {
            history.insert(history.end(), {{gold, 103, 2}, {gold, 104, 2}});
            const auto queued = r.campaign->notices.size();
            receive(socket, history);
            receive(socket, {{gold, 104, 2}}, 7);
            save.play(*r.campaign);
            require(r.campaign->notices.size() == queued + 2, "Sync repeated or lost a delivery notice.");
            require(save.effects[wallet] == 1500 && !save.lives, "Replay lost a copy or restored a spent Sigil.");
            history.push_back({51000111, 51101101, 1});
            receive(socket, history);
            save.play(*r.campaign);
            const auto& upgrade = r.catalog.items.at(51000111);
            const auto& notice = r.campaign->notices.back();
            require(notice.kind == Notice::received && notice.title == upgrade.name &&
                    notice.detail.empty() && !r.campaign->owns(upgrade.name),
                    "An upgrade needs one receipt even before its base item is available.");
            const auto before = r.campaign->notices.size();
            history.push_back({51000004, 107, 2});
            receive(socket, history);
            save.play(*r.campaign);
            require(r.campaign->owns(upgrade.name) && r.campaign->notices.size() == before &&
                    r.campaign->notices.back().title == "Impaler",
                    "The weapon notice must include the stored upgrade without repeating its receipt.");
            for (Id ammo = 51000301; ammo <= 51000306; ++ammo)
                history.insert(history.end(), {{ammo, ammo * 2, 2}, {ammo, ammo * 2 + 1, 2}});
            receive(socket, history);
            for (int i = 0; i < 8; ++i) r.campaign->tick(hebeth, save);
        }
    });
    Catalog catalog(path);
    Campaign resumed(catalog, room, profile);
    resumed.reconcile(0, history, {});
    save.play(resumed);
    for (int tier : {1, 2})
        for (const char* ammo : {"shells", "spikes", "cells", "skulls", "rockets", "souls"})
            require(save.effects["perk/slayer/essence/ammo_" + std::string(ammo) + "_capacity_" + std::to_string(tier)] == 1,
                    "Lost an ammo upgrade across restart.");
    require(resumed.progress.next == history.size(), "Delivery index did not survive restart.");
    const auto checkpoint = save.effects;
    save.effects.erase("perk/slayer/essence/ammo_shells_capacity_2");
    resumed.died();
    resumed.reconcile(0, history, {});
    save.play(resumed);
    require(save.effects == checkpoint && !save.lives, "Restart repeated an effect.");
    history.insert(history.end(), {{51000201, 112, 2}, {51000213, 108, 2}, {51000215, 109, 2},
                                  {51000217, 110, 2}, {51000212, 111, 2}});
    resumed.reconcile(0, history, {});
    save.play(resumed, {hebeth.save, 3, true});
    require(save.effects == checkpoint, "Extra rewards fired during Atlan control.");
    auto arena = hebeth;
    arena.combat = arena.safe_combat = true;
    save.play(resumed, arena);
    require(save.effects["health"] == 25 && save.effects["statuseffect/berserk_haste"] == 1 &&
            save.effects["ai/fodder/imp"] == 1 && save.effects["ammo/slayer/pool/shells"] < 0 &&
            save.effects[wallet] == 1510, "Missing supply, trap or power-up.");
    save.effects.clear();
    resumed.died();
    resumed.reconcile(0, history, {});
    save.play(resumed, arena);
    require(!save.effects.contains("health") && !save.effects.contains("statuseffect/berserk_haste") &&
            !save.effects.contains("ai/fodder/imp") && !save.effects.contains("ammo/slayer/pool/shells") &&
            !save.effects.contains(wallet), "Checkpoint restored a one-shot reward.");
    history.back().item = sigil;
    expect_rejection([&] { resumed.reconcile(0, history, {}); });
}

void isolation(const fs::path& path, const fs::path& profile) {
    const auto file = profile / "connection.json";
    expect_rejection([&] { connection(file); });
    Json request{{"server", "wss://test.invalid:38281"}, {"slot", room.slot}, {"password", ""}, {"expires_at", 1}};
    store(file, request);
    expect_rejection([&] { connection(file); });
    request.erase("expires_at");
    store(file, request);
    require(connection(file).slot == room.slot && fs::exists(file), "Lost the simulator configuration.");

    Catalog catalog(path);
    {
        Campaign a(catalog, room, profile);
        a.reconcile(0, start, {});
        bind_save(a);
        a.signal(hebeth, pickup);
        expect_rejection([&] { Campaign concurrent(catalog, room, profile); });
    }
    auto other = room;
    other.seed = "B";
    auto teammate = room;
    teammate.player = 2;
    teammate.slot = "Hebeth";
    for (const auto& id : {other, teammate}) {
        Campaign b(catalog, id, profile);
        require(b.progress.local.empty() && b.progress.history.empty(), "Inherited another slot's progress.");
        require(!b.reserve(hebeth.save, true), "Accepted another room's native save.");
    }
    auto changed = room;
    changed.slot = "Unexpected";
    expect_rejection([&] { Campaign invalid(catalog, changed, profile); });
    session(path, profile, {
        [](Runtime& r, WS& socket) {
            login(r, socket);
            socket.disconnect();
            socket.connect();
            socket.receive(R"([{"cmd":"RoomInfo","seed_name":"B","time":1,"version":{"minor":6,"build":7}}])");
            require(r.stopped && socket.checks.empty(), "Accepted a room change during authentication.");
        }
    });
    auto history = start;
    history.push_back({khalim, 101, 2});
    {
        Campaign resumed(catalog, room, profile);
        Save save;
        save.play(resumed);
        require(save.effects.empty(), "Delivered before authentication.");
        resumed.reconcile(0, history, {});
        require(resumed.selected(hebeth.save) && resumed.accessible(2) && resumed.accessible(1) &&
                !resumed.accessible(3), "Chapter Select did not match the synced room before loading the save.");
        const Frame vanilla{"AUTOSAVE9", 2, true};
        require(!resumed.reserve(vanilla.save, true), "Accepted a vanilla save.");
        save.play(resumed, vanilla);
        resumed.signal(vanilla, "tda_finish");
        require(save.effects.empty() && resumed.progress.finishing.empty(), "Applied AP progress to an unrelated save.");
        save.play(resumed);
        require(!save.effects.empty(), "Original save did not resume.");
    }
    {
        Campaign replacement(catalog, other, profile);
        require(replacement.reserve(hebeth.save, false), "New room could not start its own save.");
    }
    {
        Campaign replacement(catalog, other, profile);
        replacement.reconcile(0, start, {});
        Save save;
        save.play(replacement);
        require(replacement.progress.save == hebeth.save && replacement.progress.local.empty(),
                "New room did not resume its own campaign after an interrupted launch.");
    }
    Campaign original(catalog, room, profile);
    original.reconcile(0, history, {});
    require(original.reserve(hebeth.save, true) && original.progress.save == hebeth.save &&
            original.progress.next == history.size(), "Original room lost its save or delivery history.");
    require(original.progress.pending == std::set<Id>{51101002}, "Lost the original room's queue.");
}

void purchases(const fs::path& path, const fs::path& profile) {
    Catalog catalog(path);
    const auto& first = catalog.items.at(51000101).actions.front().key;
    const auto& second = catalog.items.at(51000102).actions.front().key;
    auto history = start;
    history.insert(history.end(), {{gold, 101, 2}, {51000102, 102, 2}});
    Save save;
    {
        Campaign campaign(catalog, room, profile);
        campaign.reconcile(0, history, {51102001});
        bind_save(campaign);
        save.play(campaign);
        require(save.effects[wallet] == 500 && save.effects[second] == 1 && campaign.progress.local.empty(),
                "An AP upgrade or server check counted as a purchase.");
        campaign.signal(hebeth, "tda_buy quest_unlockable_weapon_combat_shotgun perks_t1");
        require(!campaign.begin_purchase(hebeth, 51102001, 25), "Insufficient balance accepted.");
        require(campaign.progress.local.empty(), "An unpaid tier counted as a purchase.");
        require(campaign.begin_purchase(hebeth, 51102001, save.effects[wallet]), "Shrine payment refused.");
        save.effects[wallet] -= 50;
        campaign.end_purchase(true, save.effects[wallet]);
        save.play(campaign);
        require(campaign.progress.local.contains(51102001) && campaign.progress.pending.empty(),
                "A server check suppressed or repeated a local purchase.");
        require(!save.effects[first] && save.effects[wallet] == 450, "Payment granted the upgrade or changed twice.");
        require(campaign.begin_purchase(hebeth, 51102002, save.effects[wallet]), "Shrine payment refused.");
        save.effects[wallet] -= 125;
        campaign.end_purchase(true, save.effects[wallet]);
    }
    Campaign resumed(catalog, room, profile);
    require(resumed.progress.local == std::set<Id>{51102001, 51102002}, "Lost paid levels after checkpoint.");
    history.push_back({51000101, 103, 2});
    resumed.reconcile(0, history, {51102001});
    require(!resumed.begin_purchase(hebeth, 51102002, save.effects[wallet]), "Repeated a paid purchase.");
    save.play(resumed);
    require(resumed.progress.pending == std::set<Id>{51102002}, "Incorrect purchase queue after checkpoint.");
    require(save.effects[wallet] == 325 && save.effects[first] == 1 && save.effects[second] == 1,
            "Restoring the checkpoint refunded a purchase or duplicated a perk.");
}

void recovery(const fs::path& path, const fs::path& profile) {
    Catalog catalog(path);
    const auto rollback = profile / "server";
    Save game;
    auto receipts = start;
    receipts.push_back({gold, 51101002, room.player});
    {
        Campaign campaign(catalog, room, rollback);
        campaign.reconcile(0, start, {});
        bind_save(campaign);
        campaign.signal(hebeth, pickup);
        campaign.reconcile(0, receipts, {51101002});
        expect_rejection([&] { campaign.reconcile(0, start, {51101002}); });
    }
    session(path, rollback, {
        [&](Runtime& r, WS& socket) {
            login(r, socket);
            receive(socket, start);
        },
        [&](Runtime& r, WS& socket) {
            require(socket.checks == std::vector<Id>{51101002}, "Missing check after a server rollback.");
            game.play(*r.campaign);
            require(!game.effects[wallet], "Credited an unconfirmed receipt.");
            socket.receive(R"([{"cmd":"RoomUpdate","checked_locations":[51101002]}])");
            receive(socket, receipts);
            receive(socket, receipts);
            game.play(*r.campaign);
            require(game.effects[wallet] == 500 && r.campaign->progress.pending.empty(),
                    "Reconnecting must deliver the recovered reward once.");
            r.campaign->signal(hebeth, chest);
            receipts.push_back({sigil, 51101001, room.player});
            socket.receive(R"([{"cmd":"RoomUpdate","checked_locations":[51101001]}])");
            receive(socket, receipts);
            game.play(*r.campaign);
            require(game.lives == 1, "Missing Life Sigil before rollback.");
            --game.lives;
        }
    });
    session(path, rollback, {
        [&](Runtime& r, WS& socket) {
            login(r, socket);
            receive(socket, start);
            require(r.campaign->ready && r.campaign->selected(hebeth.save), "Rollback locked the linked save.");
        },
        [&](Runtime&, WS& socket) {
            require(socket.checks == std::vector<Id>{51101002}, "Expected the first missing receipt on its own.");
            receive(socket, {receipts[3]}, 3);
            socket.receive(R"([{"cmd":"RoomUpdate","checked_locations":[51101002]}])");
        },
        [&](Runtime& r, WS& socket) {
            require(socket.checks == std::vector<Id>{51101002, 51101001}, "Replayed checks out of order.");
            socket.receive(R"([{"cmd":"RoomUpdate","checked_locations":[51101001]}])");
            receive(socket, {receipts[4]}, 4);
            receive(socket, receipts);
            require(r.campaign->notices.empty(), "Replay repeated an item notice.");
            game.play(*r.campaign);
            require(game.effects[wallet] == 500 && !game.lives && r.campaign->progress.pending.empty(),
                    "Replay repeated a credit or spent Sigil.");
        }
    });
    for (auto when : {Save::before, Save::after}) {
        const bool applied = when == Save::after;
        const auto account = profile / (applied ? "after" : "before");
        Save save;
        auto history = start;
        {
            Campaign campaign(catalog, room, account);
            campaign.reconcile(0, history, {});
            bind_save(campaign);
            save.play(campaign);
            history.push_back({gold, 101, 2});
            campaign.reconcile(0, history, {});
            save.interrupt = when;
            try {
                save.play(campaign);
                throw std::runtime_error("The delivery was not interrupted.");
            } catch (PowerLoss&) {}
        }
        save.interrupt = Save::normal;
        {
            Campaign resumed(catalog, room, account);
            resumed.reconcile(0, history, {});
            const auto& melee = catalog.items.at(start[1].item).actions;
            for (const auto& action : melee) save.effects.erase(action.key);
            save.play(resumed, {"AUTOSAVE1", 2, true});
            save.play(resumed, {hebeth.save, 2, false});
            require(!save.effects.contains(melee.front().key), "Restored equipment outside active gameplay.");
            resumed.tick(hebeth, save);
            for (const auto& action : melee)
                require(save.effects[action.key] == 1, "Pending credit prevented checkpoint equipment recovery.");
            require(save.effects[wallet] == (applied ? 500 : 0),
                    "Replayed an uncertain delivery before confirmation.");
            history.push_back({sigil, 102, 2});
            resumed.reconcile(0, history, {});
            save.play(resumed);
            require(save.lives == 1 && resumed.progress.uncertain.empty() && save.effects[wallet] == 500,
                    "Automatic recovery did not credit exactly one pack.");
        }
        Campaign confirmed(catalog, room, account);
        confirmed.reconcile(0, history, {});
        save.play(confirmed);
        require(save.lives == 1, "Repeated an independent delivery after credit recovery.");
        require(confirmed.progress.next == history.size() && save.effects[wallet] == 500,
                "Recovery decision did not survive restart.");
    }
    {
        auto history = start;
        history.push_back({gold, 101, 2});
        Save paid;
        paid.wait_for_credit = true;
        {
            Campaign c(catalog, room, profile / "spent");
            c.reconcile(0, history, {});
            bind_save(c);
            paid.play(c);
            require(c.begin_purchase(hebeth, 51102001, paid.effects[wallet]), "Shrine payment refused.");
            paid.effects[wallet] -= 50;
            c.end_purchase(true, paid.effects[wallet]);
        }
        Campaign resumed(catalog, room, profile / "spent");
        resumed.reconcile(0, history, {51102001});
        paid.wait_for_credit = false;
        paid.play(resumed);
        require(paid.effects[wallet] == 450 && resumed.progress.next == history.size(),
                "Interrupted credit refunded a Shrine purchase.");
    }
    auto rewards = start;
    rewards.insert(rewards.end(), {{gold, 101, 2}, {51000064, 102, 2}, {gold, 103, 2}, {sigil, 104, 2}});
    const auto account = profile / "wallets";
    Save save;
    for (size_t index : {3, 4}) {
        Campaign c(catalog, room, account);
        if (index == 3) {
            c.reconcile(0, start, {});
            bind_save(c);
            save.play(c);
        }
        c.reconcile(0, rewards, {});
        save.wait_for_credit = index == 4;
        save.interrupt = Save::after;
        try {
            c.tick(hebeth, save);
            throw std::runtime_error("Expected an interrupted wallet credit.");
        } catch (PowerLoss&) {}
        save.interrupt = Save::normal;
    }
    Campaign c(catalog, room, account);
    c.reconcile(0, rewards, {});
    save.play(c);
    const auto rubies = catalog.items.at(51000064).actions.front().key;
    require(c.progress.uncertain == std::set<size_t>{3, 4} && save.effects[wallet] == 500 &&
            save.effects[rubies] == 5 && save.lives == 1, "Lost recovery state for separate wallets.");
    save.wait_for_credit = false;
    save.play(c);
    require(save.effects[wallet] == 1000 && save.effects[rubies] == 5 && c.progress.next == rewards.size(),
            "Each recovery must release exactly its own wallet.");
}

void victory(const fs::path& path, const fs::path& profile) {
    auto history = start;
    history.push_back({khalim, 101, 2});
    history.push_back({51000083, 102, 2});
    for (int chapter = 4; chapter < 11; ++chapter) history.push_back({51001000 + chapter, 99 + chapter, 2});
    session(path, profile, {
        [&](Runtime& r, WS& socket) {
            login(r, socket);
            receive(socket, history);
            auto& c = *r.campaign;
            bind_save(c);
            Save save;
            save.play(c);
            c.signal(hebeth, "tda_finish");
            c.finish(2);
            for (int chapter : {1, 3, 4, 5, 6, 7, 8, 9, 10}) {
                require(!c.accessible(11), "Goal opened before completing the route.");
                c.signal({hebeth.save, chapter, true}, "tda_finish");
                c.finish(chapter);
            }
            require(c.accessible(11), "Goal stayed locked after completing the route.");
            c.finish(11);
            require(!c.goal(), "Quest without a local finish awarded victory.");
            socket.disconnect();
            c.signal({hebeth.save, 11, true}, "tda_finish");
            require(!c.goal(), "Finish without quest confirmation awarded victory.");
            c.finish(11);
            require(c.goal() && socket.goals == 0, "Offline victory was not recorded locally.");
        }
    });
    session(path, profile, {
        [](Runtime& r, WS& socket) {
            login(r, socket, {51105003, 51105004, 51105005, 51105006, 51105007, 51105008, 51105009, 51105010});
        },
        [&](Runtime&, WS& socket) {
            require(socket.goals == 0, "Sent victory before verifying the room.");
            receive(socket, history);
        },
        [](Runtime&, WS& socket) {
            require(socket.checks == std::vector<Id>{51105002}, "Expected Hebeth first.");
            socket.receive(R"([{"cmd":"RoomUpdate","checked_locations":[51105002]}])");
        },
        [](Runtime&, WS& socket) {
            require(socket.checks == std::vector<Id>{51105002, 51105001}, "Expected Khalim second.");
            socket.receive(R"([{"cmd":"RoomUpdate","checked_locations":[51105001]}])");
        },
        [](Runtime&, WS& socket) {
            require(socket.checks == std::vector<Id>{51105002, 51105001, 51105011} && socket.goals == 0,
                    "Hellbreaker must be checked before GOAL.");
            socket.receive(R"([{"cmd":"RoomUpdate","checked_locations":[51105011]}])");
        },
        [&](Runtime& r, WS& socket) {
            require(socket.goals == 1, "Expected one GOAL after restart.");
            socket.disconnect();
            socket.connect();
            login(r, socket, {51105001, 51105002, 51105003, 51105004, 51105005, 51105006, 51105007, 51105008, 51105009,
                              51105010, 51105011});
            receive(socket, history);
        },
        [](Runtime& r, WS& socket) {
            require(socket.goals == 2, "Expected one more GOAL after reconnect.");
            require(std::ranges::none_of(r.campaign->notices, [](const Notice& n) { return n.kind == Notice::victory; }),
                    "Reconnect repeated the victory banner.");
        }
    });
}
}

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    const std::map<std::string, void (*)(const fs::path&, const fs::path&)> scenarios{
        {"checks", checks}, {"delivery", delivery}, {"equipment", equipment}, {"isolation", isolation},
        {"purchases", purchases}, {"recovery", recovery}, {"victory", victory}
    };
    Profile profile;
    const auto account = profile.path / "account";
    fs::create_directory(account);
    scenarios.at(argv[1])(argv[2], account);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
