namespace {
struct EntityHandle {
    unsigned id = 0x1fffffe;
    Ptr actor = nullptr, links[2]{};
};

struct Fight {
    bool active = false, boss = false;
};

// the game's own combat check only covers locked arenas
Fight nearby_fight(Ptr map, const Position& feet) {
    Fight fight;
    const auto entries = field(map, 0x2cba48);
    const int count = field<int>(map, 0x2cba50);
    if (!entries || count <= 0 || count > 1024) return fight;
    for (int i = 0; i < count; ++i) {
        const auto encounter = field(entries, i * sizeof(EntityHandle) + 8);
        if (!encounter || field(encounter) != module_base() + 0x361d9c0) continue;
        const int state = field<int>(encounter, 0x5a8), scale = field<int>(encounter, 0x610);
        if (state <= 0 || state == 4 || state == 7) continue;
        fight.boss |= scale >= 11 && scale <= 17;
        if (field<int>(encounter, 0x91c)) continue;
        fight.active |= field<int>(encounter, 0x918) != 0;
        const auto demons = field(encounter, 0xa00);
        const int alive = field<int>(encounter, 0xa08);
        if (!demons || alive > 1024) continue;
        for (int j = 0; j < alive && !fight.active; ++j) {
            const auto demon = field(demons, j * 0x150 + 0x18);
            if (!demon) continue;
            Position pos{};
            call<Position*>(method(demon, 0x288), demon, &pos);
            fight.active = std::hypot(pos.x - feet.x, pos.y - feet.y, pos.z - feet.z) < 30.f;
        }
    }
    return fight;
}

bool stable_ground(Ptr player) {
    const auto physics = field(player, 0x2da8);
    if (!physics) return false;
    const auto ground = field<Position>(physics, 0x7f8);
    return std::hypot(ground.x, ground.y, ground.z) < .01f &&
        field<bool>(player, 0xd3b0) && field<bool>(physics, 0x860) &&
        !field<bool>(physics, 0x5bc) && !field<bool>(physics, 0x861) && !field<bool>(physics, 0x9b8) &&
        !field<bool>(physics, 0xa12) && !field<bool>(player, 0x1cdb2) && !field<bool>(player, 0x1cdb3) &&
        !field<bool>(player, 0x1587d) && !field<int>(player, 0x217c8 + 0x28) &&
        !field<unsigned char>(player, 0x37e20) && field<int>(player, 0x1d598 + 0x4178) == -1;
}
}

void Game::combat_frame(Frame& state, bool safety) {
    const auto now = Clock::now();
    if (effects_player != player || effects_map != map) {
        effects_player = player;
        effects_map = map;
        rust = jam = nullptr;
        tempo_end = next_spawn = stable_since = fight_end = {};
        formation.reset();
        trail.clear();
    }
    state.on_foot = state.player && catalog.chapters.at(state.chapter).slayer &&
        slayer_actor(player, entity_origin);
    const bool slayer = state.playing && state.on_foot;
    Position feet{}, view{};
    const bool body = slayer && player_body(player, entity_origin, feet, view);
    const auto fight = body ? nearby_fight(map, feet) : Fight{};
    if (fight.active) fight_end = now + std::chrono::seconds(5);
    state.combat = body && now < fight_end;
    if (body && stable_ground(player)) {
        if (stable_since == Clock::time_point{}) stable_since = now;
        state.safe_combat = fight.active && !fight.boss && now - stable_since >= std::chrono::milliseconds(500);
        if (trail.empty() || std::hypot(feet.x - trail.back().x, feet.y - trail.back().y) > .5f)
            trail.push_back({feet.x, feet.y, feet.z});
        if (trail.size() > 48) trail.pop_front();
    } else {
        stable_since = {};
        formation.reset();
        trail.clear();
    }
    const bool cancel = safety && !state.safe_combat;
    if (cancel || now >= tempo_end || !slayer) {
        tempo = 1.f;
        tempo_end = {};
    }
    if (slayer && (rust || jam)) update_debuffs(cancel);
}

void Game::update_debuffs(bool cancel) {
    auto statuses = call<Ptr>(method(player, 0x1168), player);
    if (!statuses) return;
    auto update = [&](Ptr& decl, bool stop) {
        if (!decl) return;
        auto effect = call<Ptr>(find_status, statuses, decl);
        if (!effect || !call<bool>(method(effect, 0x100), effect)) decl = nullptr;
        else if (stop) {
            call<void>(method(effect, 0x120), effect);
            decl = nullptr;
        }
    };
    update(rust, cancel || field<int64_t>(player, 0x2f9b0 + 0x30) > last_parry);
    update(jam, cancel);
}

Result Game::adaptive_ammo() {
    const Action* refill = nullptr;
    double lowest = 1;
    for (const auto& [name, pool] : catalog.ammo_pools) {
        for (const auto& [weapon, clip] : pool.weapons) {
            const auto owned = in_inventory(player, weapon);
            if (!owned) return Result::retry;
            if (!*owned) continue;
            // shared pools use the weapon's upgraded clip capacity
            const auto ammo = inventory_item(player, clip);
            if (!ammo) return Result::retry;
            if (!*ammo) continue;
            const int remaining = call<int>(method(*ammo, 0x168), *ammo);
            const int capacity = call<int>(method(*ammo, 0x170), *ammo);
            if (capacity <= 0 || remaining < 0) continue;
            const double fraction = double(remaining) / capacity;
            if (fraction < lowest) {
                lowest = fraction;
                refill = &pool.refill;
            }
        }
    }
    return refill ? apply(*refill) : Result::applied;
}

Ptr Game::spawn(Ptr decl, const Footprint& point) const {
    struct Spawn {
        Ptr pad[2], owner, unused;
        Footprint position;
        Ptr decl;
        EntityHandle result;
    } request{};
    static_assert(offsetof(Spawn, result) == 0x38);
    request.owner = field(player, 0xa8);
    request.position = point;
    request.decl = decl;
    call<void>(spawn_entity, &request, player);
    const auto actor = request.result.actor;
    // the engine links the temporary handle into the entity until we release it
    if (actor) call<void>(set_entity, &request.result, Ptr{});
    return actor;
}

Result Game::spawn_reward(const Action& action, const Intent& persist) {
    Position feet{}, view{};
    if (!player_body(player, entity_origin, feet, view) || !field(map, 0x255b58) ||
        !field(player, 0xa8) || field(field(player, 0xa8)) != map) return Result::retry;
    const auto decl = call<Ptr>(find_decl, entity_type, action.key.c_str(), 1);
    if (!decl || !field(decl, 0x108)) return Result::retry;
    if (action.kind == Action::boost) {
        if (!persist()) return Result::saving;
        // the game creates props later, so there is no actor to check here
        spawn(decl, {feet.x, feet.y, feet.z + .5f});
        return Result::applied;
    }
    if (Clock::now() < next_spawn) return Result::retry;
    const bool line = action.formation_size > 1;
    const bool flying = action.key == "ai/fodder/lostsoul";
    auto suitable = [&](const Footprint& p) {
        const auto distance = std::hypot(feet.x - p.x, feet.y - p.y);
        const float minimum = line || flying ? 8.f : 3.f;
        return distance >= minimum && distance <= minimum + 4.f && std::abs(feet.z - p.z) < .55f;
    };
    if (!line || !formation || formation->receipt != action.receipt || !suitable(formation->center)) {
        auto spot = std::find_if(trail.rbegin(), trail.rend(), suitable);
        if (spot == trail.rend()) return Result::retry;
        const float dx = feet.x - spot->x, dy = feet.y - spot->y;
        const float spacing = 2.f / std::hypot(dx, dy);
        formation = Formation{action.receipt, *spot, -dy * spacing, dx * spacing};
    }
    auto point = formation->center;
    const auto offset = action.member - action.formation_size / 2;
    point.x += offset * formation->step_x;
    point.y += offset * formation->step_y;
    if (flying) point.z += 2.f;
    if (!persist()) return Result::saving;
    if (!spawn(decl, point)) return Result::retry;
    if (action.member + 1 == action.formation_size) {
        formation.reset();
        next_spawn = Clock::now() + std::chrono::seconds(4);
        trail.clear();
    }
    return Result::applied;
}

Result Game::launch_surge(const std::string& key, const Intent& persist) {
    if (!field(player, 0xa8) || field(field(player, 0xa8)) != map ||
        !field(map, 0x255b58)) return Result::retry;
    auto decl = call<Ptr>(find_decl, projectile_type, key.c_str(), 1);
    if (!decl || !field(decl, 0x320) || !field(field(decl, 0x320), 0x108)) return Result::retry;
    const auto eye = field<Position>(player, 0x157b0), forward = field<Position>(player, 0x157bc);
    Ptr attacker = nullptr;
    Position origin{};
    float best = .45f;
    for (unsigned slot = 0; slot < 0x3ffe; ++slot) {
        auto ai = field(map, 0x1648 + slot * 8);
        if (!ai || !call<bool>(is_ai, ai) || !field(ai, 0xa8) || field(field(ai, 0xa8)) != map ||
            (field<unsigned>(ai, 0x138) & 1)) continue;
        Position pos{};
        call<Position*>(method(ai, 0x288), ai, &pos);
        const float dx = pos.x - eye.x, dy = pos.y - eye.y;
        const float distance = std::hypot(dx, dy);
        if (distance < 10.f || distance > 30.f || std::abs(pos.z + 1.5f - eye.z) > 2.f) continue;
        const float dot = (dx * forward.x + dy * forward.y) / distance;
        if (dot <= best) continue;
        best = dot;
        attacker = ai;
        origin = {pos.x - dx / distance, pos.y - dy / distance, eye.z};
    }
    if (!attacker) return Result::retry;
    if (!persist()) return Result::saving;
    auto shot = spawn(field(decl, 0x320), {origin.x, origin.y, origin.z});
    if (!shot || field(shot) != module_base() + 0x396b160) return Result::uncertain;
    const float dx = eye.x - origin.x, dy = eye.y - origin.y, distance = std::hypot(dx, dy);
    const Position axis[]{{dx / distance, dy / distance, 0}, {-dy / distance, dx / distance, 0}, {0, 0, 1}};
    struct Target {
        int type;
        Position position;
        EntityHandle entity;
        int joint;
        Ptr group;
    } target{1, eye, {}, -1, field(empty_string)};
    static_assert(sizeof(Target) == 0x40);
    struct Deferred { Ptr group; uint64_t flags; } deferred{field(empty_string), 0};
    int64_t time{};
    call<void>(method(map, 0x308), map, &time, 1);
    float speed = field<float>(decl, 0x4f4) * call<float>(projectile_speed, attacker, decl);
    call<void>(set_entity, &target.entity, player);
    const bool fired = call<bool>(method(shot, 0x14e8), shot, attacker, &origin, axis, &target, &speed,
                                  &time, &time, -1, &deferred);
    call<void>(set_entity, &target.entity, Ptr{});
    return fired ? Result::applied : Result::uncertain;
}
