#include "maykr.h"

#include <iostream>
#include <sstream>
#include <thread>
#include <windows.h>

using namespace maykr;

namespace {
void print(const std::string& text) {
    static std::mutex output;
    std::scoped_lock lock(output);
    std::cout << text << std::endl;
}

struct Simulation final : Engine {
    int lives = 0;
    const Campaign* campaign = nullptr;
    int settled_balance(const Action& action) override { return campaign->previous_balance(action.key); }
    Result apply(const Action& action) override {
        static constexpr const char* names[] = {"give", "perk", "activate", "currency", "block", "sigil", "unlock",
                                                "supply", "powerup", "enemy", "drain", "debuff", "surge", "tempo",
                                                "boost", "adaptive_ammo"};
        print(std::string(names[action.kind]) + " " + action.key + " " + std::to_string(action.amount));
        if (action.kind == Action::sigil) ++lives;
        return Result::applied;
    }
    void notify(const std::string& text) override { print(text); }
    void announce(const Notice& notice) override { print(notice.heading() + " / " + notice.detail); }
    void counters(std::string checks, int deaths) override {
        if (!checks.empty()) print("ITEMS FOUND " + checks);
        if (deaths) print("DEATHLINK IN " + std::to_string(deaths) + (deaths == 1 ? " DEATH" : " DEATHS"));
    }
    bool death(bool hardcore) override {
        if (!hardcore && lives > 0) {
            --lives;
            print("DeathLink consumed a Life Sigil.");
            return false;
        }
        print("DeathLink killed the player.");
        return true;
    }
};
}

void Campaign::recover(size_t index, bool applied) {
    if (staged == index || !progress.uncertain.erase(index)) return;
    credit_targets.erase(index);
    observed_balances.erase(index);
    if (applied) complete(index);
    save();
}

int main(int argc, char** argv) try {
    if (argc < 2 || argc > 4) {
        std::cerr << "Usage: maykr-client (--local | connection.json) [simulation-directory] [ca.pem]\n";
        return 2;
    }
    const auto root = argc > 2 ? fs::path(argv[2]) : fs::path("maykr-simulation");
    Runtime runtime(executable().parent_path() / "catalog.json");
    const auto config = std::string_view(argv[1]) == "--local" ? *wait_for_client(local_folder(), runtime.stopped)
                                                               : connection(argv[1]);
    runtime.log = print;
    Simulation engine;
    Frame frame{"simulation", 0, true, 1, 0, true, true};
    print("Commands: map NUMBER, continue NUMBER, pause, resume, die, difficulty NUMBER, sigils NUMBER, status, tda_*, quit");
    std::jthread simulation([&](std::stop_token stop) {
        try {
            while (!stop.stop_requested() && !runtime.stopped) {
                {
                    std::scoped_lock lock(runtime.mutex);
                    auto* c = runtime.campaign.get();
                    if (c && c->ready) {
                        if (!frame.chapter) frame.chapter = c->room.options.at("starting_chapters").front();
                        if (!c->selected(frame.save)) c->reserve(frame.save, false);
                        engine.campaign = c;
                        c->tick(frame, engine);
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
        } catch (const std::exception& e) { runtime.fail(e.what()); }
    });
    std::jthread network([&](std::stop_token stop) {
        try { runtime.run(config, root / "harness", argc > 3 ? argv[3] : ""); }
        catch (...) { runtime.fail("Session stopped. Check the connection and local profile."); }
        // the server can refuse the slot before getline starts
        const auto input = GetStdHandle(STD_INPUT_HANDLE);
        while (!stop.stop_requested() && !CancelIoEx(input, nullptr) && GetLastError() == ERROR_NOT_FOUND)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    });
    struct Shutdown {
        Runtime& runtime;
        ~Shutdown() { runtime.stopped = true; }
    } shutdown{runtime};
    std::string line;
    while (!runtime.stopped && std::getline(std::cin, line) && line != "quit") {
        std::scoped_lock lock(runtime.mutex);
        if (runtime.stopped) break;
        auto* c = runtime.campaign.get();
        if (!c || !c->ready) {
            print("Waiting for campaign history.");
            continue;
        }
        std::istringstream input(line);
        std::string command;
        int value;
        input >> command;
        if (is_playtest_command(command)) {
            runtime.playtest_command(frame, line, print);
            if (auto& test = runtime.playtest) {
                if (test->travel) {
                    frame.chapter = test->travel->chapter;
                    print("Simulated chapter only. Checkpoint loading requires the game.");
                }
                for (const auto& stop : test->route)
                    print("Target only: " + runtime.catalog.location_names.at(stop.id) + " " + Json(stop.point).dump());
                test->cancel();
            }
        } else if (command == "continue" && input >> value && runtime.catalog.chapters.contains(value)) {
            frame.chapter = c->continue_chapter(value);
        } else if (command == "map" && input >> value && runtime.catalog.chapters.contains(value)) {
            if (c->accessible(value)) frame.chapter = value;
            else print("Chapter locked.");
        }
        else if (command == "difficulty" && input >> value && value >= 0 && value <= 5) frame.difficulty = value;
        else if (command == "sigils" && input >> value && value >= 0) engine.lives = value;
        else if (line == "pause") frame.playing = false;
        else if (line == "resume") frame.playing = true;
        else if (line == "die") c->died();
        else if (line == "status") {
            const auto& p = c->progress;
            std::vector<int> open;
            for (int n : c->room.options.at("chapters")) if (c->accessible(n)) open.push_back(n);
            print(Json{{"chapter", frame.chapter}, {"history", p.history.size()}, {"next", p.next},
                       {"open", open}, {"destination", c->destination()},
                       {"pending", p.pending}, {"local", p.local}, {"finished", p.finished},
                       {"finishing", p.finishing}, {"uncertain", p.uncertain.empty() ? -1 : int(*p.uncertain.begin())},
                       {"held", p.uncertain}, {"delivered", p.delivered},
                       {"goal", c->goal()}, {"sigils", engine.lives}, {"death_link", c->link},
                       {"deaths_left", c->deaths_left()}}.dump());
        } else if (command == "tda_recover") {
            size_t index;
            std::string decision;
            if (input >> index >> decision && (decision == "applied" || decision == "retry"))
                c->recover(index, decision == "applied");
        } else if (command == "tda_buy") {
            auto check = runtime.catalog.checks.find({0, line});
            if (check == runtime.catalog.checks.end() || c->progress.local.contains(check->second)) continue;
            const auto& price = runtime.catalog.prices.at(check->second);
            const auto balance = c->previous_balance(price.stat);
            if (c->begin_purchase(frame, check->second, balance)) c->end_purchase(true, balance - price.amount);
            else print("Purchase unavailable.");
        } else if (command.starts_with("tda_")) {
            c->signal(frame, line);
            if (line == "tda_finish") c->finish(frame.chapter);
        }
        else print("Unknown command or chapter.");
    }
    return runtime.stopped ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
