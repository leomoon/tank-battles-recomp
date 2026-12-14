#pragma once
#include <cstdint>
extern "C" void tb_battle_pause_poll(void*);
extern "C" void tb_battle_pause_round(void*);
extern "C" void tb_battle_pause_reset();
extern "C" int tb_battle_pause_open(void*);
extern "C" void tb_battle_pause_hold(void*);
extern "C" int tb_battle_pause_admit(void*);
extern "C" int tb_battle_pause_scheduler_continue(void*);
extern "C" int tb_battle_pause_expand(void*);
extern "C" void tb_battle_pause_pack(uint32_t);
extern "C" int tb_battle_pause_frame_advance();
extern "C" int tb_battle_pause_action(void*,uint32_t);
extern "C" int tb_battle_pause_start(void*);
extern "C" void tb_battle_pause_input(void*);
extern "C" void tb_battle_pause_pad_sample(uint32_t port,uint32_t result,uint32_t data);
extern "C" double tb_battle_pause_menu_delta(uint32_t,double);
