#include "atlan_banks.h"

#include <windows.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <iostream>
#include <memory>
#include <regex>

namespace {
using namespace atlan;

constexpr auto resources = "modarchives/common_mod.resources";
constexpr auto streamdb = "modarchives/common_mod.streamdb";
constexpr auto meta = "meta.resources";
constexpr auto material = "art/pickups/archipelago/logo";
constexpr char model[] = "art/pickups/archipelago/logo.lwo";
constexpr auto albedo = "art/pickups/archipelago/archipelago_logo_atlas.tga$streamed$mtlkind=albedo";
constexpr auto bloom = "art/pickups/archipelago/logo_e.tga$bc1srgb$streamed$mtlkind=bloommask";
// Atlan assigns 1234 and 1235 to the two pickup images.
constexpr uint64_t model_id = 1236;

std::vector<std::string> pickup_maps(const fs::path& game) {
    const auto manifest = read_file(game / "mods/TheDarkArchipelago/darkagesmod.txt");
    const std::regex pickup(R"map("([^"]+)"\s*\{\s*pickups\b)map");
    std::vector<std::string> maps;
    for (std::sregex_iterator it(manifest.begin(), manifest.end(), pickup), end; it != end; ++it)
        maps.push_back((*it)[1]);
    require(!maps.empty(), "No pickup maps in darkagesmod.txt");
    return maps;
}

void check_registration(const fs::path& base, const std::vector<std::string>& maps) {
    const auto spec = nlohmann::json::parse(read_file(base / "packagemapspec.json"));
    const auto& names = spec.at("maps");
    for (auto name : maps) {
        require(std::any_of(names.begin(), names.end(), [&](const auto& map) { return map.at("name") == name; }),
                std::string("Missing map in packagemapspec.json: ") + name);
    }
    int banks = 0, streams = 0;
    for (const auto& ref : spec.at("mapFileRefs")) {
        if (names.at(ref.at("map").get<size_t>()).at("name") != "common") continue;
        const auto& name = spec.at("files").at(ref.at("file").get<size_t>()).at("name");
        banks += name == resources;
        streams += name == streamdb;
    }
    require(banks == 1 && streams == 1, "Atlan's common banks are missing or duplicated in packagemapspec.json");
}

void map_resources(Bytes& data, bool install) {
    size_t pos = 0;
    auto number = [&] {
        auto n = get<uint32_t>(data, pos);
        pos += 4;
        return _byteswap_ulong(n);
    };
    auto string = [&] {
        const auto len = get<uint32_t>(data, pos);
        auto value = slice(data, pos + 4, len);
        pos += 4 + size_t(len);
        return value;
    };
    for (auto n = number(); n; --n) string();
    require(number() == 0, "Unsupported MapResources layer table");
    std::vector<View> types;
    for (auto n = number(); n; --n) types.push_back(string());
    const auto count_at = pos;
    const auto count = number();
    size_t insert = 0;
    bool has_model = false, has_material = false, has_albedo = false, has_bloom = false;
    for (size_t i = 0; i < count; ++i) {
        const auto row = pos;
        const auto type = types.at(number());
        const auto name = string();
        if (type == "modelAsset" && name == material) {
            require(!insert, "Duplicate pickup modelAsset in MapResources");
            insert = row;
        }
        if (type == "model" && name == model) {
            require(!has_model, "Duplicate pickup model in MapResources");
            has_model = true;
        }
        if (type == "material2" && name == material) has_material = true;
        if (type == "image" && name == albedo) has_albedo = true;
        if (type == "image" && name == bloom) has_bloom = true;
        pos += 24;
    }
    require(pos == data.size() && insert && has_material && has_albedo && has_bloom,
            "Missing pickup dependencies in MapResources");
    if (!install) {
        require(has_model, "Missing pickup model in MapResources");
        return;
    }
    auto type = std::find(types.begin(), types.end(), "model");
    require(type != types.end() && !has_model, "Invalid model registration in MapResources");
    Bytes row;
    append(row, _byteswap_ulong(static_cast<uint32_t>(type - types.begin())));
    append<uint32_t>(row, sizeof(model) - 1);
    row += model;
    row.append(23, '\0').push_back('\x80');
    put(data, count_at, _byteswap_ulong(count + 1));
    data.insert(insert, row);
}

uint64_t stream_key(uint64_t id, uint64_t level) {
    auto combine = [](uint64_t a, uint64_t b) {
        return a ^ (b + 0x9e3779b9 + (a << 6) + (a >> 2));
    };
    level *= 0xff51afd7ed558ccd;
    level = (level ^ (level >> 33)) * 0xc4ceb9fe1a85ec53;
    return combine(id, combine(level ^ (level >> 33), 0));
}

void apply_atlas(Resources& bank, Streams& streams, bool install) {
    const auto& atlas = bank.at("image", albedo);
    auto& mask = bank.at("image", bloom);
    const View a = atlas.data, b = mask.data;
    require(get<uint64_t>(a, 0) == 0x1a4d4942 && a.substr(0, 8) == b.substr(0, 8) &&
            get<uint32_t>(a, 8) == 1 && get<uint32_t>(b, 8) == 8 && slice(a, 12, 52) == slice(b, 12, 52) &&
            get<uint32_t>(a, 12) == 256 && get<uint32_t>(a, 16) == 256 && get<uint32_t>(a, 60) == 3,
            "Expected the two 256px AP pickup images");
    for (size_t mip = 0; mip < 3; ++mip) {
        auto src = streams.find(stream_key(atlas.id(), 2 - mip));
        auto dst = streams.find(stream_key(mask.id(), 2 - mip));
        require(src != dst && src != streams.end() && dst != streams.end() &&
                src->second.size() == get<uint32_t>(a, 92 + mip * 36) &&
                dst->second.size() == get<uint32_t>(b, 92 + mip * 36), "Missing or invalid AP mip stream");
        if (install) dst->second = src->second;
        else require(dst->second == src->second, "Pickup texture streams differ");
    }
    if (install) mask.data.replace(12, Bytes::npos, a.substr(12));
    else require(a.substr(12) == b.substr(12), "Pickup atlases differ");
}

Bytes embedded_decl(const wchar_t* name) {
    auto resource = FindResourceW(nullptr, name, MAKEINTRESOURCEW(10));
    auto handle = resource ? LoadResource(nullptr, resource) : nullptr;
    auto data = handle ? static_cast<const char*>(LockResource(handle)) : nullptr;
    require(data, "Missing pickup declaration in StageLogo.exe");
    return Bytes(data, SizeofResource(nullptr, resource));
}

void apply_decls(Resources& bank, bool install) {
    for (View type : {"modelasset", "material2"}) {
        auto path = std::format("decls/{}/{}.decl", type, material);
        auto& data = bank.at("rs_streamfile", "generated/" + path).data;
        auto source = embedded_decl(type == "modelasset" ? L"MODEL_ASSET" : L"MATERIAL");
        auto patch = [&](Bytes& text) {
            if (type == "modelasset") {
                constexpr View box = "models/system/box_50cm.lwo";
                auto pos = text.find(box);
                require(pos != Bytes::npos && text.find(box, pos + box.size()) == Bytes::npos &&
                        text.find("type = \"NONE\"") != Bytes::npos, "Unexpected pickup modelAsset");
                text.replace(pos, box.size(), model);
            } else {
                const std::regex scale(R"(\s*multiblendalbedoscale\s*=\s*\{[^{}]*\})");
                text = std::regex_replace(text, scale, "");
                constexpr View emissive = "surfaceemissivescale = 2;";
                auto pos = text.find(emissive);
                require(pos != Bytes::npos, "Unexpected pickup material");
                text.replace(pos, emissive.size(), "surfaceemissivescale = 0.5;");
            }
        };
        if (!install) patch(source);
        auto current = data;
        std::erase(source, '\r');
        std::erase(current, '\r');
        require(current == source, "Unexpected pickup decl: " + path);
        if (install) patch(data);
    }
}

struct Logo {
    View header, stream;

    explicit Logo(View file) {
        const auto size = get<uint64_t>(file, 16);
        const auto offset = get<uint32_t>(file, 88);
        const auto length = get<uint32_t>(file, 92);
        require(file.starts_with("ATDB") && get<uint32_t>(file, 4) == 1 && get<uint32_t>(file, 8) == 81 &&
                get<uint32_t>(file, 12) == 1 && get<uint64_t>(file, 24) == size &&
                get<uint64_t>(file, 32) == 4 && get<uint64_t>(file, 40) == 0 &&
                offset >= 96 && size == offset - 96 && size_t(offset) + length == file.size() && length,
                "Expected a single v81 LOD in ArchipelagoLogo.lwo");
        header = file.substr(96, size);
        stream = file.substr(offset);
    }
};

void add_model(Resources& bank, Streams& streams, Logo logo) {
    require(std::none_of(bank.entries.begin(), bank.entries.end(), [](const auto& e) { return e.id() == model_id; })
            && streams.emplace(stream_key(model_id, 4), logo.stream).second,
            "Pickup model ID or stream key already in use");
    Bytes row(144, '\0');
    put<uint64_t>(row, 8, 1);
    for (size_t pos : {16, 80, 88}) put(row, pos, UINT64_MAX);
    put(row, 96, model_id);
    put<uint32_t>(row, 104, 81);
    put<uint32_t>(row, 128, 2);
    bank.entries.push_back({"model", model, std::move(row), Bytes(logo.header)});
}

void verify_model(const fs::path& game, Resources& bank, const Streams& streams, Logo logo) {
    const auto& entry = bank.at("model", model);
    const auto key = stream_key(model_id, 4);
    require(entry.id() == model_id && get<uint32_t>(entry.row, 104) == 81 && entry.data == logo.header &&
            streams.contains(key) && streams.at(key) == logo.stream, "Wrong Archipelago model or stream");
    const View data = entry.data;
    const auto name_size = get<uint32_t>(data, 44);
    require(slice(data, 48, name_size) == material, "Wrong pickup material");
    const auto vertices = get<uint32_t>(data, 68 + name_size);
    const auto indices = get<uint32_t>(data, 72 + name_size);
    const auto lod = data.size() - 80;
    const auto raw = get<uint32_t>(data, lod + 4);
    require(get<uint32_t>(data, lod) == 4 && get<uint32_t>(data, lod + 8) == logo.stream.size() &&
            get<uint32_t>(data, lod + 12) == 0 && vertices && vertices <= 65536 && indices && !(indices % 3) &&
            raw == vertices * 24ULL + indices * 2ULL, "Invalid geometry stream");

    using Decompress = intptr_t (*)(const void*, intptr_t, void*, intptr_t, int, int, int, void*, intptr_t,
                                    void*, void*, void*, intptr_t, int);
    std::unique_ptr<HINSTANCE__, decltype(&FreeLibrary)> dll(
        LoadLibraryW((game / "oo2core_9_win64.dll").c_str()), FreeLibrary);
    require(bool(dll), "Cannot load oo2core_9_win64.dll from the game folder");
    auto decompress = reinterpret_cast<Decompress>(GetProcAddress(dll.get(), "OodleLZ_Decompress"));
    require(decompress, "Missing OodleLZ_Decompress in the game's Oodle library");
    Bytes geometry(raw, '\0');
    auto length = decompress(logo.stream.data(), logo.stream.size(), geometry.data(), raw, 1, 0, 0,
                             nullptr, 0, nullptr, nullptr, nullptr, 0, 3);
    require(length == raw, "Invalid Oodle payload");
    for (size_t pos = vertices * 24; pos < raw; pos += 2)
        require(get<uint16_t>(geometry, pos) < vertices, "Invalid vertex index");
    std::cout << std::format("Verified {} in pickup maps, {} vertices, {} triangles, stream {:#018x}\n",
                             model, vertices, indices / 3, key);
}


struct Banks {
    Resources bank;
    Streams streams;
    Bytes mask;
    size_t slot;
    bool installed;

    explicit Banks(const fs::path& base) {
        auto bytes = read_file(base / resources);
        bank = read_resources(bytes);
        streams = read_streams(read_file(base / streamdb));
        mask = read_file(base / meta);
        auto* entry = bank.find("model", model);
        installed = entry != nullptr;
        const auto index = installed ? size_t(entry - bank.entries.data()) : bank.entries.size();
        slot = mask_slot(mask, bank_hash(bytes), index);
    }

    void pickup(const fs::path& game, Logo logo) {
        apply_decls(bank, !installed);
        apply_atlas(bank, streams, !installed);
        for (const auto& map : pickup_maps(game)) {
            auto file = std::format("generated/buildgame/{}.mapresources", map);
            map_resources(bank.at("file", file).data, !installed);
            const auto& entities = bank.at("mapentities", std::string("maps/") + map);
            require(entities.data.find(std::string(material) + ".idasset") != Bytes::npos,
                    std::string("No pickup in ") + map);
        }
        if (installed) verify_model(game, bank, streams, logo);
        else add_model(bank, streams, logo);
    }

    void write(const fs::path& staged) {
        fs::create_directories(staged / "modarchives");
        const auto bytes = bank.encode();
        put(mask, slot, bank_hash(bytes));
        write_file(staged / resources, bytes);
        write_file(staged / streamdb, encode_streams(streams));
        write_file(staged / meta, mask);
    }

    void verify(const fs::path& staged, const fs::path& game, Logo logo) const {
        Banks actual(staged);
        require(actual.installed && actual.streams == streams && actual.mask == mask &&
                actual.bank.entries.size() == bank.entries.size(), "Staged bank index mismatch");
        for (size_t i = 0; i < bank.entries.size(); ++i) {
            const auto& expected = bank.entries[i];
            const auto& found = actual.bank.entries[i];
            const View a = expected.row, b = found.row;
            require(found.type == expected.type && found.name == expected.name && found.data == expected.data &&
                    a.substr(0, 32) == b.substr(0, 32) && a.substr(40, 16) == b.substr(40, 16) &&
                    a.substr(80) == b.substr(80), "Resource mismatch: " + expected.name);
        }
        actual.pickup(game, logo);
    }
};

struct TemporaryFolder {
    fs::path path;
    bool keep = false;

    explicit TemporaryFolder(const fs::path& parent) {
        path = parent / std::format(".archipelago-{}-{}", GetCurrentProcessId(), GetTickCount64());
        require(fs::create_directory(path), "Cannot create temporary staging directory");
    }

    ~TemporaryFolder() {
        std::error_code ignored;
        if (!keep) fs::remove_all(path, ignored);
    }

    void install(const fs::path& base) {
        const fs::path files[] = {streamdb, resources, meta};
        for (const auto& file : files)
            fs::copy_file(base / file, path / file.filename());
        size_t replaced = 0;
        try {
            for (const auto& file : files) {
                fs::rename(path / "new" / file, base / file);
                ++replaced;
            }
        } catch (...) {
            while (replaced) {
                const auto& file = files[--replaced];
                std::error_code error;
                fs::rename(path / file.filename(), base / file, error);
                if (error) keep = true;
            }
            if (keep) std::cerr << "Could not restore all banks. Backups are in " << path << '\n';
            throw;
        }
    }
};

void stage(const fs::path& game, const fs::path& marker, const fs::path& output) {
    const auto base = game / "base";
    const auto since = marker.empty() ? fs::file_time_type::min() : fs::last_write_time(marker);
    for (auto name : {resources, streamdb, meta}) {
        auto file = base / name;
        const auto hint = std::string(name) + ". Check modloader_log.txt and run Apply Mods.cmd again.";
        require(fs::is_regular_file(file) && fs::file_size(file), "Atlan did not generate " + hint);
        require(fs::last_write_time(file) >= since, "Atlan did not generate a fresh copy of " + hint);
    }
    check_registration(base, pickup_maps(game));
    const auto bytes = read_file(game / "ArchipelagoLogo.lwo");
    const Logo logo(bytes);
    Banks banks(base);
    banks.pickup(game, logo);
    if (banks.installed) return;

    if (!output.empty()) {
        auto relative = fs::relative(output, game);
        require(!fs::exists(output) && (relative.empty() || *relative.begin() == ".."),
                "Choose a new output folder outside the game");
        fs::create_directories(output.parent_path());
    }
    TemporaryFolder temp(output.empty() ? base : output.parent_path());
    const auto staged = temp.path / "new";
    banks.write(staged);
    banks.verify(staged, game, logo);
    if (output.empty()) {
        temp.install(base);
        std::cout << "Archipelago pickup installed.\n";
    } else {
        fs::rename(staged, output);
        std::cout << "Staged meta.resources and both common_mod banks in " << output << '\n';
    }
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        std::wstring exe(32768, L'\0');
        const auto length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
        atlan::require(length && length < exe.size(), "Cannot locate StageLogo.exe");
        exe.resize(length);
        atlan::fs::path marker, output;
        if (argc == 3 && std::wstring_view(argv[1]) == L"--since") marker = argv[2];
        else if (argc == 3 && std::wstring_view(argv[1]) == L"--output") output = atlan::fs::absolute(argv[2]);
        else if (argc != 1) throw std::runtime_error("Usage: StageLogo.exe [--since <marker> | --output <folder>]");
        stage(atlan::fs::path(exe).parent_path(), marker, output);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Cannot install the 3D pickup: " << error.what() << '\n';
        return 1;
    }
}
