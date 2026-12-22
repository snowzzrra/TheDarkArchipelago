namespace {
struct Position { float x, y, z; };

Ptr module_base() {
    static const auto base = reinterpret_cast<Ptr>(GetModuleHandleW(nullptr));
    return base;
}

int entity_fault(unsigned code) {
    return code == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

Ptr prop_at(Ptr map, unsigned slot, unsigned& spawn, const char*& name) {
    __try {
        auto prop = field(map, 0x1648 + slot * 8);
        if (!prop || field(prop) != module_base() + 0x36bd3b8) return nullptr;
        const auto data = field(prop, 0x40), live = field(prop, 0x48), owner = field(prop, 0xa8);
        if (!data || !live || !owner || field(owner) != map || field<int>(data, 0x74) ||
            (field<unsigned>(prop, 0x138) & 1)) return nullptr;
        spawn = field<unsigned>(live, 0x40);
        name = field<const char*>(data, 0x40);
        return name && strnlen_s(name, 256) < 256 ? prop : nullptr;
    } __except(entity_fault(GetExceptionCode())) { return nullptr; }
}

Ptr current_prop(Ptr map, const Game::Pickup& item) {
    unsigned spawn;
    const char* name;
    auto prop = prop_at(map, item.slot, spawn, name);
    return prop && spawn == item.spawn && item.name == name ? prop : nullptr;
}

bool body_position(Ptr prop, Ptr origin, Position& pos) {
    __try {
        const auto body = field(field(prop, 0x40), 0x10);
        if (!body || !field(body, 0x28) || method(body, 0x78) != origin) return false;
        call<Position*>(origin, body, &pos, 0);
        return std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z);
    } __except(entity_fault(GetExceptionCode())) { return false; }
}

bool armed(Ptr prop) {
    __try {
        const auto state = field(prop, 0x8c8);
        const auto use = state ? field(state, 0x78) : nullptr;
        return use && field(use) == module_base() + 0x36c0548 && field<unsigned char>(use, 0x38) &&
            field<int>(use, 0xb0) > 0 && field(prop, 0x328) && field<int64_t>(field(prop, 0x40), 0x18) != -1;
    } __except(entity_fault(GetExceptionCode())) { return false; }
}

void align_pickup(Ptr prop, Ptr origin, const Position& anchor) {
    Position pos{};
    if (!armed(prop) || !body_position(prop, origin, pos)) return;
    // affected checkpoints keep the original marker below the displaced bob anchor
    auto displaced = [&](const Position& p) {
        const float dz = p.z - anchor.z;
        return std::abs(p.x - anchor.x) < .05f && std::abs(p.y - anchor.y) < .05f &&
            ((dz >= 359 && dz <= 363) || (dz >= 582 && dz <= 587));
    };
    if (!displaced(pos)) return;
    const auto motion = field(field(prop, 0x8c8), 0x98);
    if (!motion || field(motion) != module_base() + 0x3bc2ea8 || field(motion, 0x18) != prop ||
        field<int64_t>(motion, 0x90) != -1) return;
    const auto decl = field(motion, 0x38);
    if (!decl || decl != field(prop, 0x910) || !field<unsigned char>(decl, 0xfd) ||
        field<float>(decl, 0xf8) != .1f || field<float>(decl, 0x104) != .3f) return;
    const auto base = field<Position>(motion, 0x80);
    const bool aligned = std::abs(base.x - anchor.x) < .05f && std::abs(base.y - anchor.y) < .05f &&
        std::abs(base.z - anchor.z) < .01f;
    if (!aligned && !(displaced(base) && std::abs(base.z - pos.z) < 1.f)) return;
    const auto body = field(field(prop, 0x40), 0x10);
    const auto set_origin = module_base() + 0x198d0d0, refresh = module_base() + 0x1443e20;
    if (!aligned) field<float>(motion, 0x88) = anchor.z;
    if (method(body, 0x68) == set_origin && method(prop, 0x190) == refresh) {
        pos.z = anchor.z + field<float>(decl, 0x104);
        call<void>(set_origin, body, &pos, -1);
        call<void>(refresh, prop, false);
    }
}

bool marker_spawn(Ptr map, int index, unsigned& spawn) {
    __try {
        const auto manager = map + 0x559920;
        const int count = field<int>(manager, 0x18c8);
        const auto data = field(manager, 0x18c0);
        if (!data || index >= count || count > 16384) return false;
        spawn = field<unsigned>(data + index * 0x448, 0x130) & 0xfffffff;
        return true;
    } __except(entity_fault(GetExceptionCode())) { return false; }
}

void update_marker(Ptr map, int i, const Game::Pickup& item, Ptr origin, Ptr change_state) {
    __try {
        const auto prop = current_prop(map, item);
        if (!prop) return;
        const auto def = field(field(prop, 0x40), 0x30), decl = field(prop, 0x108);
        if (!def || !decl || !field<uint64_t>(def, 0x20)) return;
        const auto manager = map + 0x559920;
        const auto data = field(manager, 0x18c0);
        const int count = field<int>(manager, 0x18c8);
        if (!data || i >= count || count > 16384) return;
        const auto node = data + i * 0x448;
        if (field<uint64_t>(node, 8) != field<uint64_t>(def, 0x20)) return;
        const auto obj = node + 0x10;
        if ((field(obj, 0x128) && field(obj, 0x128) != prop) ||
            (field<unsigned>(obj, 0x120) & 0xfffffff) != (item.spawn & 0xfffffff)) return;
        if (field(manager, 0x18c0) != data || field<int>(manager, 0x18c8) != count) return;
        const auto anchor = field<Position>(obj, 0x148);
        const int state = field<int>(obj, 0x364);
        auto question = field(decl, 0x168);
        if (!question) question = field(obj, 0x58);
        if (question && state >= 0 && state <= 2 && !field<unsigned char>(obj, 0x178)) {
            field(obj, 0x58) = field(obj, 0x60) = question;
            if (state != 2) call<void>(change_state, obj, 2);
            field(obj, 0x68) = question;
        }
        if (current_prop(map, item) == prop) align_pickup(prop, origin, anchor);
    } __except(entity_fault(GetExceptionCode())) {}
}

bool slayer_actor(Ptr actor, Ptr origin) {
    __try {
        return field(actor) == module_base() + 0x387f858 && method(actor, 0x288) == origin;
    } __except(entity_fault(GetExceptionCode())) { return false; }
}

bool player_body(Ptr actor, Ptr origin, Position& feet, Position& view) {
    __try {
        if (!slayer_actor(actor, origin) || field<bool>(actor, 0x8c8)) return false;
        call<Position*>(origin, actor, &feet);
        view = field<Position>(actor, 0x157b0);
        return std::isfinite(feet.z) && view.z > feet.z && view.z - feet.z < 2.75f;
    } __except(entity_fault(GetExceptionCode())) { return false; }
}

constexpr float pickup_radius = .8f;

bool overlaps(Ptr prop, Ptr origin, const Position& feet, const Position& view) {
    __try {
        if (!prop || !armed(prop) || !field(prop, 0x158) || !field(field(prop, 0x158), 0x150)) return false;
        Position pos{};
        if (!body_position(prop, origin, pos)) return false;
        const float dx = feet.x - pos.x, dy = feet.y - pos.y;
        return dx * dx + dy * dy <= pickup_radius * pickup_radius && feet.z <= pos.z + 2.1f &&
            view.z >= pos.z + .5f && view.z <= pos.z + 2.35f;
    } __except(entity_fault(GetExceptionCode())) { return false; }
}
}

const Game::Pickup* Game::contact(const Frame& frame, const Campaign& campaign) {
    if (!map || !player || !frame.playing || frame.player != reinterpret_cast<uintptr_t>(player) ||
        frame.save.empty() || frame.save != campaign.progress.save || !campaign.accessible(frame.chapter)) return nullptr;
    const auto& names = catalog.chapters.at(frame.chapter).pickups;
    if (names.empty()) return nullptr;
    Position feet{}, view{};
    if (!player_body(player, entity_origin, feet, view)) return nullptr;
    auto available = [&](Id id) {
        return campaign.locations.contains(id) && !campaign.progress.local.contains(id);
    };
    const auto now = Clock::now();
    if (pickup_map != map || pickup_player != player || pickup_chapter != frame.chapter) {
        pickup_map = map;
        pickup_player = player;
        pickup_chapter = frame.chapter;
        pickups.clear();
        entity_cursor = 0;
        refresh_pickups = {};
    }
    if (now >= refresh_pickups) {
        if (!entity_cursor) {
            marker_cursor = 0;
            scanning.clear();
            seen_pickups.clear();
            by_spawn.clear();
        }
        const auto stop = std::min(0x3ffeu, entity_cursor + 512);
        while (entity_cursor < stop) {
            const unsigned slot = entity_cursor++;
            unsigned spawn;
            const char* name;
            const auto prop = prop_at(map, slot, spawn, name);
            if (!prop || !names.contains(name)) continue;
            auto check = catalog.checks.find({frame.chapter, std::string("tda_check ") + name});
            if (check == catalog.checks.end() || !available(check->second)) continue;
            if (!seen_pickups.insert(check->second).second) {
                pickups.clear();
                entity_cursor = 0;
                refresh_pickups = now + std::chrono::seconds(2);
                return nullptr;
            }
            Position pos{};
            if (body_position(prop, physics_origin, pos)) {
                by_spawn.emplace(spawn & 0xfffffff, scanning.size());
                scanning.push_back({check->second, slot, spawn, name, pos.x, pos.y});
            }
        }
        if (entity_cursor == 0x3ffe) {
            for (int budget = 256; budget; --budget) {
                unsigned spawn;
                if (by_spawn.empty() || !marker_spawn(map, marker_cursor, spawn)) {
                    pickups.swap(scanning);
                    entity_cursor = 0;
                    refresh_pickups = now + std::chrono::seconds(2);
                    break;
                }
                auto match = by_spawn.find(spawn);
                if (match != by_spawn.end())
                    update_marker(map, marker_cursor, scanning[match->second], physics_origin, marker_state);
                ++marker_cursor;
            }
        }
    }
    Pickup* closest = nullptr;
    float best = pickup_radius * pickup_radius;
    for (auto& item : pickups) {
        const float dx = feet.x - item.x, dy = feet.y - item.y;
        const float distance = dx * dx + dy * dy;
        if (distance > best) continue;
        if (now < item.retry || !available(item.id)) continue;
        if (overlaps(current_prop(map, item), physics_origin, feet, view)) {
            closest = &item;
            best = distance;
        }
    }
    if (closest) closest->retry = now + std::chrono::milliseconds(450);
    return closest;
}

bool Game::collect(const Pickup& item, bool (*take)(Ptr, Ptr, bool)) const {
    if (!map || map != pickup_map || !player || player != pickup_player) return false;
    Position feet{}, view{};
    const auto prop = current_prop(map, item);
    return player_body(player, entity_origin, feet, view) && overlaps(prop, physics_origin, feet, view) &&
        call<bool>(can_touch, prop, player) && call<bool>(usable, prop, player) && take(prop, player, true);
}

void Game::visit(Playtest& test, const Campaign& campaign) {
    if (test.route.empty() || !player || !map) return;
    Position feet{}, view{};
    if (!player_body(player, entity_origin, feet, view)) return;
    auto& stop = test.route.front();
    const auto& name = catalog.location_names.at(stop.id);
    auto& [x, y, z] = stop.point;
    auto finish = [&](std::string_view result) {
        report(std::format("{} {} {} ({:.2f}, {:.2f}, {:.2f})", test.touring ? "Tour" : "Next", result, name, x, y, z));
        test.route.pop_front();
        if (test.route.empty() && test.touring) {
            test.touring = false;
            report("Tour complete.");
        }
    };
    if (stop.hooked && campaign.collected(stop.id)) return finish("PASS (pickup hook)");
    if (stop.started == Clock::time_point{} && campaign.collected(stop.id))
        return finish("FAIL (check without pickup hook)");

    auto item = std::ranges::find(pickups, stop.id, &Pickup::id);
    const auto prop = item != pickups.end() && map == pickup_map && player == pickup_player
        ? current_prop(map, *item) : nullptr;
    const auto now = Clock::now();
    if (stop.started == Clock::time_point{}) {
        if (test.touring && !prop) {
            if (entity_cursor) return;
            return finish("UNAVAILABLE (pickup not spawned or no live body)");
        }
        if (test.touring && !armed(prop)) return finish("UNAVAILABLE (pickup inactive)");
        Position pos{};
        if (prop && body_position(prop, physics_origin, pos)) stop.point = {pos.x, pos.y, pos.z};
        static const auto set_view_pos = []() -> Ptr {
            Text text;
            const auto name = text.find("setviewpos", "48 8D 15 ?? ?? ?? ?? 48 89 7C 24 20 48 8B 01 FF 50 18", "setviewpos");
            if (!name || std::memcmp(name - 7, "\x4c\x8d\x05", 3)) return nullptr;
            return text.relative(name);
        }();
        if (!set_view_pos) {
            test.cancel();
            return report("Cannot find the native setviewpos command.");
        }
        // setviewpos takes the eye position, not the player's feet
        const auto sx = std::to_string(x), sy = std::to_string(y), sz = std::to_string(z + view.z - feet.z);
        const Args args{4, {"setviewpos", sx.c_str(), sy.c_str(), sz.c_str()}};
        stop.started = now;
        call<void>(set_view_pos, &args, map);
        return;
    }
    const bool reached = std::hypot(feet.x - x, feet.y - y) < 1.5f && std::abs(feet.z - z) < 3.f;
    if (!test.touring && reached) return finish(stop.pickup ? "arrived" : "arrived (manual interaction)");
    if (now - stop.started < std::chrono::seconds(2)) return;
    if (!test.touring) return finish("FAIL (position not reached)");
    if (campaign.collected(stop.id)) return finish("FAIL (check without pickup hook)");
    if (stop.hooked) return finish("FAIL (pickup without check)");
    if (!prop) return finish("UNAVAILABLE (pickup not spawned or no live body)");
    if (!armed(prop)) return finish("UNAVAILABLE (pickup inactive)");
    finish(reached ? "FAIL (no pickup hook)" : "FAIL (position not reached)");
}
