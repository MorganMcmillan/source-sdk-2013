//========= Steve (TF2 Realms) ================================================
//
// Steve's items as TF2 weapon entities (one C++ class, one entity name per item):
//
//   tf_weapon_steve_bow, _crossbow, _pearl       primary
//   tf_weapon_steve_tnt, _rail, _rod, _fireball, _wind_charge   secondary
//   tf_weapon_steve_spawn_egg                     secondary: every mob's egg (the item says which mob)
//   tf_weapon_steve_sword, _axe, _pickaxe, _hoe, _mace   melee
//   tf_weapon_steve_builder                       building slot: wool, flint and steel, up/down rails and the lead
//
// They exist so Steve's loadout is TF2's own (item schema, loadout screen,
// ManageRegularWeapons) and so kills credit the right weapon. They don't fire:
// Steve's clicks go through steve_weapons_server.cpp, which asks which item is in
// the held hotbar slot (SteveHotbarKind). They're never drawn; Steve draws his
// own held item (c_steve_grid.cpp).
//
//=============================================================================
#ifndef TF_WEAPON_STEVE_H
#define TF_WEAPON_STEVE_H
#ifdef _WIN32
#pragma once
#endif

#include "tf_weaponbase.h"
#include "steve/steve_items.h"

#ifdef CLIENT_DLL
#define CTFSteveWeapon C_TFSteveWeapon
#ifndef CTFPlayer
#define CTFPlayer C_TFPlayer
#endif
#endif

class CTFSteveWeapon : public CTFWeaponBase
{
public:
	DECLARE_CLASS( CTFSteveWeapon, CTFWeaponBase );
	DECLARE_NETWORKCLASS();
	DECLARE_PREDICTABLE();

	virtual int		GetWeaponID( void ) const OVERRIDE { return TF_WEAPON_STEVE; }

	// Steve's clicks are handled outside TF's weapon code.
	virtual void	PrimaryAttack( void ) OVERRIDE {}
	virtual void	SecondaryAttack( void ) OVERRIDE {}
	virtual void	ItemPostFrame( void ) OVERRIDE {}
	virtual bool	HasAmmo( void ) OVERRIDE { return true; }
	virtual bool	VisibleInWeaponSelection( void ) OVERRIDE { return false; }

	// What this item does, from its item definition.
	SteveItemKind_t	GetSteveItemKind( void );
	// The mob a spawn egg makes (steve::MobType), or -1.
	int				GetSteveMob( void );
	// The steve::BlockType a building-slot item places (steve::BlockType::Wool for anything else).
	int				GetSteveBlock( void );

#ifdef CLIENT_DLL
	virtual bool	ShouldDraw( void ) OVERRIDE { return false; }
	virtual int		DrawModel( int flags ) OVERRIDE { return 0; }
	virtual ShadowType_t ShadowCastType( void ) OVERRIDE { return SHADOWS_NONE; }
#endif
};

class CTFPlayer;

// The item in one of Steve's hotbar slots (SteveHotbarSlot_t), from the weapons the server gave him.
// Slots 1 and 3 fall back to the stock bow and TNT if no weapon is found (e.g. the schema didn't load).
SteveItemKind_t SteveHotbarKind( CTFPlayer *pPlayer, int iHotbarSlot );

// Medieval mode: Steve has only the sword and his block (no ranged, secondary, mobs or lead).
bool SteveMedieval();

// The hotbar's keys in order (1 = pSlots[0]): ranged, melee, block, the secondary, its sub-items
// (flint and steel with TNT; up- and down-rails with rails), then the lead. Returns how many keys.
// In Medieval mode: melee, block.
// pSlots needs room for STEVE_HOTBAR_COUNT.
int SteveHotbarLayout( CTFPlayer *pPlayer, int *pSlots );

// iSlot if the player's hotbar has it, else the secondary (e.g. flint and steel after swapping TNT out).
int SteveHotbarResolve( CTFPlayer *pPlayer, int iSlot );

// The steve::BlockType the block key places: the block picked in the loadout screen's building slot.
int SteveSlotBlock( CTFPlayer *pPlayer );

// The mob the spawn egg in a hotbar slot makes (steve::MobType), or -1 if it isn't an egg.
int SteveHotbarMob( CTFPlayer *pPlayer, int iHotbarSlot );

// The weapon entity that backs a hotbar slot, or NULL.
CTFSteveWeapon *SteveHotbarWeapon( CTFPlayer *pPlayer, int iHotbarSlot );

#endif // TF_WEAPON_STEVE_H
