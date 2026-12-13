#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

#define WSWRAP_VERSION 10300

namespace wswrap {
// only the test target substitutes the socket under apclientpp
struct WS {
    using Callback = std::function<void(const std::string&)>;
    inline static std::function<void(WS&)> step;
    std::function<void()> connect, disconnect;
    Callback receive;
    std::vector<std::int64_t> checks;
    int goals = 0, syncs = 0;

    WS(const std::string&, std::function<void()> open, std::function<void()> close,
       Callback message, Callback, const std::string&) : connect(open), disconnect(close), receive(message) { connect(); }

    void poll() { step(*this); }
    unsigned long get_ok_connect_interval() const { return 0; }
    void send(const std::string& data) {
        for (const auto& packet : nlohmann::json::parse(data)) {
            const auto& cmd = packet.at("cmd");
            if (cmd == "LocationChecks")
                for (const auto& id : packet.at("locations")) checks.push_back(id);
            if (cmd == "StatusUpdate" && packet.at("status") == 30) ++goals;
            if (cmd == "Sync") ++syncs;
        }
    }
};
}
