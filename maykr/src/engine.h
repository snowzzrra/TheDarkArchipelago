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
    Ptr pump, logic, can_revive;
    Ptr overlay, overlay_return;
    Ptr new_game, new_game_return, resume, chapter_button, end_button, map_change, lookup;
    Ptr replay_return, replay_fallback, inventory;
    std::string selected_save() const;
    int saved_chapter() const;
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
    Frame frame();
    bool completed(const std::string& quest) const override;
    void notify(const std::string& message) override;
    Result apply(const Action& action) override;
    bool death(bool hardcore) override;
    int player_state = 0;
    Ptr map = nullptr;
private:
    const Catalog& catalog;
    Ptr system = nullptr, world, player = nullptr;
    std::atomic<Ptr> remote_death = nullptr;
    std::atomic<uint64_t> deadline = 0;
    Ptr quest_list() const;
    Ptr commands, dispatch, user_system, local_user, active_slot, difficulty;
    Ptr menu_system, details, can_continue, launch_type, inventory_type, tutorials;
    Ptr tutorial_setting = nullptr;
    int saved_tutorials = 0;
    Ptr give, perk_type, find_decl, owns_perk, add_perk, activate_perk;
    Ptr stat_id, balance, credit, quest_system, unlock, life_item, add_life;
    Ptr console_print, node_enabled, pin_index, pin_value;
    Ptr draw_string;
    std::mutex display;
    std::string banner;
    Clock::time_point visible_until{};
};

void log_line(std::string_view message) noexcept;
bool supported_build();
void start() noexcept;
}
