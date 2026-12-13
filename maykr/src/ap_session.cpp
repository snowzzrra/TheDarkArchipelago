#include "maykr.h"

#include <algorithm>
#include <cmath>
#include <fstream>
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

std::string notification(const APClient& ap, const NetworkItem& scout) {
    const auto name = (scout.flags & APClient::FLAG_TRAP) ? "Mystery Item" :
        ap.get_item_name(scout.item, ap.get_player_game(scout.player));
    if (scout.player == ap.get_player_number()) return "FOUND YOUR " + name;
    return "SENT " + name + " TO " + ap.get_player_alias(scout.player);
}
}

void Runtime::fail(const std::string& message) {
    stopped = true;
    log(message);
}

void Runtime::run(const Connection& config, const fs::path& account, const std::string& ca) {
    Cache cache(account.parent_path() / "cache");
    std::random_device rand;
    const auto uuid = std::to_string(rand()) + "-" + std::to_string(rand());
    APClient ap(uuid, game, config.server, ca, &cache);
    bool connected = false, syncing = false, synced = false, goal_sent = false;
    bool subscribe = false, dirty = false;
    std::map<Id, NetworkItem> placements;
    std::set<Id> sent;
    std::map<std::string, double> deaths;
    Clock::time_point retry{};
    auto guarded = [this](auto fn) {
        return [this, fn](const auto& arg) {
            if (stopped) return;
            try { fn(arg); }
            catch (const Json::exception&) { fail("Invalid campaign or server data."); }
            catch (const std::exception& e) { fail(e.what()); }
        };
    };
    ap.set_receive_own_locations(true);
    ap.set_socket_error_handler([&](const std::string&) { log("Connection failed. Retrying the same transport."); });
    auto disconnected = [&] {
        connected = syncing = synced = goal_sent = subscribe = false;
        sent.clear();
        placements.clear();
        std::scoped_lock guard(mutex);
        if (campaign) {
            campaign->incoming = {};
            campaign->outgoing = false;
        }
        log("Disconnected. Checks will be saved locally.");
    };
    ap.set_socket_disconnected_handler(disconnected);
    ap.set_room_info_handler([&] {
        if (stopped) return;
        if (ap.get_seed().empty() || (campaign && campaign->room.seed != ap.get_seed())) {
            fail("Room seed changed. Relaunch the client.");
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
        if (ap.get_game() != game || id.team < 0 || id.player <= 0 ||
            !std::ranges::any_of(ap.get_players(), [&](const auto& player) {
                return player.team == id.team && player.slot == id.player && player.name == id.slot;
            })) return fail("Unexpected game, team or slot.");
        auto locations = ap.get_missing_locations();
        locations.merge(ap.get_checked_locations());
        {
            std::scoped_lock guard(mutex);
            if (campaign && campaign->room != id) return fail("Room identity changed. Relaunch the client.");
            if (catalog.locations(options) != locations) return fail("Room and catalog locations do not match.");
            if (!campaign) campaign = std::make_unique<Campaign>(catalog, id, account);
            campaign->ready = false;
            campaign->incoming = {};
            campaign->outgoing = false;
        }
        connected = syncing = true;
        synced = false;
        log("Slot connected. Syncing campaign history.");
        ap.Sync();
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
            gap = (!synced && index != 0) || size_t(index) > campaign->progress.history.size();
            if (gap) campaign->ready = false;
            else campaign->reconcile(index, items, ap.get_checked_locations());
        }
        if (gap) {
            synced = false;
            if (!syncing) ap.Sync();
            syncing = true;
            return;
        }
        if (!synced) {
            std::list<Id> ids(campaign->locations.begin(), campaign->locations.end());
            ap.LocationScouts(ids, 0);
            ap.StatusUpdate(APClient::ClientStatus::PLAYING);
            log("Connected. Campaign history verified.");
        }
        synced = true;
        syncing = false;
    }));
    ap.set_location_checked_handler(guarded([&](const auto&) {
        if (!synced) return;
        std::scoped_lock guard(mutex);
        campaign->acknowledge(ap.get_checked_locations());
    }));
    ap.set_location_info_handler(guarded([&](const std::list<NetworkItem>& scouts) {
        if (!connected) return;
        for (const auto& scout : scouts)
            if (campaign->locations.contains(scout.location)) placements[scout.location] = scout;
        dirty = true;
    }));
    ap.set_data_package_changed_handler([&](const Json&) { dirty = true; });
    ap.set_bounced_handler([&](const Json& packet) {
        if (!synced || !subscribe || !packet.contains("tags") || !packet.at("tags").is_array()) return;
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
        if (campaign->link) campaign->incoming = Clock::now() + 5s;
    });

    auto update = [&] {
        ap.poll();
        if (synced && !stopped && ap.get_state() == APClient::State::SLOT_CONNECTED) {
            const auto now = Clock::now();
            std::list<Id> pending;
            bool goal, link, died;
            {
                std::scoped_lock guard(mutex);
                auto& state = *campaign;
                if (dirty && ap.is_data_package_valid()) {
                    for (const auto& [id, scout] : placements) state.scouts[id] = notification(ap, scout);
                    dirty = false;
                }
                std::erase_if(state.waiting, [&](Id id) {
                    if (!state.scouts.contains(id)) return false;
                    state.messages.push_back(state.scouts.at(id));
                    return true;
                });
                if (now >= retry) {
                    retry = now + 10s;
                    sent.clear();
                }
                for (Id id : state.progress.pending) if (sent.insert(id).second) pending.push_back(id);
                goal = state.goal();
                link = state.link;
                died = std::exchange(state.outgoing, false);
            }
            if (!pending.empty()) ap.LocationChecks(pending);
            if (goal && !goal_sent) goal_sent = ap.StatusUpdate(APClient::ClientStatus::GOAL);
            if (died && subscribe)
                ap.Bounce({{"time", ap.get_server_time()}, {"source", config.slot}}, {}, {}, {"DeathLink"});
            if (subscribe != link) {
                std::list<std::string> tags{"AP"};
                if (link) tags.emplace_back("DeathLink");
                if (ap.ConnectUpdate(false, 0, true, tags)) subscribe = link;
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
