#include "maykr.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace maykr {
namespace {
std::string mod_version(const fs::path& manifest) {
    std::ifstream mod(manifest);
    for (std::string line; std::getline(mod, line);) {
        std::istringstream field(line);
        std::string key, version;
        if (!std::getline(field, key, '=')) continue;
        std::erase_if(key, [](char c) { return c == ' ' || c == '\t'; });
        if (key == "version" && field >> std::quoted(version)) return version;
    }
    return {};
}

std::string path_key(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    if (path.ends_with(".map")) path.resize(path.size() - 4);
    if (path.starts_with("maps/")) path.erase(0, 5);
    return path;
}

Item decode(const Json& entry) {
    Item item{entry.at("name"), entry.at("action")};
    item.needs = entry.value("requires", std::vector<std::string>{});
    item.chapter = entry.value("chapter", 0);
    item.starter = entry.value("starter", false);
    item.filler = entry.contains("weight") && !entry.value("useful", false);
    const auto key = entry.value("key", "");
    const auto field = entry.value("field", "");
    auto add = [&](Action::Kind kind, std::string name) {
        if (name.empty()) throw std::runtime_error("Missing engine key for " + item.name);
        item.actions.push_back({kind, std::move(name)});
    };
    if (item.family == "weapon" || item.family == "melee") {
        add(Action::give, key);
        if (entry.contains("ammo")) add(Action::give, entry.at("ammo"));
        if (entry.contains("base_perk")) add(Action::activate, entry.at("base_perk"));
    } else if (item.family == "shield") {
        add(Action::give, key);
        for (const auto& perk : entry.at("perks")) add(Action::activate, perk);
    } else if (item.family == "shield_ability") {
        if (field == "radius") add(Action::block, key);
        else if (field == "shieldLockonChargeParameters") add(Action::activate, "perk/archipelago/charge");
        else if (field == "shieldCollisionParms") add(Action::activate, "perk/archipelago/throw");
        else if (field == "sawParms") add(Action::activate, "perk/archipelago/saw");
        else if (field.empty() && key.starts_with("perk/")) add(Action::activate, key);
        else throw std::runtime_error("Unsupported shield ability.");
    } else if (item.family == "essence") {
        item.tiers = entry.at("tiers");
        for (const auto& perk : entry.at("perks"))
            add(Action::activate, "perk/slayer/essence/" + perk.get<std::string>() + "_capacity_");
        if (item.tiers < 1 || item.actions.empty()) throw std::runtime_error("Missing essence tiers.");
    } else if (item.family == "rune") add(Action::perk, key);
    else if (item.family == "secret_key") add(Action::give, key);
    else if (item.family == "life_sigil") add(Action::sigil, key);
    else if (item.family == "supply") {
        add(Action::supply, key);
        item.actions.back().amount = entry.at("amount");
        if (item.actions.back().amount <= 0) throw std::runtime_error("Invalid supply amount.");
    } else if (item.family == "drain") {
        for (const auto& [pool, amount] : entry.at("pools").items()) {
            if (!pool.starts_with("ammo/") || amount.get<int>() <= 0) throw std::runtime_error("Invalid ammo drain.");
            const int reserve = entry.contains("reserve") ? entry.at("reserve").at(pool).get<int>() : 0;
            if (reserve < 0) throw std::runtime_error("Invalid ammo reserve.");
            item.actions.push_back({Action::drain, pool, -amount.get<int>(), reserve});
        }
        if (item.actions.empty()) throw std::runtime_error("Missing ammo pools.");
    } else if (item.family == "powerup") {
        for (const auto& effect : entry.at("effects")) add(Action::powerup, effect);
        if (item.actions.empty()) throw std::runtime_error("Missing power-up effects.");
    } else if (item.family == "enemy") {
        if (key != "ai/fodder/imp" && key != "ai/fodder/soldier_blaster" && key != "ai/fodder/lostsoul" &&
            key != "ai/fodder/soldier_shield_tier3" && key != "ai/heavy/revenant_blood" && key != "ai/heavy/hellknight")
            throw std::runtime_error("Unsupported enemy trap.");
        const int count = entry.value("count", 1);
        if (count != (key == "ai/fodder/soldier_shield_tier3" ? 5 : 1))
            throw std::runtime_error("Invalid enemy formation.");
        for (int i = 0; i < count; ++i)
            item.actions.push_back({Action::enemy, key, 1, 0, i, count});
    } else if (item.family == "debuff") {
        add(Action::debuff, key);
    } else if (item.family == "surge") {
        for (int shot = 0; shot < 3; ++shot) add(Action::surge, key);
    } else if (item.family == "tempo") {
        add(Action::tempo, key);
    } else if (item.family == "boost") {
        add(Action::boost, key);
    } else if (item.family == "adaptive_ammo") {
        add(Action::adaptive_ammo, item.name);
    } else if (item.family == "upgrade") {
        for (const auto& perk : entry.at("perks")) add(item.actions.empty() ? Action::activate : Action::perk, perk);
        if (item.actions.empty()) throw std::runtime_error("Empty upgrade.");
    } else if (item.family != "chapter_access" && item.family != "currency" && item.family != "bonus_gold")
        throw std::runtime_error("Unsupported item action for " + item.name);
    item.trap = item.family == "enemy" || item.family == "drain" || item.family == "debuff" ||
                item.family == "surge" || item.family == "tempo";
    return item;
}
}

Catalog::Catalog(const fs::path& file, const fs::path& manifest) {
    auto root = Json::parse(std::ifstream(file), nullptr, false);
    if (!manifest.empty() && !root.contains("campaigns")) {
        warning = "Cannot read catalog.json. Install it beside winmm.dll from the same ZIP as the Atlan mod.";
        return;
    }
    const auto& campaigns = root.at("campaigns");
    auto campaign = std::ranges::find_if(campaigns, [](const Json& c) { return c.at("key") == "campaign/main"; });
    if (campaign == campaigns.end()) throw std::runtime_error("Campaign missing from catalog.");
    content_version = campaign->at("content_version");
    if (!manifest.empty()) {
        const auto version = mod_version(manifest);
        if (version.empty())
            warning = "Cannot read the Atlan mod version. Reinstall The Dark Archipelago and run Apply Mods.";
        else if (version != content_version)
            warning = "Atlan mod " + version + " and catalog.json " + content_version + " differ. Install both from the same ZIP.";
        else if (content_version != "0.1.1" && content_version != "0.1.2")
            warning = "Maykr cannot read catalog.json " + content_version + ". Install the Maykr from that release.";
        if (!warning.empty()) return;
    }
    auto item = [&](const Json& data) -> Item& {
        auto [pos, ok] = items.emplace(data.at("id").get<Id>(), decode(data));
        if (!ok) throw std::runtime_error("Duplicate catalog item.");
        return pos->second;
    };
    auto preview = [&](const Json& data) {
        if (!data.contains("scout")) return;
        for (const auto& key : data.at("scout"))
            if (!scout_strings.emplace(key.get<std::string>(), data.at("id").get<Id>()).second)
                throw std::runtime_error("Ambiguous reward text.");
    };
    auto check = [&](int chapter, const std::string& command, const Json& data) {
        location_names.emplace(data.at("id").get<Id>(), data.at("name").get<std::string>());
        if (!checks.emplace(std::make_pair(chapter, command), data.at("id").get<Id>()).second)
            throw std::runtime_error("Ambiguous location command.");
    };
    std::map<std::string, std::string> wallets;
    for (const auto& currency : campaign->at("currencies")) {
        wallets.emplace(currency.at("name"), currency.at("stat"));
        for (const auto& pack : currency.at("packs"))
            item(pack).actions.push_back({Action::currency, currency.at("stat"), pack.at("amount")});
    }

    for (const auto& entry : campaign->at("items")) {
        auto& data = item(entry);
        if (data.family == "bonus_gold")
            data.actions.push_back({Action::currency, wallets.at(entry.at("key").get<std::string>()), entry.at("amount")});
    }
    ammo_pools["shotgun"].refill = {Action::supply, "ammo/slayer/pool/shells", 10};
    ammo_pools["railspike"].refill = {Action::supply, "ammo/slayer/pool/spikes", 20};
    ammo_pools["plasma_rifle"].refill = {Action::supply, "ammo/slayer/pool/cells", 50};
    ammo_pools["skullcrusher"].refill = {Action::supply, "ammo/slayer/pool/skulls", 50};
    ammo_pools["launcher"].refill = {Action::supply, "ammo/slayer/pool/launcher", 3};
    ammo_pools["reanimator"].refill = {Action::supply, "ammo/slayer/pool/souls", 10};
    ammo_pools["bfg"].refill = {Action::supply, "ammo/slayer/base/bfg", 1};
    for (const auto& entry : campaign->at("items")) {
        if (entry.at("action") == "weapon")
            ammo_pools.at(entry.at("weapon_class").get<std::string>()).weapons.emplace_back(
                entry.at("key").get<std::string>(), entry.at("ammo").get<std::string>());
        if (entry.at("action") != "shield") continue;
        for (const auto& name : entry.at("base_capabilities").get<std::vector<std::string>>()) {
            auto it = std::ranges::find_if(items, [&](const auto& pair) { return pair.second.name == name; });
            if (it == items.end() || it->second.family != "shield_ability")
                throw std::runtime_error("Unknown base shield capability.");
            shield_capabilities.push_back(it->first);
        }
    }
    for (const auto& chapter : campaign->at("chapters")) {
        int n = chapter.at("number");
        if (n > campaign->at("published_through").get<int>()) continue;
        const auto& access = chapter.at("access");
        item(access).chapter = n;
        chapters.emplace(n, Chapter{n, path_key(chapter.at("map")), access.at("id"),
                                    chapter.value("slayer", false), chapter.contains("shrines") && !chapter.at("shrines").empty(),
                                    chapter.at("completion").at("quest"), chapter.at("checkpoint"), chapter.at("name")});
        auto& source = chapters.at(n);
        source.map_info = chapter.value("map_info", source.map);
        if (chapter.contains("checkpoints")) chapter.at("checkpoints").get_to(source.checkpoints);
        map_prefixes.insert("maps/" + source.map.substr(0, source.map.rfind('/') + 1));
        for (const auto& loc : chapter.at("locations")) {
            if (loc.at("category") == "Mission Complete") {
                source.mission_complete = loc.at("id");
                location_names.emplace(source.mission_complete, loc.at("name").get<std::string>());
                continue;
            }
            if (loc.at("category") == "Mission Challenge") {
                location_names.emplace(loc.at("id").get<Id>(), loc.at("name").get<std::string>());
                preview(loc);
                source.missions.push_back({loc.at("id"), loc.at("quest")});
                continue;
            }
            source.locations.insert(loc.at("id").get<Id>());
            if (loc.contains("replay_graph")) replay_graphs.emplace(loc.at("id").get<Id>(), loc.at("replay_graph"));
            const auto entity = loc.at("entity").get<std::string>();
            if (loc.value("event", "") == "EntityOnPickUp") source.pickups.insert(entity);
            if (loc.at("category") == "Secret Key") {
                secret_keys.insert(loc.at("id").get<Id>());
                key_props.insert(entity);
            }
            check(n, "tda_check " + entity, loc);
        }
    }
    for (const auto& tree : campaign->at("shop")) {
        Item* upgrade = nullptr;
        Id previous = 0;
        for (const auto& level : tree.at("levels")) {
            const auto quest = level.value("quest", tree.value("quest", ""));
            if (quest.empty()) throw std::runtime_error("Missing Shrine quest.");
            preview(level);
            const auto step = level.at("step").get<std::string>();
            check(0, "tda_buy " + quest + " " + step, level);
            const auto unit = level.at("currency").get<std::string>();
            prices.emplace(level.at("id"), Price{wallets.at(unit), level.at("cost"), quest, step,
                                                 level.at("upgrade").at("id"), unit, tree.value("stat", ""), previous});
            upgrade = &item(level.at("upgrade"));
            upgrade->needs.push_back(tree.at("base"));
            if (tree.contains("quest")) {
                previous = level.at("id");
                for (const auto& action : upgrade->actions)
                    weapon_purchases.emplace(action.key, level.at("id"));
            } else {
                upgrade_perks.emplace(quest, upgrade->actions.front().key);
            }
        }
        if (tree.contains("mastery") && upgrade) {
            const auto& mastery = tree.at("mastery");
            const auto name = mastery.at("quest").get<std::string>();
            preview(mastery);
            check(0, "tda_mastery " + name, mastery);
            upgrade->actions.push_back({Action::unlock, name});
        }
    }
}

int Catalog::chapter(std::string map, std::string_view checkpoint, int part) const {
    map = path_key(std::move(map));
    for (const auto& [n, ch] : chapters) {
        if (ch.map != map) continue;
        // the game leaves the checkpoint empty when it opens the first part of a map
        if (ch.checkpoints.empty() || (checkpoint.empty() ? !part || n == part : ch.checkpoints.contains(checkpoint)))
            return n;
    }
    return 0;
}

std::set<Id> Catalog::locations(const Json& slot) const {
    if (slot.at("campaign") != "campaign/main") throw std::runtime_error("Expected the main campaign.");
    const auto route = slot.at("chapters").get<std::vector<int>>();
    const auto starts = slot.at("starting_chapters").get<std::set<int>>();
    const auto order = slot.at("chapter_order").get<std::string>();
    const auto mode = slot.at("death_link_mode").get<std::string>();
    const auto& interval = slot.at("deaths_before_sending");
    if (!interval.is_number_integer() || interval < 1 || interval > 99)
        throw std::runtime_error("Invalid DeathLink interval.");
    const auto& limit = slot.at("max_life_sigils");
    if (!limit.is_number_integer() || limit < 3 || limit > 99)
        throw std::runtime_error("Invalid Life Sigil limit.");
    const auto& mastery = slot.at("mastery_requirements");
    const auto loadout = slot.at("loadout").get<std::vector<Id>>();
    std::set<int> active(route.begin(), route.end());
    if (route.size() < 6 || chapters.empty() || route.back() != chapters.rbegin()->first ||
        active.size() != route.size() || starts.empty() || starts.size() > 3 ||
        starts.size() != slot.at("starting_chapters").size() ||
        !std::ranges::includes(active, starts) || starts.contains(route.back()) ||
        (order != "linear" && order != "chapter_access" && order != "random_order") ||
        (order != "random_order" && !std::ranges::is_sorted(route)) ||
        (order != "chapter_access" && (starts != std::set{route.front()} || slot.at("goal_chapter_as_item") != false)) ||
        (mode != "soft" && mode != "hardcore") || !slot.at("death_link").is_boolean() ||
        (mastery != "original" && mastery != "half" && mastery != "quarter") ||
        !slot.at("goal_chapter_as_item").is_boolean() || loadout.size() != 3 ||
        !slot.at("split_shield_saw_capabilities").is_boolean() ||
        !slot.at("add_secret_keys_to_pool").is_boolean() ||
        !slot.at("trap_safety").is_boolean() ||
        !items.at(loadout[0]).starter || items.at(loadout[0]).family != "weapon" || items.at(loadout[1]).family != "melee" ||
        items.at(loadout[2]).family != "shield")
        throw std::runtime_error("Unsupported slot data.");
    for (int n : route) if (!chapters.contains(n)) throw std::runtime_error("Unknown chapter.");
    if (!chapters.at(slot.at("starting_chapters").front()).slayer)
        throw std::runtime_error("Campaign must start in a Slayer chapter.");
    if (!std::ranges::any_of(route, [&](int n) { return chapters.at(n).shrine; }))
        throw std::runtime_error("Campaign route has no Sentinel Shrine.");
    std::set<Id> result;
    for (int n : route) {
        const auto& chapter = chapters.at(n);
        result.insert(chapter.locations.begin(), chapter.locations.end());
        result.insert(chapter.mission_complete);
        for (const auto& mission : chapter.missions) result.insert(mission.location);
    }
    for (const auto& [source, id] : checks)
        if (!source.first) result.insert(id);
    if (!slot.at("add_secret_keys_to_pool").get<bool>())
        for (Id id : secret_keys) result.erase(id);
    return result;
}
}
