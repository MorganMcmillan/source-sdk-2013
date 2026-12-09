//========= Steve (TF2 Realms) ================================================
//
// Steve's items as TF2 items: the definition table, the schema merge and the
// virtual copies everyone owns (see steve_items.h).
//
//=============================================================================
#include "cbase.h"
#include "steve/steve_items.h"
#include "tier0/valve_minmax_off.h"
#include "steve/weapons.h"
#include "tier0/valve_minmax_on.h"
#include "tf_shareddefs.h"
#include "econ_item_system.h"
#include "econ_item_schema.h"
#include "game_item_schema.h"
#include "econ_item.h"
#include "gcsdk/sharedobjectcache.h"
#include "filesystem.h"
#include "KeyValues.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

struct SteveItemEntry_t
{
	SteveItemInfo_t	info;
	bool			bStock;		// a base item: everyone has it without owning a copy
};

static const SteveItemEntry_t s_SteveItems[] =
{
	{ { STEVE_ITEMDEF_BOW,			STEVE_ITEM_BOW,			-1, 0 },	true },
	{ { STEVE_ITEMDEF_CROSSBOW,		STEVE_ITEM_CROSSBOW,	-1, 0 },	false },
	{ { STEVE_ITEMDEF_ENDER_PEARL,	STEVE_ITEM_ENDER_PEARL,	-1, 0 },	false },
	{ { STEVE_ITEMDEF_TNT,			STEVE_ITEM_TNT,			-1, 0 },	true },
	{ { STEVE_ITEMDEF_RAIL,		STEVE_ITEM_RAIL,		-1, 0 },	false },
	{ { STEVE_ITEMDEF_FIRE_CHARGE,	STEVE_ITEM_FIRE_CHARGE,	-1, 0 },	false },
	{ { STEVE_ITEMDEF_LADDER,		STEVE_ITEM_LADDER,		-1, 0 },	false },
	{ { STEVE_ITEMDEF_WIND_CHARGE,	STEVE_ITEM_WIND_CHARGE,	-1, 0 },	false },
	{ { STEVE_ITEMDEF_EGG_ZOMBIE,	STEVE_ITEM_SPAWN_EGG,	0, 0 },	false },	// steve::MobType::Zombie
	{ { STEVE_ITEMDEF_EGG_SKELETON,	STEVE_ITEM_SPAWN_EGG,	1, 0 },	false },	// steve::MobType::Skeleton
	{ { STEVE_ITEMDEF_EGG_WITHER_SKELETON, STEVE_ITEM_SPAWN_EGG, 2, 0 },	false },	// steve::MobType::WitherSkeleton
	{ { STEVE_ITEMDEF_EGG_CREEPER,	STEVE_ITEM_SPAWN_EGG,	3, 0 },	false },	// steve::MobType::Creeper
	{ { STEVE_ITEMDEF_EGG_VINDICATOR, STEVE_ITEM_SPAWN_EGG,	4, 0 },	false },	// steve::MobType::Vindicator
	{ { STEVE_ITEMDEF_EGG_RAVAGER,	STEVE_ITEM_SPAWN_EGG,	5, 0 },	false },	// steve::MobType::Ravager
	{ { STEVE_ITEMDEF_EGG_GHAST,	STEVE_ITEM_SPAWN_EGG,	6, 0 },	false },	// steve::MobType::Ghast
	{ { STEVE_ITEMDEF_SUMMON_WITHER, STEVE_ITEM_SPAWN_EGG,	7, 0 },	false },	// steve::MobType::Wither (used like an egg)
	{ { STEVE_ITEMDEF_SWORD,		STEVE_ITEM_SWORD,		-1, 0 },	true },
	{ { STEVE_ITEMDEF_DIAMOND_AXE,	STEVE_ITEM_AXE,			-1, 0 },	false },
	{ { STEVE_ITEMDEF_DIAMOND_PICKAXE, STEVE_ITEM_PICKAXE,	-1, 0 },	false },
	{ { STEVE_ITEMDEF_NETHERITE_HOE, STEVE_ITEM_HOE,		-1, 0 },	false },
	{ { STEVE_ITEMDEF_MACE,			STEVE_ITEM_MACE,		-1, 0 },	false },
	{ { STEVE_ITEMDEF_BUILDER,		STEVE_ITEM_BUILDER,		-1, (int)steve::BlockType::Wool },	true },
	{ { STEVE_ITEMDEF_ICE,			STEVE_ITEM_BUILDER,		-1, (int)steve::BlockType::Ice },	false },
	{ { STEVE_ITEMDEF_PLANKS,		STEVE_ITEM_BUILDER,		-1, (int)steve::BlockType::Planks },	false },
	{ { STEVE_ITEMDEF_END_STONE,	STEVE_ITEM_BUILDER,		-1, (int)steve::BlockType::EndStone },	false },
	{ { STEVE_ITEMDEF_OBSIDIAN,	STEVE_ITEM_BUILDER,		-1, (int)steve::BlockType::Obsidian },	false },
};

const steve::MeleeTool *SteveMeleeTool( SteveItemKind_t eKind )
{
	switch ( eKind )
	{
	case STEVE_ITEM_SWORD:	return &steve::kSword;
	case STEVE_ITEM_AXE:	return &steve::kDiamondAxe;
	case STEVE_ITEM_PICKAXE: return &steve::kDiamondPickaxe;
	case STEVE_ITEM_HOE:	return &steve::kNetheriteHoe;
	case STEVE_ITEM_MACE:	return &steve::kMace;
	default:				return NULL;
	}
}

const SteveItemInfo_t *SteveFindItem( int iDefIndex )
{
	if ( !IsSteveItemDef( iDefIndex ) )
		return NULL;
	for ( int i = 0; i < ARRAYSIZE( s_SteveItems ); ++i )
	{
		if ( s_SteveItems[i].info.iDefIndex == iDefIndex )
			return &s_SteveItems[i].info;
	}
	return NULL;
}

int SteveItemCount()
{
	return ARRAYSIZE( s_SteveItems );
}

const SteveItemInfo_t &SteveGetItem( int i )
{
	Assert( i >= 0 && i < ARRAYSIZE( s_SteveItems ) );
	return s_SteveItems[i].info;
}

//-----------------------------------------------------------------------------
// Schema: TF2's items_game.txt stops at class 9, so Steve's definitions are
// merged in from the mod's own file before the schema is parsed. Entries in
// items_steve.txt replace same-named entries in the same block.
//-----------------------------------------------------------------------------
void SteveMergeItemSchema( KeyValues *pKVRawDefinition )
{
	if ( !pKVRawDefinition )
		return;

	// game_info's last_valid_class decides which classes can equip anything (IsValidClass).
	KeyValues *pGameInfo = pKVRawDefinition->FindKey( "game_info" );
	if ( pGameInfo && pGameInfo->GetInt( "last_valid_class" ) < TF_CLASS_STEVE )
	{
		pGameInfo->SetInt( "last_valid_class", TF_CLASS_STEVE );
	}

	KeyValues *pSteve = new KeyValues( "items_steve" );
	if ( !pSteve->LoadFromFile( g_pFullFileSystem, "scripts/items/items_steve.txt", "GAME" ) )
	{
		Warning( "Steve: couldn't load scripts/items/items_steve.txt; Steve's items won't exist.\n" );
		pSteve->deleteThis();
		return;
	}

	FOR_EACH_TRUE_SUBKEY( pSteve, pSection )
	{
		KeyValues *pDest = pKVRawDefinition->FindKey( pSection->GetName(), true );
		FOR_EACH_TRUE_SUBKEY( pSection, pEntry )
		{
			KeyValues *pOld = pDest->FindKey( pEntry->GetName() );
			if ( pOld )
			{
				pDest->RemoveSubKey( pOld );
				pOld->deleteThis();
			}
			pDest->AddSubKey( pEntry->MakeCopy() );
		}
	}
	pSteve->deleteThis();
}

//-----------------------------------------------------------------------------
// Virtual items: one copy of every non-stock Steve item, owned by everyone.
// Called when an inventory cache is (re)subscribed, on the client for the local
// player and on the server for each player, before the inventory reads the cache.
//-----------------------------------------------------------------------------
void SteveAddVirtualItems( GCSDK::CSharedObjectCache *pCache, const CSteamID &steamIDOwner )
{
	if ( !pCache || !GetItemSchema() )
		return;

	for ( int i = 0; i < ARRAYSIZE( s_SteveItems ); ++i )
	{
		const SteveItemEntry_t &entry = s_SteveItems[i];
		if ( entry.bStock )
			continue;
		if ( !GetItemSchema()->GetItemDefinition( entry.info.iDefIndex ) )
			continue;	// items_steve.txt is missing or out of date

		const itemid_t ulItemID = SteveVirtualItemId( entry.info.iDefIndex );
		CEconItem soIndex;
		soIndex.SetItemID( ulItemID );
		if ( pCache->FindSharedObject( soIndex ) )
			continue;

		CEconItem *pItem = new CEconItem();
		pItem->SetItemID( ulItemID );
		pItem->SetOriginalID( ulItemID );
		pItem->SetAccountID( steamIDOwner.GetAccountID() );
		pItem->SetDefinitionIndex( entry.info.iDefIndex );
		pItem->SetItemLevel( 1 );
		pItem->SetQuality( AE_UNIQUE );
		pItem->SetOrigin( kEconItemOrigin_Achievement );
		pItem->SetInventoryToken( kBackendPosition_NewFormat | ( STEVE_VIRTUAL_ITEM_BACKPACK_FIRST + i ) );
		pItem->SetFlags( kEconItemFlag_CannotTrade | kEconItemFlag_CannotBeUsedInCrafting | kEconItemFlag_NonEconomy );
		if ( !pCache->AddObject( pItem ) )
		{
			delete pItem;
		}
	}
}
