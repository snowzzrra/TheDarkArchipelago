#include "engine.h"

#include <windows.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <optional>

namespace maykr {
namespace {
template<class T = Ptr> T& field(Ptr object, size_t offset = 0) {
    return *reinterpret_cast<T*>(object + offset);
}

template<class R, class... Args> R call(Ptr address, Args... args) {
    return reinterpret_cast<R(*)(Args...)>(address)(args...);
}

IMAGE_NT_HEADERS* pe_headers(Ptr image) {
    return reinterpret_cast<IMAGE_NT_HEADERS*>(image + field<IMAGE_DOS_HEADER>(image).e_lfanew);
}

Ptr method(Ptr object, unsigned offset) { return field(field(object), offset); }

class Text {
    Ptr image = reinterpret_cast<Ptr>(GetModuleHandleW(nullptr));
    size_t image_size = pe_headers(image)->OptionalHeader.SizeOfImage;
    Ptr start = nullptr;
    size_t length = 0;
    Ptr strings = nullptr;
    size_t strings_size = 0;
public:
    bool valid = true;

    Text() {
        auto headers = pe_headers(image);
        auto section = IMAGE_FIRST_SECTION(headers);
        for (int i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section) {
            const size_t offset = section->VirtualAddress;
            const size_t size = section->Misc.VirtualSize;
            if (offset + size > image_size) throw std::runtime_error("Invalid game section. No hooks installed.");
            if (!std::memcmp(section->Name, ".text", 6)) {
                start = image + offset;
                length = size;
            } else if (!std::memcmp(section->Name, ".rdata", 7)) {
                strings = image + offset;
                strings_size = size;
            }
        }
        if (!start) throw std::runtime_error("Missing game code section.");
    }

    Ptr relative(Ptr end) const {
        if (end > start + length) return nullptr;
        int displacement;
        std::memcpy(&displacement, end - 4, 4);
        const auto offset = end - image + displacement;
        return offset >= 0 && size_t(offset) < image_size ? image + offset : nullptr;
    }

    Ptr find(const char* name, std::string_view pattern, const char* decl = nullptr) {
        std::vector<int> bytes;
        while (!pattern.empty()) {
            auto token = pattern.substr(0, 2);
            int value = -1;
            if (token != "??") std::from_chars(token.data(), token.data() + 2, value, 16);
            bytes.push_back(value);
            pattern.remove_prefix(pattern.size() > 2 ? 3 : 2);
        }
        Ptr match = nullptr;
        auto pos = start;
        const auto limit = length < bytes.size() ? start : start + length - bytes.size() + 1;
        while (pos < limit) {
            pos = static_cast<Ptr>(std::memchr(pos, bytes[0], limit - pos));
            if (!pos) break;
            size_t i = 1;
            while (i < bytes.size() && (bytes[i] < 0 || pos[i] == bytes[i])) ++i;
            if (i == bytes.size() && decl) {
                const auto type = relative(pos + 7);
                const auto size = std::strlen(decl) + 1;
                if (!strings || !type || type < strings || size_t(type - strings) + size > strings_size ||
                    std::memcmp(type, decl, size)) i = 0;
            }
            if (i == bytes.size()) {
                if (match) {
                    log_line(std::format("Signature {} ambiguous.", name));
                    valid = false;
                    return nullptr;
                }
                match = pos;
            }
            ++pos;
        }
        if (!match) {
            log_line(std::format("Signature {} not found.", name));
            valid = false;
        } else {
            log_line(std::format("Signature {} found at RVA 0x{:X}.", name, match - image));
        }
        return match;
    }
};

std::string string_at(Ptr str) {
    const int n = field<int>(str, 8);
    return n > 0 && n < 512 && field(str) ? std::string(field<const char*>(str), n) : std::string{};
}

struct Stat { uint64_t hash; Ptr name; };

std::optional<Ptr> inventory_item(Ptr player, const std::string& name) {
    auto inventory = call<Ptr>(method(player, 0x1158), player);
    if (!inventory) return std::nullopt;
    const auto entries = field(inventory);
    const int count = field<int>(inventory, 8);
    if (!entries || count < 0 || count > 4096) return std::nullopt;
    for (int i = 0; i < count; ++i) {
        auto item = field(entries, i * 32 + 8);
        if (!item || !field(item, 0x48)) continue;
        const char* key = field<const char*>(field(item, 0x48), 8);
        if (key && name == key) return item;
    }
    return nullptr;
}

std::optional<bool> in_inventory(Ptr player, const std::string& name) {
    auto item = inventory_item(player, name);
    if (!item) return std::nullopt;
    return *item && field<int>(*item, 0x50) > 0;
}
}

bool supported_build() {
    const auto headers = pe_headers(reinterpret_cast<Ptr>(GetModuleHandleW(nullptr)));
    const auto stamp = headers->FileHeader.TimeDateStamp;
    const auto size = headers->OptionalHeader.SizeOfImage;
    const bool supported = stamp == 0x6b0de659 && size == 0xb8f3000;
    log_line(std::format("Game build {} (PE timestamp 0x{:X}, image size 0x{:X}).",
                         supported ? "Steam 27066359" : "unknown", stamp, size));
    return supported;
}

SaveCatalog find_save_catalog() {
    Text text;
    auto entry = text.find("enumerateSaves", "44 89 44 24 18 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 30 FF FF FF 48 81 EC D0 01 00 00");
    auto filter = text.find("savePrefix", "48 8B 15 ?? ?? ?? ?? 48 8D 4D 70 E8 ?? ?? ?? ?? 48 8D 15 ?? ?? ?? ?? 48 8D 4D 70 E8 ?? ?? ?? ?? 48 8D 4D 70 E8 ?? ?? ?? ?? 48 85 DB 74 0C");
    if (!text.valid || filter != entry + 0x2b7 || text.relative(filter + 7) != text.relative(entry + 0x33d))
        throw std::runtime_error("Unrecognized Steam save enumeration.");
    auto prefix = reinterpret_cast<const char**>(text.relative(filter + 7));
    if (!prefix || !*prefix || std::strcmp(*prefix, "GAME-"))
        throw std::runtime_error("Unexpected campaign save prefix.");
    return {entry, prefix};
}

Game::Game(const Catalog& catalog) : catalog(catalog) {
    Text text;
    auto first_slot = text.find("campaignSlots", "48 8D 15 ?? ?? ?? ?? 49 8B CE E8 ?? ?? ?? ?? 48 8B D8 48 85 DB 74 4B 48 8B 53 28", "AUTOSAVE1");
    physics_origin = text.find("physicsOrigin", "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 48 8B 71 28 48 8B D9 48 8B CE 48 8B FA 48 8B 06 FF 50 28 80 78 39 00");
    usable = text.find("prop_usable", "48 89 5C 24 10 57 48 83 EC 20 48 8B DA 48 8B F9 48 85 D2 0F 84 ?? ?? ?? ?? 80 B9 F9 08 00 00 00 7D 23");
    can_touch = text.find("prop_allowed", "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 48 8B 81 A8 00 00 00 48 8B F1 48 8B CA 48 8B DA 4C 8B 38");
    entity_origin = text.find("entityOrigin", "48 89 5C 24 10 57 48 83 EC 20 48 8B 41 40 48 8B F9 48 8B DA 48 8B 48 10 48 85 C9 74 3C 48 83 79 28 00 74 35 48 8B 01");
    marker_state = text.find("markerState", "48 89 5C 24 08 57 48 83 EC 20 8B FA 48 8B D9 3B 91 64 03 00 00 74");
    auto commands_match = text.find("register", "48 8B 0D ?? ?? ?? ?? 4C 8D 0D ?? ?? ?? ?? 33 FF 4C 8D 05 ?? ?? ?? ?? 89 7C 24 28 48 8D 15 ?? ?? ?? ?? 48 89 7C 24 20 48 8B 01 FF 50 18");
    dispatch = text.find("execute", "40 53 56 57 B8 40 20 00 00 E8 ?? ?? ?? ?? 48 2B E0 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 84 24 30 20 00 00 48 8B 01 48 8B F9 48 8D 4C 24 20 49 8B F0 48 8B 58 78");
    execute_args = text.find("executeArgs", "40 55 53 41 55 48 8D 6C 24 B9 48 81 EC F0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 1F 8B 02 4C 8B EA 4C 89 45 B7 48 8B D9 85 C0");
    pump = text.find("pump", "48 89 5C 24 08 57 48 83 EC 20 48 8B DA 4C 8B C2 33 D2 48 8B F9 E8 ?? ?? ?? ?? 4C 8B C3 BA 01 00 00 00 48 8B CF 48 8B 5C 24 30 48 83 C4 20 5F E9 ?? ?? ?? ?? CC CC CC CC CC CC CC CC CC CC CC CC 40 53 57 41 54 41 55");
    auto path = text.find("mapPath", "48 83 EC 28 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 85 C0 74 ?? 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B C8 48 8B 10 FF 92 A8 00 00 00 48 8B D0 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ??");
    auto viewport = text.find("hudViewport", "FF 92 D8 02 00 00 48 8B 0D ?? ?? ?? ?? 66 44 0F 6E D0 48 8B 01 45 0F 5B D2 F3 44 0F 59 D6 FF 90 E0 02 00 00");
    auto draw = text.find("drawText", "F3 0F 5C D8 E8 ?? ?? ?? ?? 4C 8B 4D C8 41 0F 28 D0 49 8B 8E D8 00 00 00 41 0F 28 CA F3 44 0F 11 64 24 30 C6 44 24 28 01 48 89 74 24 20 E8 ?? ?? ?? ?? 48 8D 4D C8");
    auto overlay_match = text.find("overlay", "49 8B 8E D8 00 00 00 E8 ?? ?? ?? ?? 49 8B CE E8 ?? ?? ?? ?? 4C 8B AC 24 18 02 00 00 48 8B BC 24 50 02 00 00");
    auto slot = text.find("save", "48 8B 0D ?? ?? ?? ?? 48 8D 54 24 20 E8 ?? ?? ?? ?? 8B 54 24 20 48 8B 8B 40 16 00 00 E8 ?? ?? ?? ?? 48 8B D8 48 85 C0 75 ?? 48 8D 15 ?? ?? ?? ?? 48 8B CF");
    auto menu = text.find("menu", "48 8B 0D ?? ?? ?? ?? 48 81 C1 40 13 00 00 E8 ?? ?? ?? ?? 48 89 86 80 02 00 00 48 8D 1D");
    auto launch_type_match = text.find("launchType", "4C 8D 05 ?? ?? ?? ?? 49 8D 43 D8 49 89 43 C0 48 8D 15 ?? ?? ?? ?? 49 89 4B B8 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D 05", "idDeclMapLaunchOptions");
    auto new_game_match = text.find("newGame", "48 8B 97 48 01 00 00 45 33 C9 44 8B C6 48 8B C8 48 8B 92 80 00 00 00 E8 ?? ?? ?? ?? 48 8B 44 24 20");
    auto continue_game = text.find("continue", "40 53 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 48 8B C8 E8 ?? ?? ?? ?? 84 C0 75 06 48 83 C4 20 5B C3 E8 ?? ?? ?? ?? 8B 93 48 01 00 00 48 8B C8 E8");
    continue_slot = text.find("continueSlot", "40 56 48 83 EC 20 48 8B F1 E8 ?? ?? ?? ?? 48 8B C8 E8 ?? ?? ?? ?? 84 C0 75 06 48 83 C4 20 5E C3 48 89 5C 24 30 E8 ?? ?? ?? ?? 4C 8B 86 48 01 00 00 48 8D 54 24 40 48 8B C8 E8");
    chapter_tile = text.find("chapterTile", "40 55 41 57 48 8D AC 24 88 3F FF FF B8 78 C1 00 00 E8 ?? ?? ?? ?? 48 2B E0 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 50 C0 00 00");
    chapter_details = text.find("chapterDetails", "40 55 57 48 8D AC 24 98 3F FF FF B8 68 C1 00 00 E8 ?? ?? ?? ?? 48 2B E0 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 40 C0 00 00");
    chapter_button = text.find("chapterButton", "4C 8B DC 55 56 49 8D AB 88 FB FF FF 48 81 EC 68 05 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 20 04 00 00");
    end_button = text.find("endButton", "40 53 55 56 57 41 55 41 57 48 81 EC 28 03 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 84 24 10 03 00 00 8B BC 24 80 03 00 00");
    map_change = text.find("mapChange", "40 55 56 57 48 8D AC 24 70 EA FF FF B8 90 16 00 00 E8 ?? ?? ?? ?? 48 2B E0 48 8B 05");
    map_failed = text.find("mapFailed", "40 53 48 83 EC 50 48 8B D9 E8 ?? ?? ?? ?? 48 8B C8 E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? 83 78 08 00 0F 84 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 45 33 C9 48 89 6C 24 60 BD 01 00 00 00");
    auto replay_match = text.find("replay", "E8 ?? ?? ?? ?? 48 85 C0 75 28 4D 85 F6 0F 84 ?? ?? ?? ?? 4D 8B 86 D8 00 00 00 48 8B CB 48 8B 97 48 01 00 00 E8 ?? ?? ?? ?? 48 85 C0 0F 84 ?? ?? ?? ?? 80 78 38 01");
    auto tutorials_match = text.find("tutorials", "48 8B 05 ?? ?? ?? ?? 48 8B F9 83 78 08 00 75 16 48 8B 41 08 48 85 C0 74 0D 80 B8 40 01 00 00 00");
    inventory = text.find("inventory", "40 53 57 41 55 48 81 EC A0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 84 24 80 00 00 00 48 8B 01 0F B6 FA 88 54 24 51");
    auto inventory_type_match = text.find("inventoryType", "E8 ?? ?? ?? ?? 48 85 DB 0F 84 ?? ?? ?? ?? 41 B8 01 00 00 00 48 8B D3 48 8B C8 E8 ?? ?? ?? ?? 48 8B F0 48 85 C0 0F 84 ?? ?? ?? ?? 4C 8B");
    auto save_menu = text.find("saveMenu", "48 8B 1D ?? ?? ?? ?? 8B 54 24 38 48 8B CB E8 ?? ?? ?? ?? 8B 54 24 38 48 8B CB 48 8B F8 E8 ?? ?? ?? ?? 48 85 FF 74 ?? 48 85 C0 74 ?? 48 63 0F 85 C9 78 ?? 3B 48 08 7D ?? 48 8D 1C 49 48 C1 E3 06 48 03 18 48 8B CB E8 ?? ?? ?? ??");
    tutorials_enabled = text.find("tutorialOption", "40 57 48 83 EC 50 48 8B F9 48 8B 0D ?? ?? ?? ?? 48 85 C9 0F 84 ?? ?? ?? ?? 48 8B 01 FF 50 48 83 F8 02");
    settings_view = text.find("settingsView", "48 83 EC 28 4C 8B 41 28 4D 85 C0 74 05 4D 8B 40 08 90 4D 8B 80 90 01 00 00 4D 85 C0 74 26 41 8B 40 04 90 85 C0 74 1D");
    auto settings = text.find("settingsGame", "C6 43 15 01 48 8D 05 ?? ?? ?? ?? 48 89 03 33 FF C7 43 28 01 01 01 00 4C 8B C3 C7 43 2C 01 01 00 01");
    paragraphs = text.find("paragraphs", "48 89 5C 24 08 57 48 83 EC 20 48 8B DA 48 8B F9 48 8B 15 ?? ?? ?? ?? 48 8D 4C 24 40 48 8B 12 E8 ?? ?? ?? ?? 4C 8B C3 48 8D 54 24 40");
    localized = text.find("localized", "40 53 55 56 57 48 81 EC 88 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 44 24 60 48 8B F1 49 63 E9 48 8B 0D ?? ?? ?? ?? 49 8B D8 48 8B FA 83 79 08 00 74 1E 48 8D 15 ?? ?? ?? ?? 48 8D 4C 24 20 E8 ?? ?? ?? ??");
    noclip = text.find("noclip", "48 89 5C 24 08 57 48 83 EC 20 48 8B 02 48 8B CA 48 8B DA FF 90 90 03 00 00 48 8B C8 E8 ?? ?? ?? ?? 48 8B F8 48 85 C0 74 ?? 80 B8 C8 08 00 00 00");
    if constexpr (MAYKR_PLAYTEST)
        clear_inhibits = text.find("clearInhibits", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 B2 01 48 8B F9 E8 ?? ?? ?? ?? 33 ED BB 01 00 00 00 84 C0 0F B6 D3 48 8B CF 0F 45 EB E8 ?? ?? ?? ?? 4C 63 47 50");
    logic = text.find("logic", "40 57 B8 40 40 00 00 E8 ?? ?? ?? ?? 48 2B E0 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 84 24 30 40 00 00 48 8B 05 ?? ?? ?? ?? 49 8B F8 83 78 08 00 0F 84 ?? ?? ?? ??");
    auto pin_index_match = text.find("pin", "49 8B 08 48 89 9C 24 50 40 00 00 E8 ?? ?? ?? ?? 0F B7 57 0C 41 B8 02 00 00 00 48 8B C8 48 8B D8 E8 ?? ?? ?? ?? 0F B7 C8 48 8D 14 89");
    auto pin_value_match = text.find("pinValue", "48 8B 0F 48 8D 53 0C E8 ?? ?? ?? ?? 83 78 08 00 74 ?? 48 8B 0D ?? ?? ?? ?? 4C 8B 00 48 8B 11 48 8D 4C 24 20 48 8B 5A 48");
    give = text.find("give", "40 53 55 56 41 54 48 81 EC 88 00 00 00 48 8B 01 49 8B F0 48 8B DA 4C 8B E1 FF 90 D0 0E 00 00");
    constexpr auto decl_pattern = "4C 8D 05 ?? ?? ?? ?? 49 8D 43 D8 49 89 43 C0 48 8D 15 ?? ?? ?? ?? 49 89 4B B8 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 30 C4 04 00";
    auto perk_type_match = text.find("perks", decl_pattern, "idDeclPerk");
    auto status = text.find("statusEffect", decl_pattern, "idDeclStatusEffect");
    auto projectile = text.find("projectile", decl_pattern, "idDeclProjectile");
    auto shield_throw = text.find("shieldThrow", decl_pattern, "idDeclAbility_ShieldThrow");
    auto damage = text.find("damage", decl_pattern, "idDeclDamage");
    auto prop_item = text.find("propItem", decl_pattern, "idDeclProp_ItemPickupComponent");
    auto marker = text.find("automapProperties", decl_pattern, "idDeclAutomapProperties");
    init_use = text.find("initUse", "41 57 48 83 EC 40 48 8B 81 A8 00 00 00 4C 8B F9 48 85 C0 0F 84 ?? ?? ?? ?? 48 89 5C 24 58 48 8B 18 4C 89 6C 24 28 4C 8B A9 00 09 00 00");
    auto hud = text.find("showHud", "48 8B CD E8 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? 39 78 08 0F 84 ?? ?? ?? ?? 48 89 5C 24 50 48 89 74 24 60 4C 89 74 24 28");
    auto entity = text.find("entityDef", "4C 8D 05 ?? ?? ?? ?? 48 8D 44 24 40 C7 44 24 54 01 00 00 00 48 89 44 24 28 48 8D 15 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? C7 44 24 58 01 00 00 00 48 8D 0D ?? ?? ?? ??", "idDeclEntityDef");
    spawn_entity = text.find("spawnEntity", "40 55 53 56 41 54 41 57 48 8D AC 24 40 FF FF FF 48 81 EC C0 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 B0 00 00 00 48 8B 41 10");
    gain_status = text.find("gainStatus", "40 53 48 83 EC 20 48 83 79 20 00 48 8B D9 75 11 48 8D 0D ?? ?? ?? ?? 48 83 C4 20 5B E9");
    notarget = text.find("notarget", "8B 41 20 4C 8B C2 83 F8 FF 75 11 0F B6 8A E8 81 03 00 C0 E9 05 F6 D1 80 E1 01");
    auto suicide = text.find("aiSuicide", "48 8D 15 ?? ?? ?? ?? 48 89 44 24 60 48 8B CF 48 8D 44 24 70 C7 44 24 30 00 00 00 00 48 89 44 24 28 48 8D 44 24 58 48 89 44 24 20");
    post_event = text.find("postEvent", "48 83 EC 48 48 8B 44 24 78 48 89 44 24 38 48 8B 44 24 70 48 89 44 24 30 4C 89 4C 24 28 44 8B 8C 24 80 00 00 00 C7 44 24 20 03 00 00 00");
    auto stats = text.find("walletStats", "48 8B 81 A8 00 00 00 48 8B DA 48 85 C0 74 60 8B 51 18 48 8B 08 E8 ?? ?? ?? ?? 48 85 C0 74 50 48 8B 40 08");
    auto find_decl_match = text.find("findDecl", "41 B8 01 00 00 00 48 8B D3 48 8B C8 E8 ?? ?? ?? ?? 48 8B F0 48 85 C0 0F 84 ?? ?? ?? ?? 4C 8B C0 49 8B D4");
    auto perk = text.find("addPerk", "48 8B 17 48 8B CB E8 ?? ?? ?? ?? 88 06 45 33 C9 48 8B 17 45 33 C0 C6 44 24 28 00 48 8B CB C6 44 24 20 00 E8 ?? ?? ?? ??");
    auto activate_perk_match = text.find("activatePerk", "48 8B 17 45 33 C9 C6 44 24 30 01 41 B0 01 C6 44 24 28 00 48 8B CB C6 44 24 20 00 E8 ?? ?? ?? ??");
    auto stat_id_match = text.find("statId", "48 8D 15 ?? ?? ?? ?? 48 8D 4D E7 48 89 45 EF E8 ?? ?? ?? ?? 48 8B 45 E7 48 8D 55 D7 45 33 C9 48 89 45 D7 48 8B 45 EF");
    auto balance_match = text.find("balance", "48 8B 47 08 48 89 44 24 38 E8 ?? ?? ?? ?? 41 8B 4C 1E 14 2B C8 03 F1");
    auto credit_match = text.find("credit", "48 89 4C 24 58 48 8D 54 24 50 49 8B CF 48 89 44 24 50 E8 ?? ?? ?? ?? 49 8B 44 24 08 FF C5");
    quest_system = text.find("quests", "48 83 EC 28 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 85 C0 75 05 48 83 C4 28 C3 48 05 10 1A 00 00 48 83 C4 28 C3");
    unlock = text.find("unlock", "48 89 5C 24 18 56 48 83 EC 20 48 8B D9 0F B6 F2 8B 49 10 83 F9 04 0F 84 ?? ?? ?? ?? 48 89 7C 24 38 33 FF 83 F9 01 7F ?? 8B 43 14");
    auto sigils = text.find("sigilLimit", "40 53 48 83 EC 20 48 8B 05 ?? ?? ?? ?? 48 85 C0 74 7E 83 B8 EC 14 00 00 04 75 75 E8 ?? ?? ?? ??");
    active_perk = text.find("activePerk", "4C 8B C2 48 85 D2 74 2B 48 63 51 78 33 C0 85 D2 7E 21 48 8B 49 70");
    auto life_item_match = text.find("life", "48 83 EC 28 48 8B 05 ?? ?? ?? ?? 83 78 08 00 7E ?? E8 ?? ?? ?? ?? 48 85 C0 74 ?? 48 8B C8 48 83 C4 28 E9 ?? ?? ?? ?? 33 C0");
    add_life = text.find("addLife", "48 89 5C 24 10 48 89 6C 24 18 56 48 83 EC 20 48 8B 41 38 48 8B D9 41 0F B6 E8 8B F2 48 8B 08 48 8B 01 FF 90 C0 04 00 00");
    player_killed = text.find("playerKilled", "48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 55 41 56 41 57 48 8B EC 48 83 EC 70 48 8B 81 A8 00 00 00 48 8B F9 C6 81 C3 2D 00 00 01");
    can_revive = text.find("canRevive", "48 89 5C 24 10 48 89 6C 24 18 56 57 41 54 41 56 41 57 48 83 EC 20 48 8B 41 38 48 8B E9 45 0F B6 E0 4C 8B FA 4C 8B 30 49 8B CE 49 8B 06 FF 90 C0 04 00 00");
    pickup = text.find("pickup", "40 55 53 56 57 41 54 41 55 41 57 48 8D AC 24 30 FF FF FF 48 81 EC D0 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 C8 00 00 00 48 8B 81 A8 00 00 00 4C 8B E2");
    absorb_damage = text.find("absorbDamage", "48 8B C4 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 B8 48 81 EC 48 01 00 00 0F 29 70 A8 0F 29 78 98 44 0F 29 40 88");
    charge_target = text.find("chargeTarget", "48 89 5C 24 20 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 E0 BF FF FF B8 20 41 00 00 E8 ?? ?? ?? ?? 48 2B E0 0F 29 B4 24 10 41 00 00");
    auto ai_match = text.find("chargeAI", "48 8B CB E8 ?? ?? ?? ?? 84 C0 74 0D F6 86 B0 00 00 00 40 0F 85 ?? ?? ?? ?? F6 86 B0 00 00 00 04 0F 85 ?? ?? ?? ?? 48 8B CB E8 ?? ?? ?? ?? 84 C0");
    auto graph = text.find("logicDescriptors", "48 8B 05 ?? ?? ?? ?? 33 F6 83 78 08 01 0F 85 ?? ?? ?? ?? 80 7C 24 20 01 49 8B CF 75 07 E8 ?? ?? ?? ?? EB 05 E8 ?? ?? ?? ?? 4C 8B F8 48 85 C0");
    auto payout = text.find("purchase", "48 85 C0 74 1B 45 38 7E 58 4C 8D 80 B0 00 00 00 48 8B 57 08 49 8B 0E 41 0F 94 C1 E8 ?? ?? ?? ??");
    purchase = text.find("payStep", "40 55 57 41 56 48 8D AC 24 E0 FE FF FF 48 81 EC 20 02 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 00 01 00 00 48 8B F9 48 89 4C 24 38 48 8B 49 08 E8 ?? ?? ?? ?? 4C 8B F0");
    armory_rows = text.find("armoryRows", "48 89 5C 24 20 55 57 41 54 41 55 41 57 48 8D AC 24 B0 F4 FF FF 48 81 EC 50 0C 00");
    auto index = text.find("armoryIndex", "49 8B 57 28 4C 8D 4C 24 30 48 89 85 80 00 00 00 48 8D 8D 80 00 00 00 48 8B 05 ?? ?? ?? ?? FF D0 83 F8 FF 74 0C 4C 63 D0 4D 03 57");
    upgrade_button = text.find("upgradeButton", "48 8B C4 57 48 81 EC 80 00 00 00 48 89 58 08 48 8D 50 A8 48 8B D9 48 89 68 F0");
    upgrade_panel = text.find("upgradePanel", "48 8B C4 48 89 48 08 55 41 54 48 8D A8 08 FF FF FF 48 81 EC E8 01 00 00 48 89 70 E8");
    auto panel = text.find("panelQuest", "48 8B 92 D0 01 00 00 48 8B C8 48 8B 12 E8 ?? ?? ?? ?? 48 89 45 90 48 8B F0 49 C7 C4");
    auto strings = text.find("strings", "4C 8D 05 ?? ?? ?? ?? 49 8D 43 D8 49 89 43 C0 48 8D 15 ?? ?? ?? ?? 49 89 4B B8 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 10 C4 04 00", "idDeclString");
    auto payer = text.find("questPlayer", "48 8B 0F E8 ?? ?? ?? ?? 4C 8B F8 8B F3 41 39 9E A0 00 00 00 7E 50 48 8B FB 49 8B 4D 00");
    auto mode = text.find("difficulty", "48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 4C 8B 15 ?? ?? ?? ?? 4C 8D 4C 24 38 44 8B 83 20 01 00 00");
    projectile_speed = text.find("projectileSpeed", "48 89 5C 24 08 57 48 83 EC 20 48 8B 05 ?? ?? ?? ?? 0F 57 C9 48 8B FA 48 8B D9 F3 0F 10 40 0C 0F 2F C1 77 66 E8 ?? ?? ?? ?? F3 0F 10 40 38");
    find_status = text.find("findStatus", "48 63 41 28 85 C0 7E 24 48 8B 49 20 4C 8B C8 45 33 C0 48 8B 01 48 85 C0 74 06 48 39 50 68 74 0E");
    auto managed = text.find("spawnHandle", "49 8D 4F 38 48 8B D7 E8 ?? ?? ?? ?? 48 8B CF 41 BC FF FF FF FF E8 ?? ?? ?? ?? 84 C0 74 1D");
    auto launch = text.find("launchTarget", "48 8B 15 ?? ?? ?? ?? 48 8B F8 48 8B 08 48 8B 99 E8 14 00 00 48 8D 4D 10 E8 ?? ?? ?? ?? 48 8D 45 10");
    if (!text.valid) throw std::runtime_error("Signature check failed. No hooks installed.");

    auto relative = [&](Ptr end) {
        auto target = text.relative(end);
        if (!target) throw std::runtime_error("Invalid relative address. No hooks installed.");
        return target;
    };
    armory_return = index + 32;
    perk_index = field(relative(index + 30));
    panel_return = panel + 18;
    panel_quest = relative(panel_return);
    string_type = relative(strings + 33);
    campaign_slots = first_slot - 0xfc;
    if (field<uint32_t>(campaign_slots) != 0x245c8948 ||
        field<uint32_t>(campaign_slots, 0xd0) != 0x30716348 ||
        field<uint32_t>(campaign_slots, 0x19f) != 0x28408b48)
        throw std::runtime_error("Unrecognized campaign slot list.");
    commands = relative(commands_match + 7);
    world = relative(path + 11);
    console_print = relative(path + 60);
    render_system = relative(viewport + 13);
    draw_string = relative(draw + 50);
    overlay_return = overlay_match + 12;
    overlay = relative(overlay_return);
    user_system = relative(slot + 7);
    local_user = relative(slot + 17);
    active_slot = relative(slot + 33);
    menu_system = relative(menu + 7);
    details = relative(menu + 19);
    launch_type = relative(launch_type_match + 33);
    new_game_return = new_game_match + 28;
    new_game = relative(new_game_return);
    continue_check = continue_game + 22;
    slot_check = continue_slot + 22;
    can_continue = relative(continue_check);
    resume = relative(continue_game + 51);
    get_campaign_menu = relative(continue_game + 14);
    if (relative(slot_check) != can_continue || relative(continue_slot + 0x9e) != resume ||
        relative(continue_slot + 14) != get_campaign_menu)
        throw std::runtime_error("Unrecognized Continue command.");
    replay_return = replay_match + 5;
    replay_fallback = replay_return + 36;
    lookup = relative(replay_return);
    tutorials = relative(tutorials_match + 7);
    inventory_type = relative(inventory_type_match + 5);
    save_system = relative(save_menu + 7);
    save_list = relative(save_menu + 34);
    save_map = relative(save_menu + 75);
    if (relative(save_menu + 19) != active_slot) throw std::runtime_error("Unrecognized save selector.");
    intern = relative(localized + 0x45);
    settings_type = relative(settings + 11);
    is_ai = relative(ai_match + 8);
    find_graph = relative(graph + 34);
    load_graph = relative(graph + 41);
    pin_index = relative(pin_index_match + 37);
    pin_value = relative(pin_value_match + 12);
    perk_type = relative(perk_type_match + 33);
    entity_type = relative(entity + 54);
    throw_type = relative(shield_throw + 33);
    damage_type = relative(damage + 33);
    pickup_type = relative(prop_item + 33);
    marker_type = relative(marker + 33);
    show_hud = relative(hud + 15);
    status_type = relative(status + 33);
    projectile_type = relative(projectile + 33);
    speed_settings = relative(projectile_speed + 41);
    set_entity = relative(managed + 12);
    empty_string = relative(launch + 7);
    ai_event = relative(suicide + 7);
    find_decl = relative(find_decl_match + 17);
    owns_perk = relative(perk + 11);
    add_perk = relative(perk + 40);
    activate_perk = relative(activate_perk_match + 32);
    stat_id = relative(stat_id_match + 20);
    balance = relative(balance_match + 14);
    if (stats != balance + 6) throw std::runtime_error("Unrecognized wallet reader.");
    slot_stats = relative(balance + 0x20);
    stat_record = relative(balance + 0x5f);
    credit = relative(credit_match + 23);
    difficulty = relative(mode + 12);
    purchase_step = relative(purchase + 54);
    quest_player = relative(payer + 8);
    purchase_return = payout + 32;
    reward_user = relative(purchase_return);
    life_item = relative(life_item_match + 22);
    if (std::memcmp(sigils + 0x90, "\x48\x8b\x05", 3) || std::memcmp(sigils + 0x97, "\x8b\x40\x08", 3))
        throw std::runtime_error("Unrecognized Life Sigil limit.");
    sigil_setting = relative(sigils + 0x97);
}

void Game::prepare_pickups(const Campaign& campaign) {
    randomize_keys = campaign.room.options.at("add_secret_keys_to_pool").get<bool>();
    auto replay = std::make_shared<std::set<std::string_view>>();
    for (const auto& [id, graph] : catalog.replay_graphs)
        if (campaign.progress.local.contains(id)) replay->insert(graph);
    replay_graphs.store(std::move(replay));
}

Ptr Game::graph_descriptor(Ptr decls, Ptr (*lookup)(Ptr)) const {
    // the descriptor key uses decl names, so an edited graph can still load vanilla bytecode
    for (int i = 0; i < 8; ++i) {
        auto decl = field(decls, i * sizeof(Ptr));
        const auto path = decl ? field<const char*>(decl, 8) : nullptr;
        if (!path) continue;
        const std::string_view name = path;
        // the vanilla inventory branches can skip an interaction only after its AP check
        if (auto replay = replay_graphs.load(); replay && replay->contains(name)) {
            const auto descriptor = lookup(decls);
            log_line(std::format("Collected pickup, vanilla descriptor {}: {}", descriptor ? "found" : "missing", name));
            return descriptor;
        }
        if (name == "gameplay/level_transition" || name == "gameplay/progression/mobile_armament_pod_class" ||
            std::ranges::any_of(catalog.map_prefixes, [name](const auto& prefix) { return name.starts_with(prefix); }) ||
            name.starts_with("maps/prefabs/gameplay/progression/mobile_armament_pod/") ||
            name.starts_with("maps/prefabs/gameplay/progression/gold_large/") ||
            (randomize_keys && name.starts_with("maps/prefabs/gameplay/keycards/secret_key/"))) {
            if (name.ends_with("/objective_info_logic_quest") || name.ends_with("/objective_info_logic_1") ||
                name.ends_with("/game_info_logic_starting_area") || name.ends_with("/___logic_mobile_armament_pod______"))
                log_line(std::format("Compiling logic from decl: {}", name));
            return nullptr;
        }
    }
    return lookup(decls);
}

bool Game::accepts(Ptr instance) const {
    return instance && instance == field(commands) && field(instance, 0x10) &&
           method(instance, 0x40) == dispatch && method(instance, 0x58) == pump;
}

void Game::register_commands(Ptr instance, Command handler) {
    if (system == instance) return;
    system = instance;
    const int mode = call<int>(method(system, 8), system);
    for (int m : {0, 1}) {
        call<void>(method(system, 0x10), system, m);
        for (const char* name : {"tda_check", "tda_mastery", "tda_finish", "tda_exit"})
            call<void>(method(system, 0x18), system, name, handler, "The Dark Archipelago", nullptr, 2);
        for (const char* name : playtest_commands)
            call<void>(method(system, 0x18), system, name, handler, "Archipelago playtest", nullptr, 2);
    }
    call<void>(method(system, 0x10), system, mode);
    log_line("Registered campaign commands in modes 0 and 1.");
}

std::string Game::purchase_command(Ptr quest, Ptr reward) const {
    if (!quest || !reward) return {};
    auto library = field(reward, 0xb8);
    const auto name = library ? field<const char*>(library, 8) : nullptr;
    if (!name || std::string_view(name) != "archipelago/receipts") return {};
    // idQuestStepPurchaseable stores the identifier at +50 and the reward at +B0
    auto command = "tda_buy " + string_at(quest + 0x90) + " " + string_at(reward - 0x60);
    return catalog.checks.contains({0, command}) ? command : std::string{};
}

std::string Game::identify_purchase(Ptr request, Ptr& actor) const {
    auto step = call<Ptr>(purchase_step, field(request, 8));
    auto system = field(request);
    if (!step || !system || !field(system)) return {};
    const int count = field<int>(system, 8);
    if (count < 1 || count > 65536) return {};
    for (int i = 0; i < count; ++i) {
        auto quest = field(system) + i * 0xc8;
        if (field(quest, 0xb8) == field(request, 0x18)) {
            actor = call<Ptr>(quest_player, system);
            return purchase_command(field(quest, 8), step + 0xb0);
        }
    }
    return {};
}

std::optional<bool> Game::purchased(const Price& price) const {
    const auto list = quest_list();
    if (!list) return {};
    for (int i = 0; i < field<int>(list, 8); ++i) {
        const auto quest = field(list) + i * 0xc8;
        if (!field(quest, 8) || string_at(field(quest, 8) + 0x90) != price.quest) continue;
        const auto steps = field(quest, 0x18);
        const int count = field<int>(quest, 0x20);
        if (!steps || count < 1 || count > 256) return {};
        for (int j = 0; j < count; ++j) {
            const auto step = steps + j * 0x80;
            if (!field(step, 8)) continue;
            const auto definition = call<Ptr>(purchase_step, field(step, 8));
            if (definition && string_at(definition + 0x50) == price.step)
                return field<unsigned char>(step, 0x5b) == 1;
        }
    }
    return {};
}

namespace {
Ptr widget_model(Ptr widget) {
    auto handle = field(widget, 0x70);
    return handle ? field(handle, 8) : nullptr;
}
}

int Game::menu_chapter(Ptr widget, bool details) const {
    auto model = widget_model(widget);
    if (!model) return 0;
    // the tile holds a map path and the details screen holds a mapInfo decl
    auto value = field(model, details ? 0x1d0 : 0x710);
    if (!value || !field(value)) return 0;
    const auto path = details ? field<const char*>(field(value), 8) : field<const char*>(value);
    if (!path || strnlen_s(path, 512) == 512) return 0;
    if (details) {
        for (const auto& [n, ch] : catalog.chapters)
            if (ch.map_info == path) return n;
        return catalog.chapter(path);
    }
    const auto start = field(model, 0x748);
    const auto checkpoint = start ? field<const char*>(start) : nullptr;
    return catalog.chapter(path, checkpoint ? checkpoint : "");
}

bool Game::shop_view(Ptr widget, size_t offset) const {
    auto model = widget_model(widget);
    return model && field(model, offset) && *field(model, offset);
}

bool Game::unpaid_perk(Ptr perk) const {
    if (!perk || !field(perk, 8)) return false;
    const std::string_view name = field<const char*>(perk, 8);
    auto found = catalog.weapon_purchases.find(name.substr(0, name.find('$')));
    if (found == catalog.weapon_purchases.end()) return false;
    return purchased(catalog.prices.at(found->second)) == false;
}

std::optional<bool> Game::upgrade_owned(Ptr quest) const {
    if (!quest) return {};
    auto found = catalog.upgrade_perks.find(string_at(quest + 0x90));
    if (found == catalog.upgrade_perks.end()) return {};
    auto system = quest_list();
    auto actor = system ? call<Ptr>(quest_player, system) : nullptr;
    if (!actor) return {};
    auto perk = call<Ptr>(find_decl, perk_type, found->second.c_str(), 1);
    if (!perk) return {};
    return call<bool>(owns_perk, actor + 0x1dd0, perk);
}

std::optional<bool> Game::button_owned(Ptr widget) const {
    auto child = widget_model(widget);
    auto parent = child ? field(child, 0x190) : nullptr;
    auto model = parent ? field(parent, 8) : nullptr;
    return model ? upgrade_owned(field(model, 0x5b0)) : std::nullopt;
}

int Game::slot_stat(Ptr actor, const std::string& name) const {
    if (!actor) return -1;
    Stat stat{};
    call<void>(stat_id, &stat, name.c_str());
    return stat.hash && stat.name ? call<int>(balance, actor, &stat) : -1;
}

Counts Game::shrine_stats() const {
    Counts stats;
    auto system = quest_list();
    auto actor = system ? call<Ptr>(quest_player, system) : nullptr;
    for (const auto& [id, price] : catalog.prices) {
        if (price.weapon_stat.empty()) continue;
        for (auto key : {&price.stat, &price.weapon_stat}) {
            if (!stats.contains(*key)) stats.emplace(*key, slot_stat(actor, *key));
        }
    }
    return stats;
}

#include "pickups.inl"

std::string Game::pickup_command(Ptr prop, int chapter) const {
    auto it = catalog.chapters.find(chapter);
    if (!prop || it == catalog.chapters.end() || it->second.pickups.empty()) return {};
    const auto name = call<const char*>(method(prop, 0x100), prop);
    if (!name || strnlen_s(name, 512) == 512 || !it->second.pickups.contains(name)) return {};
    if (!randomize_keys && catalog.key_props.contains(name)) return {};
    return std::string("tda_check ") + name;
}

void Game::prepare_key(Ptr prop) const {
    if (!randomize_keys || !prop) return;
    const auto component = field(prop, 0x900);
    const auto type = component ? field<const char*>(component, 8) : nullptr;
    if (!type || std::strcmp(type, "propitem/keycard/secret")) return;
    const auto data = field(prop, 0x40);
    const auto name = data ? field<const char*>(data, 0x40) : nullptr;
    if (!name || !catalog.key_props.contains(name)) return;
    auto check = call<Ptr>(find_decl, pickup_type, "propitem/archipelago/check", 1);
    auto marker = call<Ptr>(find_decl, marker_type, "archipelago/pickup", 1);
    if (!check || !marker) throw std::runtime_error("Missing Secret Key pickup resources.");
    field(prop, 0x900) = check;
    field(prop, 0x108) = marker;
    log_line("Secret Key pickup set to Archipelago.");
}

void Game::set_sigil_limit(int limit) {
    auto setting = field(sigil_setting);
    if (setting != active_sigil_setting) active_sigil_setting = nullptr;
    if (!setting) return;
    auto& current = field<int>(setting, 8);
    if (active_sigil_setting && current != applied_sigils) active_sigil_setting = nullptr;
    if (!limit || current <= 0) {
        if (active_sigil_setting) current = saved_sigils;
        active_sigil_setting = nullptr;
        return;
    }
    if (!active_sigil_setting) saved_sigils = current;
    active_sigil_setting = setting;
    current = applied_sigils = limit;
}

void Game::configure_shield(bool slayer, bool block, bool enabled, bool slam) {
    unguarded = slayer && !block ? field(player, 0x369e0) : nullptr;
    if (enabled == throw_enabled && slam == slam_enabled && (map == throw_map || (enabled && slam))) return;
    auto ability = call<Ptr>(find_decl, throw_type, "ability_shieldthrow", 1);
    auto harmless = call<Ptr>(find_decl, damage_type, "damage/archipelago/return", 1);
    auto kill = call<Ptr>(find_decl, damage_type, "damage/shield/impact_insta_kill", 1);
    auto trace = call<Ptr>(find_decl, damage_type, "damage/shield/early_recall_cylindrical", 1);
    if (!ability || !harmless || !kill || !trace) throw std::runtime_error("Missing Shield Throw resources.");

    // fodder, passthrough and recall bypass the material interaction table
    auto& fodder = field(ability, 0x510 + 0x100);
    auto& passthrough = field(ability, 0x510 + 0x108);
    auto& recall = field(ability, 0x7b8 + 0x10);
    if ((fodder != kill && fodder != harmless) || (passthrough != trace && passthrough != harmless) ||
        (recall != trace && recall != harmless))
        throw std::runtime_error("Unrecognized Shield Throw damage fields.");
    // the recall perk also drives traversal, which has its own range
    auto& range = field<float>(ability, 0x720 + 0x48);
    if ((range != 35.f && range != 0.f) || field<float>(ability, 0x720 + 0x50) != 60.f)
        throw std::runtime_error("Unrecognized Recall Slam targeting.");
    range = slam ? 35.f : 0.f;
    slam_enabled = slam;
    fodder = enabled ? kill : harmless;
    passthrough = recall = enabled ? trace : harmless;
    throw_map = map;
    throw_enabled = enabled;
    log_line(std::format("Shield Throw damage={}, combat Recall Slam={}.", enabled, slam));
}

bool Game::targets_ai(Ptr target, Ptr actor) const {
    const auto owner = field(actor, 0xa8);
    const auto level = owner ? field(owner) : nullptr;
    if (!level) return false;
    const auto entity = call<Ptr>(method(level, 0x1e0), level, target + 0x90);
    return entity && call<bool>(is_ai, entity);
}

std::string Game::fixed_command(Ptr context) const {
    if (!context) return {};
    const auto host = field(context);
    if (!host) return {};
    const auto graph = field(host, 0x158);
    if (!graph) return {};
    auto index = call<unsigned short>(pin_index, graph, field<unsigned short>(context, 12), 2);
    if (index == 0xffff || index >= field<int>(graph, 0xb8)) return {};
    auto pin = field(graph, 0xb0) + index * 0x28;
    if ((field<unsigned>(pin, 4) & 0x60011) == 0x60011) return {};
    auto value = call<Ptr>(pin_value, host, pin + 12);
    return value ? string_at(value) : std::string{};
}

Ptr Game::selected_slot(uint32_t& user) const {
    if (!field(user_system) || !field(save_system)) return nullptr;
    // the save service matches all 32 bits of the local user handle
    call<Ptr>(local_user, field(user_system), &user);
    return call<Ptr>(active_slot, field(save_system), user);
}

static std::string save_name(const char* name) {
    if (!name || strnlen_s(name, 10) != 9) return {};
    std::string save(name, 9);
    if (!save.starts_with("AUTOSAVE") || save.back() < '0' || save.back() > '9') return {};
    return save;
}

std::string Game::selected_save(Ptr data) const {
    if (data) return save_name(field<const char*>(data, 0x38));
    uint32_t user = 0;
    const auto slot = selected_slot(user);
    return slot ? save_name(field<const char*>(slot, 8)) : std::string{};
}

std::optional<bool> Game::save_exists(const std::string& save) const {
    uint32_t user = 0;
    selected_slot(user);
    if (!field(user_system) || !field(save_system)) return {};
    auto list = call<Ptr>(save_list, field(save_system), user);
    if (!list || field<int>(list, 8) < 0 || (field<int>(list, 8) && !field(list))) return {};
    for (int i = 0; i < field<int>(list, 8); ++i)
        if (save_name(field<const char*>(field(list) + size_t(i) * 0xc0, 0x70)) == save) return true;
    return false;
}

void Game::list_campaign(Ptr screen, const std::string& save, void (*populate)(Ptr)) {
    auto widget = field(screen, 0x70);
    auto data = widget ? field(widget, 8) : nullptr;
    auto ref = data ? field(data, 0x190) : nullptr;
    auto model = ref ? field(ref, 8) : nullptr;
    if (!model) return;
    auto& count = field<int>(model, 0x30);
    auto entries = field(model, 0x28);
    if (count != 3 || !entries || string_at(entries) != "AUTOSAVE1" ||
        string_at(entries + 0x30) != "AUTOSAVE2" || string_at(entries + 0x60) != "AUTOSAVE3") {
        notify("Unexpected Campaign menu. Check the game version and installed mods.");
        return;
    }
    // the button copies the slot name while the screen builds its list
    auto& name = field<const char*>(entries);
    auto original = name;
    count = save.empty() ? 0 : 1;
    if (count) name = save.c_str();
    populate(screen);
    name = original;
    count = 3;
}

Ptr Game::campaign_menu() const {
    return call<Ptr>(get_campaign_menu);
}

Frame Game::menu_save(int part) const {
    uint32_t user = 0;
    const auto slot = selected_slot(user);
    if (!slot) return {};
    auto save = save_name(field<const char*>(slot, 8));
    if (save.empty()) return {};
    const auto data = field(menu_system) ? call<Ptr>(details, field(menu_system) + 0x1340) : nullptr;
    if (data && selected_save(data) != save) return {};
    auto map_name = data ? field<const char*>(data, 0x28) : nullptr;
    if (!map_name || !*map_name) {
        // Continue can run before the chapter screen has populated its details
        const int index = field<int>(slot);
        const auto list = call<Ptr>(save_list, field(save_system), user);
        if (!list || !field(list) || index < 0 || index >= field<int>(list, 8)) return {save};
        const auto row = field(list) + size_t(index) * 0xc0;
        if (save_name(field<const char*>(row, 0x70)) != save) return {};
        map_name = call<const char*>(save_map, row);
    }
    return {save, map_name ? catalog.chapter(map_name, {}, part) : 0};
}

bool Game::occupied(Ptr menu) const {
    return call<bool>(can_continue, menu);
}

int Game::launch_index(Ptr entry) const {
    auto options = call<Ptr>(find_decl, launch_type, "campaign/chapter_select_main", 1);
    if (!entry || !options || !field(options, 0x80)) return -1;
    for (int i = 0; i < field<int>(options, 0x88); ++i)
        if (entry == field(options, 0x80) + i * 0x160) return i;
    return -1;
}

Ptr Game::launch_entry(int number) const {
    auto options = call<Ptr>(find_decl, launch_type, "campaign/chapter_select_main", 1);
    if (!options || !field(options, 0x80) || number < 1 || number > field<int>(options, 0x88)) return nullptr;
    return field(options, 0x80) + (number - 1) * 0x160;
}

Ptr Game::launch_option(int number) const {
    auto entry = launch_entry(number);
    if (!entry || field<int>(entry, 0x158) != 1 || catalog.chapter(string_at(entry + 0x40), string_at(entry + 0xd8)) != number ||
        string_at(entry + 0xd8) != catalog.chapters.at(number).checkpoint) return nullptr;
    return entry;
}

void Game::report(const std::string& message) const {
    log_line(message);
    reinterpret_cast<void(*)(const char*, ...)>(console_print)("[Maykr] %s\n", message.c_str());
}

void Game::travel(int chapter, const std::string& checkpoint) {
    auto entry = launch_option(chapter);
    if (!entry || !map || !player || field<unsigned short>(world, 0x15d0))
        return report("Cannot verify the chapter launch option or current map.");
    // MapChange reads the map string and checkpoint separately from the launch list.
    alignas(16) unsigned char request[0x180]{};
    std::memcpy(request + 0x148, entry + 0x40, 0x30);
    travel_checkpoint = checkpoint;
    field<const char*>(request, 0x178) = travel_checkpoint.c_str();
    if (!call<bool>(map_change, request)) report("Map change refused.");
}

void Game::free_player() const {
    const auto holds = field(player, 0x18cc0);
    const int count = field<int>(player, 0x18cc8);
    for (int i = 0; holds && i < count && i < 64; ++i)
        log_line(std::format("Player was held by {} (0x{:X}).", string_at(holds + i * 0x40),
                             field<uint64_t>(holds, i * 0x40 + 0x38)));
    if (count) call<void>(clear_inhibits, player + 0x18c78);
}

void Game::start_inventory(Ptr actor, bool restore, Id weapon, void (*original)(Ptr, bool)) const {
    auto entries = field(actor, 0xfb8);
    if (weapon && entries && field<int>(actor, 0xfc0) == 8) {
        auto& equipped = field(entries, 2 * 0x28 + 0x10);
        const auto previous = equipped;
        const auto name = previous ? field<const char*>(previous, 8) : nullptr;
        if (name && std::string_view(name) == "weapon/slayer/super_shotgun_combat") {
            const auto& key = catalog.items.at(weapon).actions.front().key;
            auto chosen = call<Ptr>(find_decl, call<Ptr>(inventory_type), key.c_str(), 1);
            if (chosen) {
                equipped = chosen;
                original(actor, restore);
                equipped = previous;
                return;
            }
        }
    }
    original(actor, restore);
}

void Game::show_tutorial_option(Ptr dataset, Ptr view, bool disabled) {
    // the menu reads a separate copy of the game settings
    auto menu = field(menu_system);
    if (!menu || dataset != menu + 0x1f48 || !view || field(view) != settings_type) return;
    auto& enabled = field<bool>(view, 0x29);
    if (disabled) {
        if (enabled) hidden_tutorials = view;
        enabled = false;
    } else if (hidden_tutorials.exchange(nullptr) == view) {
        enabled = true;
    }
}

void Game::set_tutorials_disabled(bool disabled) {
    auto setting = field(tutorials);
    if (!setting || setting != tutorial_setting) tutorial_setting = nullptr;
    if (disabled && setting) {
        if (!tutorial_setting) saved_tutorials = field<int>(setting, 8);
        tutorial_setting = setting;
        field<int>(setting, 8) = 0;
    } else if (tutorial_setting) {
        field<int>(setting, 8) = saved_tutorials;
        tutorial_setting = nullptr;
    }
}

void Game::exit_level() {
    if (system && map && !field<unsigned short>(world, 0x15d0)) call<void>(dispatch, system, "disconnect", map);
}

void Game::loaded_part(int number) {
    loaded_chapter = number;
    part_map = field(world, 0x48);
}

Frame Game::frame() {
    const auto previous = player;
    Frame state;
    state.save = selected_save();
    player = nullptr;
    map = field(world, 0x48);
    if (field<int>(world, 0x40) != 2 || !map) {
        if (!map) part_map = nullptr;
        remote_death = nullptr;
        return state;
    }
    if (remote_death != map + 0x560dd8) remote_death = nullptr;
    const auto name = call<const char*>(method(map, 0xa8), map);
    if (!name || !(state.chapter = catalog.chapter(name, {}, map == part_map ? loaded_chapter.load() : 0))) return state;
    if (state.save.empty() || !call<bool>(method(map, 0xc8), map)) return state;
    player = call<Ptr>(method(map, 0x4c0), map);
    if (!player || !field(player, 0x5860)) return state;
    state.player = reinterpret_cast<uintptr_t>(player);
    const int player_state = field<int>(field(player, 0x5860), 12);
    if (player_state != 4) remote_death = nullptr;
    state.playing = player_state == 4 && !field<bool>(player, 0x2dc3) && !field<unsigned short>(world, 0x15d0) &&
        !field<bool>(player, 0x4170) && !field<int>(player, 0x5c08) &&
        !field<bool>(player, 0x19cd4) && !field<bool>(player, 0x37cc0) && field<bool>(player, 0x38208);
    // match the quest tracker's inactive modes and hide behind full-screen menus
    constexpr unsigned hidden = 0x10191488 | 0x8000;
    const auto setting = field(show_hud);
    state.hud_visible = setting && field<int>(setting, 8) && !(field<unsigned>(player, 0x37870 + 0x3d4) & hidden);
    if (state.playing) state.difficulty = call<int>(difficulty, map);
    if (player != previous || !state.playing) trail.clear();
    return state;
}

Ptr Game::quest_list() const {
    auto quests = call<Ptr>(quest_system);
    if (!quests || !field(quests) || field<int>(quests, 8) > 65536) return nullptr;
    for (int offset = 0x38; offset <= 0x3c; ++offset) if (quests[offset]) return nullptr;
    return quests;
}

bool Game::completed(const std::string& id) const {
    auto list = quest_list();
    if (!list) return false;
    for (int i = 0; i < field<int>(list, 8); ++i) {
        const auto quest = field(list) + i * 0xc8;
        if (field(quest, 8) && string_at(field(quest, 8) + 0x90) == id)
            return field<int>(quest, 0x10) == 4;
    }
    return false;
}

Ptr Game::last_paragraph(Ptr list) {
    if (!list || !field(list)) return nullptr;
    const int count = field<int>(list, 8);
    if (count < 1 || count > 32) return nullptr;
    for (int i = count - 1; i >= 0; --i) {
        auto entry = field(list) + i * sizeof(Ptr);
        if (auto text = field<const char*>(entry); text && *text) return entry;
    }
    return nullptr;
}

void Game::append_scout(Ptr text, const std::string& reward) const {
    if (!text || !field(text) || reward.empty()) return;
    set_label(text, std::string(field<const char*>(text)) + " - " + reward);
}

void Game::set_label(Ptr text, const std::string& label) const {
    if (text && !label.empty()) call<Ptr>(intern, text, label.c_str());
}

void Game::test_command(std::string_view name) {
    if (!player || !map) return;
    if (name == "noclip") {
        call<void>(noclip, map, player);
        log_line(field<bool>(player, 0x8c8) ? "Noclip on." : "Noclip off.");
    } else if (name == "notarget") {
        struct { unsigned char pad[0x20]{}; int toggle = -1; } request;
        call<void>(notarget, &request, player);
        log_line(field<unsigned char>(player, 0x381e8) & 0x20 ? "Notarget on." : "Notarget off.");
    } else if (name == "killai") {
        struct Arg { uint64_t type, value, extra; };
        Arg damage{'d'}, trap{'i'}, credit{'i'};
        const uint64_t delay = 0;
        int count = 0;
        for (unsigned slot = 0; slot < 0x3ffe; ++slot) {
            const auto actor = field(map, 0x1648 + slot * 8);
            if (!actor || actor == player || !call<bool>(is_ai, actor) || !field(actor, 0xa8) ||
                field(field(actor, 0xa8)) != map || (field<unsigned>(actor, 0x138) & 1)) continue;
            if (call<bool>(post_event, actor, ai_event, &delay, &damage, &trap, &credit, 0)) ++count;
        }
        log_line(std::format("Killai queued for {} actors.", count));
    }
}

namespace {
std::string hud_line(const std::string& text, size_t limit) {
    std::string result;
    for (unsigned char c : text) {
        if ((c & 0xc0) == 0x80) continue;
        if (result.size() == limit) return result.substr(0, limit - 3) + "...";
        result += c >= 127 ? '?' : c < 32 || c == '^' ? ' ' : char(c);
    }
    return result;
}
}

void Game::notify(const std::string& message) {
    std::scoped_lock guard(display);
    if (last_notice == message && Clock::now() < visible_until) return;
    last_notice = message;
    banner = hud_line(message, 168);
    reinterpret_cast<void(*)(const char*, ...)>(console_print)("[Maykr] %s\n", banner.c_str());
    visible_until = Clock::now() + std::chrono::seconds(8);
}

void Game::shop_labels(Runtime::Scouts labels) {
    std::scoped_lock guard(previews);
    if (labels == current_labels) return;
    // re-resolve each table because changing maps can reload the strings
    for (const auto& [key, id] : catalog.scout_strings) {
        if (!catalog.prices.contains(id)) continue;
        const auto label = labels.find(id);
        if (label != labels.end() && current_labels.contains(id) && current_labels.at(id) == label->second) continue;
        auto decl = call<Ptr>(find_decl, string_type, key.c_str(), 1);
        if (!decl || !field(decl, 8) || !field(decl, 0x98)) continue;
        const std::string_view path = field<const char*>(decl, 8);
        if (path.substr(0, path.find('$')) != key) continue;
        const auto languages = field<int>(decl, 0x88);
        if (languages < 1 || languages > 64) continue;
        auto& saved = descriptions[key];
        if (saved.empty()) saved.resize(languages);
        if (saved.size() != languages) continue;
        for (int i = 0; i < languages; ++i) {
            auto lines = field(decl, 0x98) + i * 0x18;
            auto entry = last_paragraph(lines);
            if (!entry) continue;
            std::atomic_ref value(field(entry));
            auto& [original, replacement] = saved[i];
            auto current = value.load();
            if (!current) continue;
            if (current != replacement) original = current;
            if (label != labels.end()) {
                auto text = std::string(reinterpret_cast<const char*>(original)) + "\n" + label->second;
                call<void>(intern, &replacement, text.c_str());
                value.store(replacement);
            } else if (replacement) {
                value.compare_exchange_strong(replacement, original);
            }
        }
    }
    if (labels.empty()) descriptions.clear();
    else log_line(std::format("Shrine preview: {} descriptions.", descriptions.size()));
    current_labels = std::move(labels);
}

void Game::announce(const Notice& message) {
    const auto title = message.heading();
    log_line("Item feed: " + title + " / " + message.detail);
    std::scoped_lock guard(display);
    feed_title = hud_line(title, 96);
    feed_detail = hud_line(message.detail, 96);
    feed_until = Clock::now() + std::chrono::milliseconds(2450);
}

void Game::counters(std::string checks, int deaths) {
    std::scoped_lock guard(display);
    check_count = checks.empty() ? "" : "Items found  " + checks;
    death_count = deaths ? std::format("DeathLink in {} death{}", deaths, deaths == 1 ? "" : "s") : "";
}

void Game::clear_notification() {
    std::scoped_lock guard(display);
    last_notice.clear();
    check_count.clear();
    death_count.clear();
    feed_until = {};
    banner.clear();
    visible_until = {};
}

void Game::draw_hud(Ptr canvas, Clock::time_point now) const {
    const auto renderer = field(render_system);
    if (!renderer) return;
    const float scale = call<int>(method(renderer, 0x2e0), renderer) / 1440.f;
    if (scale <= 0.f) return;
    constexpr float teal[]{.54f, .91f, .88f, .92f};
    constexpr float pale[]{.80f, .92f, .91f, .88f};
    constexpr float shadow[]{0.f, 0.f, 0.f, .8f};
    auto line = [&](float x, float y, float size, const std::string& text, const float* color) {
        if (text.empty()) return;
        call<void>(draw_string, canvas, x + scale, y + 2.f * scale, text.c_str(), shadow, true, size);
        call<void>(draw_string, canvas, x, y, text.c_str(), color, true, size);
    };
    const float width = float(call<int>(method(renderer, 0x2d8), renderer));
    auto centered = [&](float y, float size, const std::string& text, const float* color) {
        if (text.empty() || width <= 0.f) return;
        const float length = 10.f * text.size();
        size = (std::min)(size * scale, width * .86f / length);
        line((width - length * size) * .5f, y * scale, size, text, color);
    };
    if (!hud_active) {
        centered(485.f, 2.35f, "ARCHIPELAGO", teal);
        centered(536.f, 2.1f, banner, pale);
        return;
    }
    const float x = 96.f * scale;
    line(x, (death_count.empty() ? 1090.f : 1048.f) * scale, 2.15f * scale, check_count, teal);
    line(x, 1090.f * scale, 1.95f * scale, death_count, pale);
    if (now >= feed_until) return;
    centered(155.f, 2.35f, feed_title, teal);
    centered(200.f, 2.f, feed_detail, pale);
}

void Game::paint(Ptr canvas) {
    std::unique_lock guard(display, std::try_to_lock);
    if (!guard || !canvas) return;
    const auto now = Clock::now();
    constexpr float shadow[]{0.f, 0.f, 0.f, 1.f};
    if (!hud_active) {
        if (!banner.empty() && now < visible_until) draw_hud(canvas, now);
        return;
    }
    if (!check_count.empty() || !death_count.empty() || now < feed_until) draw_hud(canvas, now);
    if (banner.empty() || now >= visible_until) return;
    constexpr float color[]{0.65f, 1.f, 0.86f, 1.f};
    float y = 136.f;
    for (size_t pos = 0; pos < banner.size(); y += 32.f) {
        auto end = pos + 46;
        if (end < banner.size()) {
            const auto space = banner.rfind(' ', end);
            if (space != banner.npos && space > pos) end = space;
        }
        const auto line = banner.substr(pos, end - pos);
        call<void>(draw_string, canvas, 66.f, y + 2.f, line.c_str(), shadow, true, 1.6f);
        call<void>(draw_string, canvas, 64.f, y, line.c_str(), color, true, 1.6f);
        pos = end;
        if (pos < banner.size() && banner[pos] == ' ') ++pos;
    }
}

bool Game::restore(const Action& action) {
    if (action.kind == Action::perk || action.kind == Action::activate) {
        auto decl = call<Ptr>(find_decl, perk_type, action.key.c_str(), 1);
        if (!decl) return false;
        const bool passive = action.key.starts_with("perk/slayer/essence/") ||
                             action.key.starts_with("perk/player/abilities/");
        if (call<bool>(passive ? active_perk : owns_perk, player + 0x1dd0, decl)) return true;
    }
    return apply(action) == Result::applied;
}

int Game::settled_balance(const Action& action) {
    if (!player || !map || !field(player, 0xa8) || field(field(player, 0xa8)) != map) return -1;
    auto slot = call<Ptr>(slot_stats, map, field<int>(player, 0x18));
    if (!slot || !field(slot, 8) || !field(field(slot, 8), 8)) return -1;
    auto stats = field(field(slot, 8), 8) + 0x18c0;
    Stat stat{};
    call<void>(stat_id, &stat, action.key.c_str());
    if (!stat.hash || !stat.name || !field(stats)) return -1;
    auto lock = reinterpret_cast<CRITICAL_SECTION*>(stats + 0xa8);
    if (!TryEnterCriticalSection(lock)) return -1;
    auto record = call<Ptr>(stat_record, stats, &stat.hash);
    auto table = field(stats, 0x10), queue = field(stats, 0x70);
    int value = -1;
    // the wallet excludes positive adjustments still in the stat queue
    if (table && queue && record >= table && (record - table) % 0x58 == 0) {
        auto index = (record - table) / 0x58;
        if (index < field<int>(field(stats), 0x210) && !field<int>(queue, index * 8 + 4))
            value = call<int>(balance, player, &stat);
    }
    LeaveCriticalSection(lock);
    if (value < 0) return -1;
    auto pending = pending_credits.find(action.key);
    if (pending != pending_credits.end()) {
        if (value == pending->second.before && Clock::now() < pending->second.deadline) return -1;
        log_line(std::format("Shrine {}: {} -> {}.", action.key, pending->second.before, value));
        pending_credits.erase(pending);
    }
    return value;
}

#include "combat.inl"

Result Game::attempt(const Action& action, const Intent& persist) {
    const auto key = action.key.c_str();
    switch (action.kind) {
    case Action::drain: {
        auto amount = action.amount;
        if (action.reserve) {
            const auto pool = inventory_item(player, key);
            if (!pool) return Result::retry;
            if (!*pool) return Result::applied;
            const int count = call<int>(method(*pool, 0x168), *pool);
            if (count <= action.reserve) return Result::applied;
            amount = std::max(amount, action.reserve - count);
        }
        if (!persist()) return Result::saving;
        call<bool>(give, player, key, std::to_string(amount).c_str());
        return Result::applied;
    }
    case Action::debuff:
    case Action::powerup: {
        auto effect = call<Ptr>(find_decl, status_type, key, 1);
        auto statuses = call<Ptr>(method(player, 0x1168), player);
        if (!effect || !statuses) return Result::retry;
        if (auto active = call<Ptr>(find_status, statuses, effect))
            if (call<bool>(method(active, 0x100), active)) return Result::retry;
        const bool armor = action.key == "statuseffect/archipelago/rusty_armor";
        if (action.kind == Action::debuff && (armor ? rust : jam)) return Result::retry;
        if (!persist()) return Result::saving;
        if (action.kind == Action::debuff) {
            if (armor) {
                last_parry = field<int64_t>(player, 0x2f9b0 + 0x30);
                rust = effect;
            } else {
                jam = effect;
            }
        }
        struct { unsigned char pad[0x20]{}; Ptr decl; } request{{}, effect};
        call<void>(gain_status, &request, player);
        log_line("Started " + action.key + ".");
        return Result::applied;
    }
    case Action::boost:
    case Action::enemy:
        return spawn_reward(action, persist);
    case Action::surge:
        return launch_surge(action.key, persist);
    case Action::tempo: {
        if (Clock::now() < tempo_end) return Result::retry;
        auto settings = call<Ptr>(speed_settings);
        if (!settings) return Result::retry;
        const float speed = field<float>(settings, 0x38);
        constexpr float levels[]{.5f, .75f, 1.f, 1.5f, 2.f};
        const auto next = std::ranges::find_if(levels, [speed](float level) { return level > speed; });
        if (speed <= 0 || next == std::end(levels)) return Result::retry;
        if (!persist()) return Result::saving;
        tempo = *next / speed;
        tempo_end = Clock::now() + std::chrono::seconds(8);
        return Result::applied;
    }
    default:
        return Engine::attempt(action, persist);
    }
}

Result Game::apply(const Action& action) {
    const auto key = action.key.c_str();
    switch (action.kind) {
    case Action::give:
        if (!action.key.starts_with("ammo/")) {
            const auto owned = in_inventory(player, action.key);
            if (!owned.has_value()) return Result::retry;
            if (*owned) return Result::applied;
        }
        return call<bool>(give, player, key, "1") ? Result::applied : Result::retry;
    case Action::adaptive_ammo:
        return adaptive_ammo();
    case Action::supply:
        call<bool>(give, player, key, std::to_string(action.amount).c_str());
        return Result::applied;
    case Action::block: {
        auto shell = field(player, 0x369e0);
        if (!shell) return Result::retry;
        auto& radius = field<float>(shell, 0x944);
        if (radius != 0.f && radius != 1.75f) return Result::retry;
        radius = 1.75f;
        return Result::applied;
    }
    case Action::perk:
    case Action::activate: {
        auto decl = call<Ptr>(find_decl, perk_type, key, 1);
        if (!decl) return Result::retry;
        auto perks = player + 0x1dd0;
        if (!call<bool>(owns_perk, perks, decl)) call<void>(add_perk, perks, decl, false, false, false, false);
        if (!call<bool>(owns_perk, perks, decl)) return Result::uncertain;
        if (action.kind == Action::activate && !call<bool>(active_perk, perks, decl))
            call<void>(activate_perk, perks, decl, true, false, false, false, true);
        if (action.key.starts_with("perk/slayer/essence/")) {
            if (!call<bool>(active_perk, perks, decl)) return Result::retry;
            log_line("Active capacity: " + action.key);
        }
        return Result::applied;
    }
    case Action::currency: {
        const int before = settled_balance(action);
        if (before < 0) return Result::retry;
        Stat stat{};
        call<void>(stat_id, &stat, key);
        if (!stat.hash || !stat.name) return Result::retry;
        pending_credits[action.key] = {before, Clock::now() + std::chrono::seconds(3)};
        call<void>(credit, player, &stat, action.amount, false, -1);
        return Result::pending;
    }
    case Action::sigil: {
        auto manager = map + 0x560dd8;
        auto life = call<Ptr>(life_item, manager);
        if (!life) return Result::retry;
        const int count = call<int>(method(life, 0x168), life);
        const int limit = call<int>(method(life, 0x170), life);
        if (limit >= 0 && count >= limit) return Result::retry;
        call<void>(add_life, manager, 1, true);
        return call<int>(method(life, 0x168), life) == count + 1 ? Result::applied : Result::uncertain;
    }
    case Action::unlock: {
        auto list = quest_list();
        if (!list) return Result::retry;
        // only the main quest changes, all variants use the same counters
        const auto target = action.amount == 1 ? action.key : "ap" + std::to_string(action.amount) + "_" + action.key;
        Ptr main = nullptr;
        std::vector<Ptr> related;
        for (int i = 0; i < field<int>(list, 8); ++i) {
            auto quest = field(list) + i * 0xc8;
            if (!field(quest, 8)) continue;
            auto id = string_at(field(quest, 8) + 0x90);
            if (id == target) main = quest;
            else if (id.starts_with(action.key + "_")) related.push_back(quest);
        }
        if (!main) return Result::retry;
        related.push_back(main);
        for (auto q : related) {
            if (field<int>(q, 0x10) < 2) call<void>(unlock, q, false);
            if (field<int>(q, 0x10) < 2) return Result::uncertain;
        }
        return Result::applied;
    }
    }
    return Result::retry;
}

bool Game::bypass_sigil(Ptr manager) {
    return manager && manager == remote_death && GetTickCount64() < deadline &&
           remote_death.compare_exchange_strong(manager, nullptr);
}

bool Game::death(bool hardcore) {
    if (!hardcore) {
        auto life = call<Ptr>(life_item, map + 0x560dd8);
        const int count = life ? call<int>(method(life, 0x168), life) : 0;
        if (count > 0) {
            call<void>(method(life, 0x180), life, count - 1, true);
            if (call<int>(method(life, 0x168), life) == count - 1) {
                log_line("DeathLink consumed a Life Sigil.");
            } else {
                log_line("DeathLink could not consume a Life Sigil.");
                notify("Could not consume a Life Sigil. Check your save.");
            }
            return false;
        }
    } else {
        deadline = GetTickCount64() + 1000;
        remote_death = map + 0x560dd8;
    }
    log_line(hardcore ? "Hardcore DeathLink requested kill." : "Soft DeathLink requested kill without a Life Sigil.");
    call<void>(dispatch, system, "kill", map);
    return true;
}
}
