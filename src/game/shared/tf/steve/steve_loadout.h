//========= Steve (TF2 Realms) ================================================
//
// Steve's hotbar, shared by the client and server.
//
// The hotbar parallels the Engineer's slots ("Steve's Loadout.md"):
//   1 primary     bow, crossbow or ender pearls
//   2 melee       sword
//   3 secondary   TNT or fire charges
//   4 flint and steel   5 wool   6 rails   7 up-rails   8 down-rails
//   9 lead (drags your own mobs along)
//   (wool, rails and TNT are bought with metal; flint and steel is free)
//
// Slots 1-3 hold the TF2 items Steve's loadout gave him (steve/steve_items.h,
// chosen on TF2's own loadout screen); slots 4-8 are his builder's modes.
//
//=============================================================================
#ifndef STEVE_LOADOUT_H
#define STEVE_LOADOUT_H
#ifdef _WIN32
#pragma once
#endif

// Hotbar slots, 0-based (the keys are 1-8).
enum SteveHotbarSlot_t
{
	STEVE_HOTBAR_RANGED = 0,
	STEVE_HOTBAR_MELEE,
	STEVE_HOTBAR_SECONDARY,
	STEVE_HOTBAR_FLINT,
	STEVE_HOTBAR_WOOL,
	STEVE_HOTBAR_RAIL,
	STEVE_HOTBAR_RAIL_UP,
	STEVE_HOTBAR_RAIL_DOWN,
	STEVE_HOTBAR_LEAD,

	STEVE_HOTBAR_COUNT
};

#endif // STEVE_LOADOUT_H
