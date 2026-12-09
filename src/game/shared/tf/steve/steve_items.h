//========= Steve (TF2 Realms) ================================================
//
// Steve's items as TF2 items.
//
// Each Minecraft item Steve can carry is an item-schema definition in
// scripts/items/items_steve.txt, merged into TF2's schema when it loads
// (SteveMergeItemSchema, called from CEconItemSchema::BInitSchema). Its
// item_class is a tf_weapon_steve_* entity (tf_weapon_steve.h), so the stock
// loadout screen and CTFPlayer::ManageRegularWeapons hand them out.
//
// Everyone owns every Steve item: SteveAddVirtualItems puts one non-tradable
// copy of each into a player's inventory cache, on the client and the server,
// with a reserved item ID (SteveVirtualItemId) that never reaches Valve's
// inventory web API.
//
//=============================================================================
#ifndef STEVE_ITEMS_H
#define STEVE_ITEMS_H
#ifdef _WIN32
#pragma once
#endif

// Item definition indices: a block TF2's own schema doesn't use (its highest is in the 31000s).
enum SteveItemDef_t
{
	STEVE_ITEMDEF_FIRST			= 60000,

	STEVE_ITEMDEF_BOW			= 60000,	// primary (stock)
	STEVE_ITEMDEF_CROSSBOW		= 60001,
	STEVE_ITEMDEF_ENDER_PEARL	= 60002,

	STEVE_ITEMDEF_TNT			= 60010,	// secondary (stock)
	STEVE_ITEMDEF_RAIL			= 60011,
	STEVE_ITEMDEF_FIRE_CHARGE	= 60012,
	STEVE_ITEMDEF_LADDER		= 60013,
	STEVE_ITEMDEF_WIND_CHARGE	= 60014,	// a jumper: it can't carry the intelligence

	STEVE_ITEMDEF_EGG_ZOMBIE	= 60020,	// secondary: spawn eggs (steve/steve_mob.h), 60020 + steve::MobType
	STEVE_ITEMDEF_EGG_SKELETON	= 60021,
	STEVE_ITEMDEF_EGG_WITHER_SKELETON = 60022,
	STEVE_ITEMDEF_EGG_CREEPER	= 60023,
	STEVE_ITEMDEF_EGG_VINDICATOR = 60024,
	STEVE_ITEMDEF_EGG_RAVAGER	= 60025,
	STEVE_ITEMDEF_EGG_GHAST		= 60026,
	STEVE_ITEMDEF_SUMMON_WITHER	= 60027,	// not an egg: the soul sand and skulls that summon it

	STEVE_ITEMDEF_SWORD			= 60030,	// melee (stock)
	STEVE_ITEMDEF_DIAMOND_AXE	= 60031,	// melee alternates
	STEVE_ITEMDEF_DIAMOND_PICKAXE = 60032,
	STEVE_ITEMDEF_NETHERITE_HOE	= 60033,
	STEVE_ITEMDEF_MACE			= 60034,

	STEVE_ITEMDEF_BUILDER		= 60040,	// wool (stock), flint and steel, up/down rails and the lead: the building slot, picked in the loadout screen
	STEVE_ITEMDEF_ICE			= 60041,	// building slot alternates: another block in place of the wool
	STEVE_ITEMDEF_PLANKS		= 60042,	// crimson planks for RED, warped planks for BLU
	STEVE_ITEMDEF_END_STONE		= 60043,
	STEVE_ITEMDEF_OBSIDIAN		= 60044,

	STEVE_ITEMDEF_LAST			= 60099,
};

// What an item does when held.
enum SteveItemKind_t
{
	STEVE_ITEM_NONE = 0,
	STEVE_ITEM_BOW,
	STEVE_ITEM_CROSSBOW,
	STEVE_ITEM_ENDER_PEARL,
	STEVE_ITEM_TNT,
	STEVE_ITEM_FIRE_CHARGE,
	STEVE_ITEM_RAIL,
	STEVE_ITEM_SWORD,
	STEVE_ITEM_AXE,		// the melee alternates swing like the sword (SteveMeleeTool)
	STEVE_ITEM_PICKAXE,
	STEVE_ITEM_HOE,
	STEVE_ITEM_MACE,		// swings like the sword; a smash from a fall hits much harder and bursts (SteveSwordSwing)
	STEVE_ITEM_BUILDER,
	STEVE_ITEM_SPAWN_EGG,	// SteveItemInfo_t::iMob says which mob
	STEVE_ITEM_LADDER,
	STEVE_ITEM_WIND_CHARGE,	// a gust that blows him and his enemies along the surface it hits
};

struct SteveItemInfo_t
{
	int				iDefIndex;
	SteveItemKind_t	eKind;
	int				iMob;		// steve::MobType for a spawn egg, or -1
	int				iBlock;		// steve::BlockType a building-slot item places with the block key (hotbar key 3), or 0
};

namespace steve { struct MeleeTool; }
// The damage and attack speed of a melee item (the sword, axe, pickaxe, hoe or mace), or NULL for any other item.
const steve::MeleeTool *SteveMeleeTool( SteveItemKind_t eKind );

// The Steve item with this definition index, or NULL.
const SteveItemInfo_t *SteveFindItem( int iDefIndex );
int SteveItemCount();
const SteveItemInfo_t &SteveGetItem( int i );

inline bool IsSteveItemDef( int iDefIndex )
{
	return iDefIndex >= STEVE_ITEMDEF_FIRST && iDefIndex <= STEVE_ITEMDEF_LAST;
}

// Reserved item IDs for the copies everyone owns: "STEV" in the high 32 bits, the
// definition index in the low ones. Real item IDs are far below this.
#define STEVE_VIRTUAL_ITEM_ID_BASE	0x5354455600000000ull
#define STEVE_VIRTUAL_ITEM_ID_MASK	0xFFFFFFFF00000000ull

inline unsigned long long SteveVirtualItemId( int iDefIndex )
{
	return STEVE_VIRTUAL_ITEM_ID_BASE | (unsigned long long)(unsigned int)iDefIndex;
}

inline bool IsSteveVirtualItemId( unsigned long long ulItemID )
{
	return ( ulItemID & STEVE_VIRTUAL_ITEM_ID_MASK ) == STEVE_VIRTUAL_ITEM_ID_BASE;
}

// Backpack positions for the virtual copies: past any real backpack, so they never share a
// cell with a real item (the loadout picker doesn't look at positions).
#define STEVE_VIRTUAL_ITEM_BACKPACK_FIRST	0xF000

class KeyValues;
class CSteamID;
namespace GCSDK { class CSharedObjectCache; }

// Merges scripts/items/items_steve.txt into the raw item schema and lets class 10 (Steve) use items.
void SteveMergeItemSchema( KeyValues *pKVRawDefinition );

// Adds the virtual copy of each Steve item that pCache doesn't have yet.
void SteveAddVirtualItems( GCSDK::CSharedObjectCache *pCache, const CSteamID &steamIDOwner );

#endif // STEVE_ITEMS_H
