#include "maykr.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <format>
#include <list>
#include <random>
#include <thread>
#include <windows.h>
#include <apclient.hpp>

namespace maykr {
namespace {
using namespace std::chrono_literals;
using NetworkItem = APClient::NetworkItem;

class Cache final : public APDataPackageStore {
    fs::path root;
public:
    explicit Cache(fs::path directory) : root(std::move(directory)) {}
    bool load(const std::string& name, const std::string& checksum, Json& value) override {
        if (checksum.empty()) return false;
        try {
            std::ifstream input(root / component(name));
            if (!input) return false;
            value = Json::parse(input);
            return value.at("checksum") == checksum && value.at("item_name_to_id").is_object() &&
                   value.at("location_name_to_id").is_object();
        } catch (...) { return false; }
    }
    bool save(const std::string& name, const Json& value) override {
        try {
            fs::create_directories(root);
            store(root / component(name), value);
            return true;
        } catch (...) { return false; }
    }
};

std::string display_name(std::string text) {
    for (char& c : text)
        if (static_cast<unsigned char>(c) < 32 || std::strchr("%^<>{}[]$", c)) c = ' ';
    return text;
}

std::string item_name(const APClient& ap, const Catalog& catalog, const NetworkItem& scout) {
    if (scout.flags & APClient::FLAG_TRAP) return "Mystery Item";
    const auto& source = ap.get_player_game(scout.player);
    if (source == game && catalog.items.contains(scout.item)) return catalog.items.at(scout.item).name;
    return display_name(ap.get_item_name(scout.item, source));
}

std::optional<int> death_interval(const Room& room) {
    const auto root = local_folder();
    auto path = root / "deathlink" / component(room.seed) /
        (std::to_string(room.team) + "-" + std::to_string(room.player) + ".json");
    std::error_code error;
    if (!fs::exists(path, error) && !error) return room.options.at("deaths_before_sending").get<int>();
    std::ifstream input(path);
    if (!input) return {};
    auto value = Json::parse(input, nullptr, false);
    if (value.is_number_integer() && value >= 1 && value <= 99) return value.get<int>();
    return {};
}
}

void Runtime::fail(const std::string& message) {
    stopped = true;
    log(message);
}

void Runtime::reject(const std::string& message) {
    conflict = true;
    fail(message);
}

bool Runtime::observe_scout(Id id) {
    std::scoped_lock guard(scout_mutex);
    if (!seen_scouts.insert(id).second) return false;
    scout_views.insert(id);
    return true;
}

void Runtime::run(const Connection& config, const fs::path& account, const std::string& ca) {
    Cache cache(account.parent_path() / "cache");
    std::random_device rand;
    const auto uuid = std::to_string(rand()) + "-" + std::to_string(rand());
    APClient ap(uuid, game, config.server, ca, &cache);
    bool synced = false, verified = false, goal_sent = false, subscribed = false;
    bool dirty = false, resuming = false;
    std::set<Id> offline_checks;
    size_t offline_items = 0, uploaded = 0;
    std::map<Id, NetworkItem> placements;
    std::string hints_key;
    std::optional<std::set<Id>> hinted;
    bool hints_pending = false;
    std::set<Id> sent;
    std::map<std::string, double> deaths;
    Clock::time_point retry{}, sync_deadline{}, next_settings{};
    auto guarded = [this](auto fn) {
        return [this, fn](const auto& arg) {
            if (stopped) return;
            try { fn(arg); }
            catch (const MissingHistory& e) { missing_history = true; reject(e.what()); }
            catch (const CampaignConflict& e) { reject(e.what()); }
            catch (const Json::exception&) { fail("Invalid campaign or server data."); }
            catch (const std::exception& e) { fail(e.what()); }
        };
    };
    ap.set_receive_own_locations(true);
    ap.set_socket_error_handler([&](const std::string&) { log("Connection failed. Retrying the same transport."); });
    auto disconnected = [&] {
        connected = false;
        synced = goal_sent = subscribed = false;
        sent.clear();
        placements.clear();
        std::scoped_lock guard(mutex);
        if (campaign) {
            campaign->ready = verified;
            campaign->online = campaign->death_armed = false;
            campaign->outgoing = 0;
        }
        if (playtest) {
            playtest->cancel();
            playtest->requests.clear();
        }
        log("Disconnected. Checks will be saved locally.");
    };
    ap.set_socket_disconnected_handler(disconnected);
    ap.set_room_info_handler([&] {
        if (stopped) return;
        if (ap.get_seed().empty() || (!config.seed.empty() && config.seed != ap.get_seed()) ||
            (campaign && campaign->room.seed != ap.get_seed())) {
            reject("Room seed changed. Relaunch the client.");
            return;
        }
        log("Room info received. Authenticating slot.");
        ap.ConnectSlot(config.slot, config.password, 0b111, {"AP"}, {0, 6, 7});
    });
    ap.set_slot_refused_handler([&](const std::list<std::string>&) {
        fail("Connection refused. Check the game, slot and password.");
    });
    ap.set_slot_connected_handler(guarded([&](const Json& options) {
        Room id{ap.get_seed(), config.slot, ap.get_team_number(), ap.get_player_number(), options};
        const auto version = options.at("world_version").get<std::string>();
        if (version != catalog.content_version)
            return reject("This room requires The Dark Archipelago " + version + ". Install the " + version + " ZIP.");
        const bool testing = MAYKR_PLAYTEST && config.playtest_token.size() == 64 && config.server.starts_with("ws://127.0.0.1:") &&
            config.seed == id.seed && id.seed.starts_with("tda-") && id.team == 0 && id.player == 1 &&
            options.contains("tda_playtest") && options.at("tda_playtest").is_object() &&
            options.at("tda_playtest").value("token", "") == config.playtest_token;
        if (testing) id.options.erase("tda_playtest");
        else if (!config.playtest_token.empty() || options.contains("tda_playtest"))
            return reject("This build or client cannot join a playtest room.");
        if (!config.seed.empty() && (config.team != id.team || config.player != id.player))
            return reject("The game and local client connected to different slots.");
        if (ap.get_game() != game || id.team < 0 || id.player <= 0 ||
            !std::ranges::any_of(ap.get_players(), [&](const auto& player) {
                return player.team == id.team && player.slot == id.player && player.name == id.slot;
            })) return reject("Unexpected game, team or slot.");
        auto locations = ap.get_missing_locations();
        locations.merge(ap.get_checked_locations());
        {
            std::scoped_lock guard(mutex);
            if (campaign && campaign->room != id) return reject("Room identity changed. Relaunch the client.");
            if (catalog.locations(id.options) != locations) return reject("Room and catalog locations do not match.");
            if (testing && !playtest) playtest.emplace(catalog, options.at("tda_playtest").at("maps"));
            if (!campaign) campaign = std::make_unique<Campaign>(catalog, id, account);
            campaign->submit = submit;
            campaign->log = log;
            resuming = !campaign->progress.history.empty();
            offline_checks = campaign->progress.pending;
            for (auto id : ap.get_checked_locations()) offline_checks.erase(id);
            campaign->online = campaign->ready = false;
            campaign->outgoing = 0;
        }
        connected = true;
        synced = false;
        hinted.reset();
        next_settings = {};
        hints_key = "_read_hints_" + std::to_string(id.team) + "_" + std::to_string(id.player);
        log("Slot connected. Syncing campaign history.");
        ap.Sync();
        ap.Get({hints_key});
        sync_deadline = Clock::now() + 10s;
    }));
    ap.set_retrieved_handler(guarded([&](const std::map<std::string, Json>& keys) {
        if (!connected || hinted || !keys.contains(hints_key)) return;
        hinted.emplace();
        hints_pending = true;
        for (const auto& hint : keys.at(hints_key))
            if (hint.at("finding_player") == campaign->room.player)
                hinted->insert(hint.at("location").get<Id>());
    }));
    ap.set_items_received_handler(guarded([&](const std::list<NetworkItem>& batch) {
        if (!connected) return;
        const int index = batch.empty() ? 0 : batch.front().index;
        if (index < 0) return fail("Negative item index.");
        std::vector<Receipt> items;
        for (const auto& i : batch) items.push_back({i.item, i.location, i.player, i.flags});
        bool gap;
        {
            std::scoped_lock guard(mutex);
            gap = (!synced && index != 0) || size_t(index) > campaign->server_items();
            if (gap) campaign->online = campaign->ready = false;
            else {
                const auto& history = campaign->progress.history;
                const auto first = history.size();
                campaign->reconcile(index, items, ap.get_checked_locations());
                if (!verified && select_save) select_save(*campaign);
                if (!synced && !campaign->synced())
                    log("Server restored " + std::to_string(campaign->server_items()) + " of " +
                        std::to_string(history.size()) + " campaign items. Keeping local deliveries.");
                for (size_t i = first; i < history.size(); ++i) {
                    const auto& receipt = history[i];
                    if (receipt.location == -2) continue;
                    if (resuming) {
                        ++offline_items;
                        continue;
                    }
                    std::string detail;
                    if (receipt.player > 0 && receipt.player != campaign->room.player)
                        detail = "From " + display_name(ap.get_player_alias(receipt.player));
                    campaign->received(i, std::move(detail));
                }
                resuming = false;
            }
        }
        if (gap) {
            if (synced) {
                ap.Sync();
                sync_deadline = Clock::now() + 10s;
            }
            synced = false;
            return;
        }
        if (!synced) {
            std::list<Id> ids(campaign->locations.begin(), campaign->locations.end());
            ap.LocationScouts(ids, 0);
            if (!goal_sent) ap.StatusUpdate(APClient::ClientStatus::PLAYING);
            log("Connected. Campaign history verified.");
        }
        verified = synced = true;
    }));
    ap.set_location_checked_handler(guarded([&](const auto&) {
        if (!synced) return;
        std::scoped_lock guard(mutex);
        const auto& checked = ap.get_checked_locations();
        for (Id id : campaign->progress.pending)
            if (checked.contains(id)) log("Server confirmed check " + std::to_string(id) + ".");
        campaign->acknowledge(checked);
    }));
    ap.set_location_info_handler(guarded([&](const std::list<NetworkItem>& scouts) {
        if (!connected) return;
        for (const auto& scout : scouts)
            if (campaign->locations.contains(scout.location)) placements[scout.location] = scout;
        dirty = true;
    }));
    ap.set_data_package_changed_handler([&](const Json&) { dirty = true; });
    ap.set_bounced_handler([&](const Json& packet) {
        if (!subscribed || stopped || !packet.contains("tags") || !packet.at("tags").is_array()) return;
        const auto& tags = packet.at("tags");
        if (std::find(tags.begin(), tags.end(), "DeathLink") == tags.end()) return;
        if (!packet.contains("data") || !packet.at("data").is_object()) return;
        const auto& data = packet.at("data");
        if (!data.contains("source") || !data.at("source").is_string() ||
            !data.contains("time") || !data.at("time").is_number()) return;
        const auto source = data.at("source").get<std::string>();
        const double time = data.at("time");
        if (source.empty() || source == config.slot || std::abs(time - ap.get_server_time()) > 30 ||
            deaths[source] >= time) return;
        deaths[source] = time;
        std::scoped_lock guard(mutex);
        if (!campaign->wants_death_link()) return;
        ++campaign->incoming;
        log("Received DeathLink from " + display_name(source) + (campaign->link ? "." : ". Waiting for Slayer control."));
    });

    auto record_views = guarded([&](const std::set<Id>& views) {
        std::scoped_lock guard(mutex);
        campaign->observe_scouts(views);
        hints_pending = true;
    });
    auto update = [&] {
        ap.poll();
        std::set<Id> views;
        {
            std::scoped_lock guard(scout_mutex);
            views.swap(scout_views);
        }
        if (!views.empty() && campaign) record_views(views);
        if (connected && (!synced || !hinted) && !stopped && Clock::now() >= sync_deadline) {
            if (!synced) ap.Sync();
            if (!hinted) ap.Get({hints_key});
            sync_deadline = Clock::now() + 10s;
        }
        if (synced && !stopped && ap.get_state() == APClient::State::SLOT_CONNECTED) {
            const auto now = Clock::now();
            std::optional<int> interval;
            const bool enabled = campaign->room.options.at("death_link").get<bool>();
            if (now >= next_settings && enabled) {
                next_settings = now + 1s;
                interval = death_interval(campaign->room);
            }
            std::list<Id> pending, hints;
            Json request;
            bool goal, link, died;
            int difficulty;
            {
                std::scoped_lock guard(mutex);
                auto& state = *campaign;
                if (interval) state.set_death_interval(*interval);
                state.online = true;
                if (!state.persisted()) return;
                if (playtest && !playtest->requests.empty()) {
                    request = std::move(playtest->requests.front());
                    playtest->requests.pop_front();
                    request["token"] = config.playtest_token;
                }
                if (hinted && hints_pending) {
                    for (Id id : state.observed_scouts)
                        if (!state.collected(id) && hinted->insert(id).second) hints.push_back(id);
                    hints_pending = false;
                }
                std::erase_if(offline_checks, [&](Id id) {
                    if (!state.reported.contains(id)) return false;
                    state.confirmed.erase(id);
                    ++uploaded;
                    return true;
                });
                if (offline_checks.empty() && (uploaded || offline_items)) {
                    auto detail = std::to_string(uploaded) + (uploaded == 1 ? " check sent" : " checks sent") +
                                  "   " + std::to_string(offline_items) + (offline_items == 1 ? " item received" : " items received");
                    state.notices.push_back({Notice::synced, "Archipelago", detail});
                    uploaded = offline_items = 0;
                }
                if (dirty && ap.is_data_package_valid()) {
                    auto labels = std::make_shared<Scouts>();
                    for (const auto& [id, scout] : placements) {
                        auto name = item_name(ap, catalog, scout);
                        auto player = display_name(ap.get_player_alias(scout.player));
                        labels->emplace(id, catalog.prices.contains(id) ? "AP sends " + name + " to " + player
                                                                       : name + " (" + player + ")");
                    }
                    scouts = labels;
                    log("Scouted " + std::to_string(labels->size()) + " locations.");
                    dirty = false;
                }
                if (!state.confirmed.empty() && ap.is_data_package_valid()) {
                    std::erase_if(state.confirmed, [&](Id id) {
                        auto match = placements.find(id);
                        if (match == placements.end()) return false;
                        const auto& scout = match->second;
                        if (scout.player > 0 && scout.player != state.room.player) {
                            auto name = item_name(ap, catalog, scout);
                            state.notices.push_back({Notice::sent, name, "To " + display_name(ap.get_player_alias(scout.player))});
                        }
                        return true;
                    });
                }
                if (now >= retry) {
                    retry = now + 10s;
                    sent.clear();
                }
                // MultiServer sorts batches by recipient and item
                for (Id id : state.check_order) {
                    if (!state.progress.pending.contains(id)) continue;
                    if (sent.insert(id).second) pending.push_back(id);
                    break;
                }
                goal = state.synced() && state.progress.pending.empty() && state.goal();
                link = state.wants_death_link();
                difficulty = state.death_difficulty;
                died = state.outgoing > 0;
            }
            if (MAYKR_PLAYTEST && !request.is_null() && !ap.Bounce(request, {}, {}, {"TDAPlaytest"}))
                log("Playtest request failed. Check the local server.");
            if (!hints.empty()) {
                ap.LocationScouts(hints, 2);
                for (Id id : hints) log("Requested hint for " + std::to_string(id) + ".");
            }
            if (!pending.empty()) {
                const bool sent_checks = ap.LocationChecks(pending);
                for (Id id : pending)
                    log(std::string(sent_checks ? "Sent check " : "Deferred check ") + std::to_string(id) + ".");
            }
            if (goal && !goal_sent) {
                goal_sent = ap.StatusUpdate(APClient::ClientStatus::GOAL);
                if (goal_sent) log("Sent GOAL to Archipelago.");
            }
            if (died && ap.Bounce({{"time", ap.get_server_time()}, {"source", config.slot}}, {}, {}, {"DeathLink"})) {
                std::scoped_lock guard(mutex);
                --campaign->outgoing;
                log("Sent DeathLink.");
            }
            if (subscribed != link) {
                std::list<std::string> tags{"AP"};
                if (link) tags.emplace_back("DeathLink");
                if (ap.ConnectUpdate(false, 0, true, tags)) {
                    subscribed = link;
                    log(std::format("DeathLink tag {} (slot option {}, difficulty {}).",
                                    link ? "enabled" : "disabled", enabled ? "on" : "off", difficulty));
                }
            }
        }
    };
    while (!stopped) {
        try { update(); }
        catch (const std::exception&) {
            disconnected();
            ap.reset();
        }
        std::this_thread::sleep_for(15ms);
    }
}
}
