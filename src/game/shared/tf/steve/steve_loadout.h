//========= Steve (TF2 Realms) ================================================
//
// Steve's hotbar, shared by the client and server.
//
// The keys follow the Engineer's slots ("Steve's Loadout.md"):
//   1 primary     bow, crossbow or ender pearls
//   2 block       wool, ice, planks, end stone or obsidian (the building slot's item)
//   3 melee       sword, diamond axe, diamond pickaxe, netherite hoe or mace
//   4 secondary   TNT, rails, fire charges or a spawn egg
//   then the secondary's sub-items: flint and steel with TNT, up-rails and down-rails with rails
//   then the lead (drags your own mobs along)
//   (blocks, rails and TNT are bought with metal; flint and steel is free)
//
// SteveHotbarSlot_t names an item, not a key: SteveHotbarLayout (tf_weapon_steve.h) maps keys to
// slots for a player's secondary. Ranged, melee and secondary hold the TF2 items Steve's loadout gave
// him (steve/steve_items.h, chosen on TF2's own loadout screen); the rest are his builder's modes.
//
//=============================================================================
#ifndef STEVE_LOADOUT_H
#define STEVE_LOADOUT_H
#ifdef _WIN32
#pragma once
#endif

// Hotbar slots, 0-based. Ranged, melee and secondary stay 0-2: the per-slot cooldowns use those.
enum SteveHotbarSlot_t
{
	STEVE_HOTBAR_RANGED = 0,
	STEVE_HOTBAR_MELEE,
	STEVE_HOTBAR_SECONDARY,
	STEVE_HOTBAR_BLOCK,		// the block picked in the loadout screen's building slot
	STEVE_HOTBAR_FLINT,		// only with TNT
	STEVE_HOTBAR_RAIL_UP,	// only with rails
	STEVE_HOTBAR_RAIL_DOWN,	// only with rails
	STEVE_HOTBAR_LEAD,

	STEVE_HOTBAR_COUNT
};

#endif // STEVE_LOADOUT_H
