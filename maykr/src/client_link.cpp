#include "maykr.h"

#include <asio/ip/tcp.hpp>
#include <openssl/hmac.h>
#include <fstream>
#include <thread>

namespace maykr {
namespace {
std::string mac(const std::string& key, const std::string& data) {
    unsigned char bytes[32];
    if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
              reinterpret_cast<const unsigned char*>(data.data()), data.size(), bytes, nullptr))
        throw std::runtime_error("Cannot authenticate the local client.");
    return {reinterpret_cast<char*>(bytes), sizeof bytes};
}

std::optional<Connection> local_client(const fs::path& root) try {
    std::ifstream file(root / "client.json", std::ios::binary);
    if (!file) return {};
    char buffer[16385];
    file.read(buffer, sizeof buffer);
    if (!file.eof()) return {};
    const auto address = Json::parse(buffer, buffer + file.gcount());
    file.close();
    const auto port = address.at("port").get<int>();
    const auto key = address.at("key").get<std::string>();
    if (port < 1 || port > 65535 || key.size() != 64) return {};

    asio::ip::tcp::iostream socket;
    socket.expires_after(std::chrono::seconds(2));
    socket.connect(asio::ip::tcp::endpoint(asio::ip::address_v4::loopback(), static_cast<unsigned short>(port)));
    std::string nonce(32, '\0');
    if (!socket.read(nonce.data(), nonce.size())) return {};
    nonce += static_cast<char>(port >> 8);
    nonce += static_cast<char>(port);
    const auto proof = mac(key, nonce);
    socket.write(proof.data(), proof.size()).flush();
    socket.read(buffer, sizeof buffer);
    const auto size = socket.gcount();
    if (size <= 32 || size == sizeof buffer) return {};
    const std::string payload(buffer + 32, buffer + size);
    if (CRYPTO_memcmp(buffer, mac(key, proof + payload).data(), 32)) return {};
    const auto request = Json::parse(payload);
    auto cfg = parse_connection(request);
    request.at("seed").get_to(cfg.seed);
    request.at("team").get_to(cfg.team);
    request.at("player").get_to(cfg.player);
    if (request.contains("playtest")) request.at("playtest").get_to(cfg.playtest_token);
    if (cfg.seed.empty() || cfg.team < 0 || cfg.player <= 0) return {};
    return cfg;
} catch (const std::exception&) {
    return {};
}
}

std::optional<Connection> wait_for_client(const fs::path& root, const std::atomic_bool& stopped) {
    while (!stopped) {
        if (auto cfg = local_client(root)) return cfg;
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    return {};
}
}
