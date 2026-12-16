#pragma once
#include "maykr.h"

namespace maykr {
using Ptr = unsigned char*;
using Command = void (*)(const struct Args*, Ptr);
struct Args {
    int count;
    const char* values[512];
};

class Game final : public Engine {
public:
    explicit Game(const Catalog& catalog);
    Ptr pump, execute_args, logic, pickup, charge_target, can_revive, reward_user, purchase_return;
    Ptr projectile_speed;
    std::atomic<float> tempo = 1.f;
    Ptr purchase;
    Ptr find_graph, load_graph, tutorials_enabled, localized, settings_view;
    void show_tutorial_option(Ptr dataset, Ptr view, bool disabled);
    void append_scout(Ptr text, const std::string& reward) const;
    void test_command(std::string_view name);
    bool feed_text(const char* path, Ptr result);
    bool compile_graph(Ptr decls) const;
    std::atomic_bool randomize_keys = false;
    Ptr init_use;
    void prepare_key(Ptr prop) const;
    void set_throw_damage(bool enabled);
    Ptr overlay, overlay_return;
    Ptr new_game, new_game_return, resume, chapter_button, end_button, map_change, lookup;
    Ptr continue_slot, can_continue, continue_check, slot_check;
    Ptr campaign_slots;
    void list_campaign(Ptr screen, const std::string& save, void (*populate)(Ptr));
    bool save_exists(const std::string& save) const;
    Ptr replay_return, replay_fallback, inventory;
    std::string selected_save(Ptr details = nullptr) const;
    Ptr campaign_menu() const;
    Frame menu_save() const;
    Ptr launch_option(int number) const;
    bool occupied(Ptr menu) const;
    void set_tutorials_disabled(bool disabled);
    void exit_level();
    void start_inventory(Ptr actor, bool restore, Id weapon, void (*original)(Ptr, bool)) const;
    void paint(Ptr canvas);
    void clear_notification();
    bool bypass_sigil(Ptr manager);
    bool accepts(Ptr system) const;
    void register_commands(Ptr system, Command handler);
    std::string fixed_command(Ptr context) const;
    std::string pickup_command(Ptr prop, int chapter) const;
    struct Pickup {
        Id id;
        unsigned slot, spawn;
        std::string name;
        float x, y;
        Clock::time_point retry{};
    };
    const Pickup* contact(const Frame& frame, const Campaign& campaign);
    bool collect(const Pickup& item, bool (*take)(Ptr, Ptr, bool)) const;
    std::string purchase_command(Ptr quest, Ptr reward) const;
    std::string identify_purchase(Ptr request, Ptr& actor) const;
    int wallet(Ptr actor, const Price& price) const;
    std::optional<bool> purchased(const Price& price) const override;
    bool targets_ai(Ptr target, Ptr actor) const;
    Frame frame();
    void combat_frame(Frame& state, bool safety);
    bool completed(const std::string& quest) const override;
    void notify(const std::string& message) override;
    void announce(const Notice& message) override;
    void counters(const std::string& text) override;
    Result apply(const Action& action) override;
    Result attempt(const Action& action, const Intent& persist) override;
    int settled_balance(const Action& action) override;
    bool restore(const Action& action) override;
    bool death(bool hardcore) override;
    int player_state = 0;
    Ptr map = nullptr;
private:
    const Catalog& catalog;
    Ptr system = nullptr, world, player = nullptr;
    Ptr physics_origin, entity_origin, can_touch, usable, marker_state;
    Ptr pickup_map = nullptr, pickup_player = nullptr;
    int pickup_chapter = 0;
    Clock::time_point refresh_pickups{};
    std::vector<Pickup> pickups;
    std::atomic<Ptr> remote_death = nullptr;
    std::atomic<uint64_t> deadline = 0;
    Ptr quest_list() const;
    Ptr commands, dispatch, user_system, local_user, active_slot, save_system, noclip, intern;
    Ptr save_list, save_map;
    Ptr selected_slot(uint32_t& user) const;
    Ptr menu_system, get_campaign_menu, details, launch_type, inventory_type, tutorials;
    Ptr tutorial_setting = nullptr, settings_type;
    std::atomic<Ptr> hidden_tutorials = nullptr;
    int saved_tutorials = 0;
    Ptr give, perk_type, find_decl, owns_perk, add_perk, activate_perk;
    Ptr throw_type, damage_type, pickup_type, marker_type;
    Ptr throw_map = nullptr;
    bool throw_enabled = true;
    Ptr stat_id, balance, credit, quest_system, unlock, life_item, add_life, difficulty;
    Ptr slot_stats, stat_record, notarget, ai_event, post_event;
    Ptr entity_type, spawn_entity, status_type, gain_status, find_status, set_entity;
    Ptr in_combat, speed_settings, projectile_type, empty_string;
    Ptr effects_player = nullptr, effects_map = nullptr;
    Ptr jam = nullptr, rust = nullptr;
    int64_t last_parry = 0;
    Clock::time_point stable_since{}, tempo_end{};
    void update_debuffs(bool cancel);
    Result launch_surge(const std::string& key, const Intent& persist);
    Result spawn_reward(const Action& action, const Intent& persist);
    Result adaptive_ammo();
    Ptr notification_type, notification_menu, show_notification;
    struct Credit { int before; Clock::time_point deadline; };
    std::map<std::string, Credit> pending_credits;
    struct Footprint { float x, y, z; };
    struct Formation {
        size_t receipt;
        Footprint center;
        float step_x, step_y;
    };
    std::optional<Formation> formation;
    Ptr spawn(Ptr decl, const Footprint& point) const;
    std::deque<Footprint> trail;
    Clock::time_point next_spawn{};
    Ptr purchase_step, quest_player;
    Ptr console_print, is_ai, pin_index, pin_value;
    Ptr draw_string;
    std::mutex display;
    void show(const char* name);
    std::string feed_title, feed_detail, progress_text;
    std::string banner, last_notice;
    Clock::time_point visible_until{};
};

void log_line(std::string_view message) noexcept;
bool supported_build();
void start() noexcept;
}
