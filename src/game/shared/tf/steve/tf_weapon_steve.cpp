//========= Steve (TF2 Realms) ================================================
//
// Steve's items as TF2 weapon entities. See tf_weapon_steve.h.
//
//=============================================================================
#include "cbase.h"
#include "steve/tf_weapon_steve.h"
#include "steve/steve_loadout.h"
#include "tier0/valve_minmax_off.h"
#include "steve/block_state.h"
#include "tier0/valve_minmax_on.h"
#include "tf_gamerules.h"

#ifdef CLIENT_DLL
#include "c_tf_player.h"
#else
#include "tf_player.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

IMPLEMENT_NETWORKCLASS_ALIASED( TFSteveWeapon, DT_TFSteveWeapon )

BEGIN_NETWORK_TABLE( CTFSteveWeapon, DT_TFSteveWeapon )
END_NETWORK_TABLE()

BEGIN_PREDICTION_DATA( CTFSteveWeapon )
END_PREDICTION_DATA()

// One entity name per item on the server, so each loads its own weapon script
// (scripts/tf_weapon_steve_*.txt) and kills name the right item. The client creates
// weapons from their network class and can only link a class to one name; it never
// reads anything from these scripts that differs between items.
LINK_ENTITY_TO_CLASS( tf_weapon_steve_bow, CTFSteveWeapon );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_bow );
#ifdef GAME_DLL
LINK_ENTITY_TO_CLASS( tf_weapon_steve_crossbow, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_pearl, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_tnt, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_rail, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_ladder, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_fireball, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_sword, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_axe, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_pickaxe, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_hoe, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_mace, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_wind_charge, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_builder, CTFSteveWeapon );
LINK_ENTITY_TO_CLASS( tf_weapon_steve_spawn_egg, CTFSteveWeapon );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_crossbow );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_pearl );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_tnt );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_rail );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_ladder );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_fireball );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_sword );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_axe );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_pickaxe );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_hoe );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_mace );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_wind_charge );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_builder );
PRECACHE_WEAPON_REGISTER( tf_weapon_steve_spawn_egg );
#endif

SteveItemKind_t CTFSteveWeapon::GetSteveItemKind( void )
{
	CEconItemView *pItem = GetAttributeContainer()->GetItem();
	const SteveItemInfo_t *pInfo = pItem && pItem->IsValid() ? SteveFindItem( pItem->GetItemDefIndex() ) : NULL;
	return pInfo ? pInfo->eKind : STEVE_ITEM_NONE;
}

int CTFSteveWeapon::GetSteveMob( void )
{
	CEconItemView *pItem = GetAttributeContainer()->GetItem();
	const SteveItemInfo_t *pInfo = pItem && pItem->IsValid() ? SteveFindItem( pItem->GetItemDefIndex() ) : NULL;
	return pInfo ? pInfo->iMob : -1;
}

int CTFSteveWeapon::GetSteveBlock( void )
{
	CEconItemView *pItem = GetAttributeContainer()->GetItem();
	const SteveItemInfo_t *pInfo = pItem && pItem->IsValid() ? SteveFindItem( pItem->GetItemDefIndex() ) : NULL;
	return pInfo && pInfo->iBlock ? pInfo->iBlock : (int)steve::BlockType::Wool;
}

static int SteveHotbarLoadoutSlot( int iHotbarSlot )
{
	switch ( iHotbarSlot )
	{
	case STEVE_HOTBAR_RANGED:		return LOADOUT_POSITION_PRIMARY;
	case STEVE_HOTBAR_MELEE:		return LOADOUT_POSITION_MELEE;
	case STEVE_HOTBAR_SECONDARY:	return LOADOUT_POSITION_SECONDARY;
	default:						return LOADOUT_POSITION_BUILDING;	// the block, flint and steel, up/down rails and the lead
	}
}

CTFSteveWeapon *SteveHotbarWeapon( CTFPlayer *pPlayer, int iHotbarSlot )
{
	if ( !pPlayer || iHotbarSlot < 0 || iHotbarSlot >= STEVE_HOTBAR_COUNT )
		return NULL;
	return dynamic_cast< CTFSteveWeapon * >( pPlayer->GetEntityForLoadoutSlot( SteveHotbarLoadoutSlot( iHotbarSlot ) ) );
}

int SteveSlotBlock( CTFPlayer *pPlayer )
{
	CTFSteveWeapon *pWeapon = SteveHotbarWeapon( pPlayer, STEVE_HOTBAR_BLOCK );
	return pWeapon ? pWeapon->GetSteveBlock() : (int)steve::BlockType::Wool;
}

int SteveHotbarMob( CTFPlayer *pPlayer, int iHotbarSlot )
{
	CTFSteveWeapon *pWeapon = SteveHotbarWeapon( pPlayer, iHotbarSlot );
	return pWeapon ? pWeapon->GetSteveMob() : -1;
}

SteveItemKind_t SteveHotbarKind( CTFPlayer *pPlayer, int iHotbarSlot )
{
	CTFSteveWeapon *pWeapon = SteveHotbarWeapon( pPlayer, iHotbarSlot );
	const SteveItemKind_t eKind = pWeapon ? pWeapon->GetSteveItemKind() : STEVE_ITEM_NONE;
	if ( eKind != STEVE_ITEM_NONE )
		return eKind;

	// No weapon (yet): the stock items, so the hotbar still works.
	switch ( iHotbarSlot )
	{
	case STEVE_HOTBAR_RANGED:		return STEVE_ITEM_BOW;
	case STEVE_HOTBAR_MELEE:		return STEVE_ITEM_SWORD;
	case STEVE_HOTBAR_SECONDARY:	return STEVE_ITEM_TNT;
	default:						return iHotbarSlot >= 0 && iHotbarSlot < STEVE_HOTBAR_COUNT ? STEVE_ITEM_BUILDER : STEVE_ITEM_NONE;
	}
}

bool SteveMedieval()
{
	return TFGameRules() && TFGameRules()->IsInMedievalMode();
}

int SteveHotbarLayout( CTFPlayer *pPlayer, int *pSlots )
{
	int n = 0;
	if ( SteveMedieval() )	// no ranged weapon, TNT, rails or mobs (so no lead)
	{
		pSlots[n++] = STEVE_HOTBAR_MELEE;
		pSlots[n++] = STEVE_HOTBAR_BLOCK;
		return n;
	}
	pSlots[n++] = STEVE_HOTBAR_RANGED;
	pSlots[n++] = STEVE_HOTBAR_BLOCK;
	pSlots[n++] = STEVE_HOTBAR_MELEE;	// next to the secondary, so mace and wind charge combos are one key apart
	pSlots[n++] = STEVE_HOTBAR_SECONDARY;
	switch ( SteveHotbarKind( pPlayer, STEVE_HOTBAR_SECONDARY ) )
	{
	case STEVE_ITEM_TNT:
		pSlots[n++] = STEVE_HOTBAR_FLINT;
		break;
	case STEVE_ITEM_RAIL:
		pSlots[n++] = STEVE_HOTBAR_RAIL_UP;
		pSlots[n++] = STEVE_HOTBAR_RAIL_DOWN;
		break;
	default:
		break;
	}
	pSlots[n++] = STEVE_HOTBAR_LEAD;
	return n;
}

int SteveHotbarResolve( CTFPlayer *pPlayer, int iSlot )
{
	int slots[STEVE_HOTBAR_COUNT];
	const int n = SteveHotbarLayout( pPlayer, slots );
	for ( int i = 0; i < n; ++i )
	{
		if ( slots[i] == iSlot )
			return iSlot;
	}
	return SteveMedieval() ? STEVE_HOTBAR_MELEE : STEVE_HOTBAR_SECONDARY;
}
