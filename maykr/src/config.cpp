#include "maykr.h"

#include <windows.h>
#include <charconv>
#include <cctype>
#include <ctime>
#include <fstream>

namespace maykr {
namespace {
struct Handle {
    HANDLE value;
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

bool endpoint(std::string_view url) {
    if (url.starts_with("wss://")) url.remove_prefix(6);
    else if (url.starts_with("ws://")) url.remove_prefix(5);
    else return false;
    const auto split = url.rfind(':');
    if (!split || split == url.npos) return false;
    auto host = url.substr(0, split);
    if (host.starts_with('[') && host.ends_with(']')) {
        host = host.substr(1, host.size() - 2);
        if (host.find(':') == host.npos || host.find_first_not_of("0123456789ABCDEFabcdef:.") != host.npos) return false;
    } else {
        for (unsigned char c : host)
            if (!std::isalnum(c) && c != '.' && c != '-' && c != '_') return false;
    }
    unsigned port = 0;
    const auto end = url.data() + url.size();
    auto parsed = std::from_chars(url.data() + split + 1, end, port);
    return parsed.ptr == end && parsed.ec == std::errc{} && port && port <= 65535;
}
}

fs::path executable() {
    wchar_t path[32768];
    const auto n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768) throw std::runtime_error("Cannot locate the executable.");
    return path;
}

fs::path local_folder() {
    wchar_t path[32768];
    const auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, 32768);
    if (!n || n >= 32768) throw std::runtime_error("Local AppData is unavailable.");
    return fs::path(path) / "TheDarkArchipelago";
}

Connection parse_connection(const Json& request) {
    Connection cfg{request.at("server"), request.at("slot"), request.at("password")};
    if (cfg.server.find("://") == std::string::npos) cfg.server.insert(0, "wss://");
    if (!endpoint(cfg.server) || cfg.slot.empty() || cfg.slot.find_first_of("\r\n\0", 0, 3) != std::string::npos)
        throw std::runtime_error("Invalid server or slot.");
    return cfg;
}

Connection connection(const fs::path& file, bool consume) {
    Handle input{CreateFileW(file.c_str(), GENERIC_READ | (consume ? DELETE : 0), 0, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | (consume ? FILE_FLAG_DELETE_ON_CLOSE : 0), nullptr)};
    if (input.value == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open the connection file.");
    char data[16385];
    DWORD n = 0;
    if (!ReadFile(input.value, data, sizeof data, &n, nullptr) || n == sizeof data)
        throw std::runtime_error("Cannot read the connection file.");
    try {
        auto request = Json::parse(data, data + n);
        auto cfg = parse_connection(request);
        if (consume || request.contains("expires_at")) {
            const auto now = std::time(nullptr);
            const auto expires = request.at("expires_at").get<Id>();
            if (expires <= now || expires > now + 300) throw std::runtime_error("Launch request expired. Start the client again.");
        }
        if (consume) {
            if (!CloseHandle(input.value)) throw std::runtime_error("Cannot discard the connection file.");
            input.value = INVALID_HANDLE_VALUE;
            if (fs::exists(file)) throw std::runtime_error("Connection file changed during startup.");
        }
        return cfg;
    } catch (const Json::exception&) {
        throw std::runtime_error("Invalid connection file.");
    }
}

std::string component(std::string_view name) {
    if (name.empty() || name.size() > 100) throw std::runtime_error("Invalid campaign identifier.");
    std::string out;
    constexpr char digits[] = "0123456789abcdef";
    for (unsigned char c : name) {
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out;
}

void store(const fs::path& file, const Json& value) {
    auto temp = file;
    temp += L".tmp";
    const auto bytes = value.dump();
    {
        Handle out{CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr)};
        DWORD written = 0;
        if (out.value == INVALID_HANDLE_VALUE || !WriteFile(out.value, bytes.data(),
            static_cast<DWORD>(bytes.size()), &written, nullptr) || written != bytes.size() ||
            !FlushFileBuffers(out.value)) throw std::runtime_error("Could not write campaign progress.");
    }
    for (int attempt = 0; ; ++attempt) {
        if (MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
        const auto error = GetLastError();
        if (attempt == 5 || (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED))
            throw std::runtime_error("Could not replace campaign progress (Windows error " + std::to_string(error) + ").");
        Sleep(2u << attempt);
    }
}
}
