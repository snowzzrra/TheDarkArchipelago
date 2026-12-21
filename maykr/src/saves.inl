constexpr char ap_save[] = "AUTOSAVE0";
constexpr char restart_message[] = "Keep Archipelago connected and restart the game.";
constexpr char backup_message[] = "Check your Steam saves and Maykr backups before playing.";

using SaveFiles = std::map<std::string, std::string>;

struct SteamFiles {
    HMODULE dll = GetModuleHandleW(L"steam_api64.dll");

    template<class T> T api(const char* name) const {
        const auto fn = dll ? GetProcAddress(dll, name) : nullptr;
        if (!fn) throw std::runtime_error("Steam Remote Storage unavailable.");
        return reinterpret_cast<T>(fn);
    }

    Ptr storage = api<Ptr(*)()>("SteamAPI_SteamRemoteStorage_v016")();
    int (*count)(Ptr) = api<decltype(count)>("SteamAPI_ISteamRemoteStorage_GetFileCount");
    const char* (*name)(Ptr, int, int*) = api<decltype(name)>("SteamAPI_ISteamRemoteStorage_GetFileNameAndSize");
    int (*read)(Ptr, const char*, void*, int) = api<decltype(read)>("SteamAPI_ISteamRemoteStorage_FileRead");

    SaveFiles snapshot(const std::string& slot) const {
        SaveFiles files;
        const int n = storage ? count(storage) : -1;
        if (n < 0) throw std::runtime_error("Cannot list Steam saves.");
        for (int i = 0; i < n; ++i) {
            int size = 0;
            auto key = name(storage, i, &size);
            if (!key || !*key) throw std::runtime_error("Incomplete Steam save list.");
            if (_strnicmp(key, slot.c_str(), slot.size()) ||
                (key[slot.size()] != '/' && key[slot.size()] != '\\')) continue;
            std::string file(key + slot.size() + 1);
            if ((_stricmp(file.c_str(), "game.details") && _stricmp(file.c_str(), "game_duration.dat") &&
                 _stricmp(file.c_str(), "game.details-BACKUP") && _stricmp(file.c_str(), "game_duration.dat-BACKUP")) ||
                size <= 0 || size > 100 * 1024 * 1024 || files.contains(file))
                throw std::runtime_error("Unexpected file in Steam campaign slot.");
            std::string path(key);
            auto& bytes = files[file];
            bytes.resize(size);
            if (read(storage, path.c_str(), bytes.data(), size) != size)
                throw std::runtime_error("Incomplete Steam save read.");
        }
        if (count(storage) != n) throw std::runtime_error("Steam saves changed during selection.");
        return files;
    }
};

std::string digest(const std::string& data) {
    unsigned char hash[SHA256_DIGEST_LENGTH];
    if (!SHA256(reinterpret_cast<const unsigned char*>(data.data()), data.size(), hash))
        throw std::runtime_error("Cannot fingerprint native save.");
    return component({reinterpret_cast<const char*>(hash), sizeof hash});
}

void backup_save(const fs::path& directory, const SaveFiles& files) {
    if (files.empty()) return;
    std::string index;
    for (const auto& [name, bytes] : files) index += name + ":" + digest(bytes) + "\n";
    const auto backups = directory / "backups";
    const auto destination = backups / digest(index);
    const bool existing = fs::exists(destination);
    auto stage = destination;
    if (!existing) {
        fs::create_directories(backups);
        stage = backups / std::format("partial-{}-{}", GetCurrentProcessId(), GetTickCount64());
        if (!fs::create_directory(stage)) throw std::runtime_error("Cannot stage save backup.");
    }
    for (const auto& [name, bytes] : files) {
        const auto path = stage / name;
        if (!existing) {
            auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_FLAG_WRITE_THROUGH, nullptr);
            if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create save backup.");
            DWORD written = 0;
            const bool ok = WriteFile(handle, bytes.data(), DWORD(bytes.size()), &written, nullptr) &&
                            written == bytes.size() && FlushFileBuffers(handle);
            if (!CloseHandle(handle) || !ok) throw std::runtime_error("Cannot write save backup.");
        }
        std::ifstream copy(path, std::ios::binary);
        std::string data(bytes.size(), '\0');
        if (!copy.read(data.data(), data.size()) || data != bytes || copy.peek() != EOF)
            throw std::runtime_error("Save backup verification failed.");
    }
    if (!existing && !MoveFileExW(stage.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot publish save backup.");
}

struct NativeSave {
    std::string seed;
    int team, player;
    std::string slot;
    bool legacy;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(NativeSave, seed, team, player, slot, legacy)

    fs::path directory(const fs::path& account) const {
        if (team < 0 || player <= 0 || slot.size() != 9 || !slot.starts_with("AUTOSAVE") ||
            slot.back() < '0' || slot.back() > '9' || (!legacy && slot != ap_save))
            throw std::runtime_error("Invalid native save selection.");
        return account / component(seed) / std::format("{}-{}", team, player);
    }

    std::string prefix(const fs::path& account) const {
        if (legacy) return "GAME-";
        return "AP" + digest(Json::array({account.filename().string(), seed, team, player}).dump()).substr(0, 24) + "-";
    }
};

struct SaveSelection {
    SaveCatalog catalog{};
    Ptr (*enumerate)(Ptr, Ptr, uint32_t, bool) = nullptr;
    std::mutex mutex;
    std::condition_variable ready;
    std::string prefix;
    bool started = false;
    std::atomic_bool mounted = false;
    std::atomic<const char*> warning = nullptr;

    bool active() const {
        if (!mounted) return false;
        const auto current = std::atomic_ref(*catalog.prefix).load();
        return current && prefix == current;
    }

    void seal() {
        if (mounted) return;
        std::scoped_lock lock(mutex);
        started = true;
        ready.notify_all();
    }

    void begin() {
        std::unique_lock lock(mutex);
        if (started) return;
        ready.wait_for(lock, 10s, [&] { return started || !prefix.empty() || warning.load(); });
        if (started) return;
        started = true;
        if (prefix.empty()) {
            log_line("Steam save list opened before room selection.");
            return;
        }
        // the engine keeps this prefix for the lifetime of its slot cache
        auto& current = *catalog.prefix;
        if (std::strcmp(current, "GAME-")) {
            warning = backup_message;
            return;
        }
        if (prefix != "GAME-") std::atomic_ref(current).store(prefix.c_str());
        mounted = true;
        log_line("Steam save list opened with the selected campaign prefix.");
    }

    void select(const Campaign& campaign, const SteamFiles& steam) {
        const auto& room = campaign.room;
        const auto account = campaign.directory().parent_path().parent_path();
        NativeSave target{room.seed, room.team, room.player,
                          campaign.reserved_save().empty() ? ap_save : campaign.reserved_save(), campaign.uses_game_prefix()};
        const auto path = target.directory(account);
        const auto next = target.prefix(account);
        const auto pending = account / "mount.pending";
        const auto active = account / "mounted.json";
        const auto original = account / ("save-" + component(ap_save) + ".json");
        auto check_boot = [&] {
            if (!prefix.empty() || (started && !target.legacy)) {
                warning = restart_message;
                throw std::runtime_error("Steam save list already cached. Restart with the client connected.");
            }
        };
        {
            std::scoped_lock lock(mutex);
            check_boot();
        }
        // only the committed selection can name the outgoing save after a crash
        if (fs::exists(pending)) log_line("Retrying interrupted save selection for the authenticated room.");
        store(pending, target);
        std::optional<NativeSave> previous;
        if (fs::exists(active)) previous = Json::parse(std::ifstream(active)).get<NativeSave>();
        else if (fs::exists(original)) {
            const auto owner = Json::parse(std::ifstream(original));
            previous = NativeSave{owner.at("seed"), owner.at("team"), owner.at("player"), ap_save, true};
        }
        if (previous && Json(*previous) != Json(target)) {
            const auto directory = previous->directory(account);
            const auto source = previous->prefix(account) + previous->slot;
            if (source == next + target.slot) throw CampaignConflict("Two rooms claim the same Steam save.");
            backup_save(directory, steam.snapshot(source));
        }
        const auto files = steam.snapshot(next + target.slot);
        if (!files.empty() && campaign.reserved_save().empty())
            throw CampaignConflict("No matching reservation for the room's Steam save.");
        backup_save(path, files);

        std::scoped_lock lock(mutex);
        check_boot();
        if (!MoveFileExW(pending.c_str(), active.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot commit native save selection.");
        prefix = next;
        if (started) mounted = !std::strcmp(*catalog.prefix, "GAME-");
        ready.notify_all();
        log_line(std::format("Selected {} ({} Steam files).", next + target.slot, files.size()));
    }
};

SaveSelection saves;

Ptr enumerate_saves(Ptr system, Ptr result, uint32_t user, bool refresh) {
    saves.begin();
    return saves.enumerate(system, result, user, refresh);
}
