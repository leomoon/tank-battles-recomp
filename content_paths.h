#pragma once
#include <array>
#include <cstdint>
#include <optional>
bool tank_battles_init_content(const char* elf);
// Starts once on demand and polls without blocking the native title thread.
std::optional<std::array<uint8_t,32>> tank_battles_campaign_identity();
void tank_battles_register_asset_overrides();
int tank_battles_probe_assets();
