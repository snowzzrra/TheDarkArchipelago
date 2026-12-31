#pragma once

#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace maykr {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Id = std::int64_t;
#ifdef MAYKR_TEST_CLOCK
struct Clock : std::chrono::steady_clock {
    static inline time_point current{};
    static time_point now() noexcept { return current; }
};
#else
using Clock = std::chrono::steady_clock;
#endif
inline constexpr char game[] = "DOOM: The Dark Ages";

struct Connection {
    std::string server, slot, password;
    std::string seed;
    int team = -1, player = 0;
    std::string playtest_token;
};
fs::path executable();
fs::path local_folder();
Connection connection(const fs::path& file);
Connection parse_connection(const Json& request);
std::optional<Connection> wait_for_client(const fs::path& root, const std::atomic_bool& stopped);
void store(const fs::path& file, const Json& value);
std::string component(std::string_view name);

struct Action {
    enum Kind { give, perk, activate, currency, block, sigil, unlock, supply, powerup, enemy, drain,
                debuff, surge, tempo, boost, adaptive_ammo } kind;
    std::string key;
    int amount = 1;
    int reserve = 0;
    int member = 0, formation_size = 1;
    size_t receipt = 0;
};
struct Item {
    std::string name, family;
    std::vector<Action> actions;
    std::vector<std::string> needs;
    int chapter = 0, tiers = 0;
    bool starter = false;
    bool trap = false;
    bool filler = false;
};
struct Price {
    std::string stat;
    int amount;
    std::string quest, step;
    Id upgrade;
    std::string unit, weapon_stat;
    Id previous = 0;
};
using Counts = std::map<std::string, int>;
struct Mission {
    Id location;
    std::string quest;
};
struct Chapter {
    int number;
    std::string map;
    Id access;
    bool slayer, shrine;
    std::string completion, checkpoint, name;
    std::set<Id> locations;
    std::string map_info;
    std::set<std::string, std::less<>> checkpoints;
    std::vector<Mission> missions;
    std::set<std::string> pickups;
    Id mission_complete = 0;
};
struct Catalog {
    explicit Catalog(const fs::path& file, const fs::path& manifest = {});
    int chapter(std::string map, std::string_view checkpoint = {}, int part = 0) const;
    std::set<Id> locations(const Json& slot) const;
    std::map<Id, Item> items;
    struct AmmoPool {
        Action refill;
        std::vector<std::pair<std::string, std::string>> weapons;
    };
    std::map<std::string, AmmoPool> ammo_pools;
    std::vector<Id> shield_capabilities;
    std::set<Id> secret_keys;
    std::set<std::string, std::less<>> key_props;
    std::string content_version;
    std::string warning;
    std::map<Id, std::string> replay_graphs;
    std::set<std::string> map_prefixes;
    std::map<Id, Price> prices;
    std::map<std::string, Id, std::less<>> weapon_purchases;
    std::map<std::string, std::string, std::less<>> upgrade_perks;
    std::map<Id, std::string> location_names;
    std::map<std::string, Id, std::less<>> scout_strings;
    std::map<int, Chapter> chapters;
    std::map<std::pair<int, std::string>, Id> checks;
};

struct CampaignConflict : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct MissingHistory : CampaignConflict {
    using CampaignConflict::CampaignConflict;
};
struct Room {
    std::string seed, slot;
    int team, player;
    Json options;
    bool operator==(const Room&) const = default;
};
struct Receipt {
    Id item, location;
    int player;
    unsigned flags;
    auto operator<=>(const Receipt&) const = default;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(Receipt, item, location, player, flags)
};
struct Progress {
    std::string save;
    std::set<Id> local, pending;
    std::set<int> finishing, finished;
    int resume = 0;
    std::vector<Receipt> history;
    size_t next = 0;
    std::set<size_t> delivered;
    std::map<size_t, size_t> steps;
    std::set<size_t> uncertain;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(Progress, save, local, pending, finishing, finished, resume, history, next, delivered, steps, uncertain)
};

struct Frame {
    std::string save;
    int chapter = 0;
    bool playing = false;
    uintptr_t player = 0;
    int difficulty = 0;
    bool combat = false, safe_combat = false;
    bool hud_visible = true, on_foot = true;
};
enum class Result { applied, retry, pending, uncertain, saving };
struct Notice {
    enum Kind { received, sent, victory, ready, synced } kind;
    std::string title, detail;
    size_t index = size_t(-1);
    size_t copies = 1;
    Clock::time_point queued = Clock::now();
    std::vector<size_t> stored;
    bool waiting_shown = false;
    std::string heading() const {
        constexpr const char* labels[] = {"RECEIVED", "SENT", "VICTORY", "READY", "SYNCED"};
        return std::string(labels[kind]) + "   " + title;
    }
};
struct Engine {
    using Intent = std::function<bool()>;
    virtual Result attempt(const Action& action, const Intent& persist) {
        if (!persist()) return Result::saving;
        return apply(action);
    }
    virtual std::optional<bool> purchased(const Price&) const { return {}; }
    virtual Result apply(const Action& action) = 0;
    virtual int settled_balance(const Action&) = 0;
    virtual bool restore(const Action&) { return true; }
    virtual void notify(const std::string& message) = 0;
    virtual void announce(const Notice& message) { notify(message.title); }
    virtual void counters(std::string checks, int deaths) {}
    virtual bool death(bool hardcore) = 0;
    virtual bool completed(const std::string&) const { return false; }
    virtual ~Engine() = default;
};

using SubmitWrite = std::shared_future<void> (*)(std::function<void()>);

struct ChapterChecks {
    int found = 0, total = 0;
    std::string text() const;
};

class Campaign {
public:
    Campaign(const Catalog& catalog, Room identity, fs::path account);
    ~Campaign();
    SubmitWrite submit = nullptr;
    bool persisted() const;
    std::shared_future<void> pending_write() const { return write; }
    Campaign(const Campaign&) = delete;
    const Catalog& catalog;
    const Room room;
    const std::set<Id> locations;
    Progress progress;
    std::vector<Id> check_order;
    size_t server_items() const { return server_order.size(); }
    bool synced() const { return missing.empty(); }
    bool ready = false;
    bool online = false, link = false, death_armed = false;
    int death_difficulty = -1;
    bool wants_death_link() const {
        return death_difficulty >= 0 && death_difficulty <= 3 && room.options.at("death_link").get<bool>();
    }
    unsigned incoming = 0, outgoing = 0;
    std::function<void(const std::string&)> log;
    std::set<Id> reported;
    std::set<Id> confirmed;
    std::set<Id> observed_scouts;
    void observe_scouts(const std::set<Id>& ids);
    std::deque<Notice> notices;
    void received(size_t index, std::string detail);
    void reconcile(size_t first, const std::vector<Receipt>& items, const std::set<Id>& checked);
    void acknowledge(const std::set<Id>& checked);
    bool collected(Id id) const { return progress.local.contains(id) || reported.contains(id); }
    ChapterChecks chapter_checks(int number) const;
    void signal(const Frame& frame, const std::string& command);
    void recover(size_t index, bool applied);
    bool begin_purchase(const Frame& frame, Id id, int balance);
    void end_purchase(bool paid, int balance);
    void finish(int chapter);
    void tick(const Frame& frame, Engine& engine);
    void died();
    void set_death_interval(int interval);
    int deaths_left() const { return online && link ? death_interval - deaths : 0; }
    bool goal() const;
    bool accessible(int number) const;
    bool owns(std::string_view name) const { return owned.contains(name); }
    int previous_balance(const std::string& stat) const;
    int destination() const;
    int continue_chapter(int saved) const;
    const std::string& reserved_save() const { return reservation; }
    fs::path directory() const { return file.parent_path(); }
    bool reserve(const std::string& native, bool occupied);
    bool selected(const std::string& native) const { return !native.empty() && native == reservation; }
private:
    fs::path file;
    std::vector<Id> loadout;
    std::vector<size_t> server_order;
    std::set<size_t> missing;
    std::string reservation;
    void* lock = nullptr;
    std::string last_prompt;
    uintptr_t last_player = 0;
    int last_chapter = 0;
    bool was_on_foot = false;
    int death_interval = 1, deaths = 0;
    int shown_chapter = 0, shown_deaths = 0;
    bool restore = true;
    bool in_combat = false;
    size_t waiting_end = 0;
    std::set<size_t> ready_powerups;
    std::map<size_t, int> credit_targets, observed_balances;
    struct Purchase {
        Id id;
        int before;
        NLOHMANN_DEFINE_TYPE_INTRUSIVE(Purchase, id, before)
    };
    std::optional<Purchase> purchase;
    bool paying = false;
    std::map<size_t, Clock::time_point> retries;
    Clock::time_point suppress_until{}, next_try{}, next_mission{}, next_notice{}, next_shot{};
    std::shared_future<void> write;
    std::optional<size_t> staged;
    std::set<std::string, std::less<>> owned;
    void save();
    bool owns_save(const std::string& native) const;
    void confirm(const Frame& frame);
    Action delivery(size_t index, size_t step) const;
    bool restore_inventory(int chapter, Engine& engine) const;
    void record(Id id);
    void missions(const Chapter& chapter, Engine& engine);
    bool applied(size_t index) const;
    void complete(size_t index);
    void reconcile_credits(Engine& engine);
    void announce(const Frame& frame, Engine& engine);
    void counters(const Frame& frame, Engine& engine);
    void deliver(const Frame& frame, bool playable, Engine& engine);
};

#if MAYKR_PLAYTEST
inline constexpr const char* playtest_commands[] = {
    "tda_goto", "tda_give", "tda_missing", "tda_next", "tda_tour", "tda_reset"
};
#else
inline constexpr std::array<const char*, 0> playtest_commands{};
#endif
inline constexpr char playtest_only[] = "This command requires a connected playtest.py room.";
inline constexpr char playtest_enter[] = "Load a chapter of the playtest campaign first.";
bool is_playtest_command(std::string_view name);

struct Playtest {
    struct Trip { int chapter; std::string checkpoint; };
    struct Stop {
        Id id;
        std::array<float, 3> point;
        bool pickup;
        bool hooked = false;
        Clock::time_point started{};
    };
    std::map<int, std::vector<std::string>> checkpoints;
    std::map<Id, std::array<float, 3>> points;
    std::deque<Json> requests;
    std::optional<Trip> travel;
    std::deque<Stop> route;
    bool touring = false;
    Id last = 0;
    explicit Playtest(const Catalog& catalog, const Json& maps);
    void cancel();
};

struct Runtime {
    explicit Runtime(const fs::path& path, const fs::path& manifest = {}) : catalog(path, manifest) {}
    Catalog catalog;
    std::mutex mutex;
    std::unique_ptr<Campaign> campaign;
    std::optional<Playtest> playtest;
    void playtest_command(const Frame& frame, const std::string& line,
                          const std::function<void(const std::string&)>& output);
    std::function<void(const Campaign&)> select_save;
    SubmitWrite submit = nullptr;
    using Scouts = std::map<Id, std::string>;
    std::atomic<std::shared_ptr<const Scouts>> scouts;
    bool observe_scout(Id id);
    std::atomic_bool stopped = false, connected = false, conflict = false;
    std::atomic_bool missing_history = false;
    std::function<void(const std::string&)> log;
    void run(const Connection& config, const fs::path& account, const std::string& ca = {});
    void fail(const std::string& message);
    void reject(const std::string& message);
private:
    std::mutex scout_mutex;
    std::set<Id> scout_views, seen_scouts;
};
}
