#pragma once

#include <nlohmann/json.hpp>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace maykr {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Id = std::int64_t;
using Clock = std::chrono::steady_clock;
inline constexpr char game[] = "DOOM: The Dark Ages";

struct Connection {
    std::string server, slot, password;
};
fs::path executable();
fs::path local_folder();
Connection connection(const fs::path& file, bool consume);
void store(const fs::path& file, const Json& value);
std::string component(std::string_view name);

struct Action {
    enum Kind { give, perk, activate, currency, block, sigil, ammo, unlock } kind;
    std::string key;
    int amount = 1;
};
struct Item {
    std::string name, family;
    std::vector<Action> actions;
    std::vector<std::string> needs;
    int chapter = 0;
    bool starter = false;
};
using Counts = std::map<std::string, int>;
struct Mission {
    Id location;
    std::string quest;
    Counts collect;
};
struct Chapter {
    int number;
    std::string map;
    Id access;
    bool slayer, shrine;
    std::string completion, checkpoint;
    std::map<Id, Counts> physical;
    std::vector<Mission> missions;
};
struct Catalog {
    explicit Catalog(const fs::path& file);
    int chapter(std::string map) const;
    std::set<Id> locations(const Json& slot) const;
    std::map<Id, Item> items;
    std::map<int, Chapter> chapters;
    std::map<std::pair<int, std::string>, Id> checks;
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
    bool operator==(const Receipt&) const = default;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(Receipt, item, location, player, flags)
};
struct Progress {
    std::string save;
    std::set<Id> local, pending;
    std::set<int> finishing, finished;
    std::vector<Receipt> history;
    size_t next = 0;
    std::set<size_t> delivered;
    std::map<size_t, size_t> steps;
    int uncertain = -1;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(Progress, save, local, pending, finishing, finished, history, next, delivered, steps, uncertain)
};

struct Frame {
    std::string save;
    int chapter = 0;
    bool playing = false, death_link = false;
    uintptr_t player = 0;
    static bool normal_difficulty(int mode) { return mode >= 0 && mode <= 3; }
};
enum class Result { applied, retry, uncertain };
struct Engine {
    virtual Result apply(const Action& action) = 0;
    virtual void notify(const std::string& message) = 0;
    virtual bool death(bool hardcore) = 0;
    virtual bool completed(const std::string&) const { return false; }
    virtual ~Engine() = default;
};

class Campaign {
public:
    Campaign(const Catalog& catalog, Room identity, fs::path account);
    ~Campaign();
    Campaign(const Campaign&) = delete;
    const Catalog& catalog;
    const Room room;
    const std::set<Id> locations;
    Progress progress;
    bool ready = false;
    bool link = false, outgoing = false;
    Clock::time_point incoming{};
    std::deque<std::string> messages;
    std::map<Id, std::string> scouts;
    std::set<Id> waiting;
    std::set<Id> reported;
    void reconcile(size_t first, const std::vector<Receipt>& items, const std::set<Id>& checked);
    void acknowledge(const std::set<Id>& checked);
    void signal(const Frame& frame, const std::string& command);
    void finish(int chapter);
    void tick(const Frame& frame, Engine& engine);
    void died();
    bool goal() const;
    bool accessible(int number) const;
    int destination() const;
    bool can_bind(const std::string& native) const;
    void reserve(const std::string& native);
    bool selected(const std::string& native) const { return !native.empty() && native == reservation; }
private:
    fs::path file, account;
    std::string reservation;
    void* lock = nullptr;
    std::string last_prompt;
    std::set<size_t> announce;
    uintptr_t last_player = 0;
    int last_chapter = 0;
    bool restore = true;
    Clock::time_point suppress_until{}, next_message{}, next_try{}, next_mission{};
    void save() const;
    fs::path reservation_path(const std::string& native) const;
    void bind(const std::string& native);
    void record(Id id);
    void missions(const Chapter& chapter, Engine& engine);
    bool owns(const std::string& name) const;
    bool applied(size_t index) const;
    void complete(size_t index);
    void deliver(int chapter, Engine& engine);
};

struct Runtime {
    explicit Runtime(const fs::path& path) : catalog(path) {}
    Catalog catalog;
    std::mutex mutex;
    std::unique_ptr<Campaign> campaign;
    std::atomic_bool stopped = false;
    std::function<void(const std::string&)> log;
    void run(const Connection& config, const fs::path& account, const std::string& ca = {});
    void fail(const std::string& message);
};
}
