//========= Steve (TF2 Realms) ================================================
//
// Steve's HUD: Minecraft's hotbar with item counts (metal / cost) and the
// heart row, with overheal drawn as golden absorption hearts. Layout comes
// from steve::hud (IngameGui.renderHotbar, ForgeIngameGui.renderHealth),
// drawn at Minecraft's automatic GUI scale.
//
// The hotbar parallels the Engineer's slots (steve/steve_loadout.h):
//   1 primary   2 melee   3 secondary   4 flint and steel   5 wool   6-8 rails
// Slots 1-3 show the TF2 items the loadout gave Steve (steve/tf_weapon_steve.h).
//
// Client commands: steve_slot <1-8> picks a slot, steve_use places the
// selected item. steve_hud 1 shows the HUD.
//
//=============================================================================
#include "cbase.h"
#include "hudelement.h"
#include "iclientmode.h"
#include "c_tf_player.h"
#include "tf_shareddefs.h"
#include "vgui_controls/Panel.h"
#include "vgui/ISurface.h"
#include "vgui/IScheme.h"
#include "steve/steve_shared.h"
#include "steve/steve_loadout.h"
#include "steve/steve_mob.h"
#include "steve/tf_weapon_steve.h"
#include "input.h"
#include "tf_item_inventory.h"
#include "econ_item_system.h"
#include "fmtstr.h"
#include "filesystem.h"
#include "menu.h"
#include "spectatorgui.h"
#include <algorithm>
#include <map>
#include <vector>

#include "tier0/valve_minmax_off.h"
#include "steve/hud.h"
#include "steve/mobs.h"
#include "steve/weapons.h"
#include "tier0/valve_minmax_on.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

ConVar steve_hud( "steve_hud", "0", FCVAR_ARCHIVE, "Show Steve's Minecraft hotbar and hearts." );
ConVar steve_egg_stay( "steve_egg_stay", "0", FCVAR_ARCHIVE, "1: after placing a mob, stay on the Spawn Egg Chicken's menu instead of going back to the weapon you had." );
ConVar steve_egg_quick( "steve_egg_quick", "0", FCVAR_ARCHIVE, "1: pressing a mob's number on the Spawn Egg Chicken's menu places that mob at once, without the see-through preview." );
// When the quick placement's right click goes down and up (a moment after the pick, so the server has it first).
static float s_flEggQuickDown = 0.0f, s_flEggQuickUp = 0.0f;
ConVar steve_hud_score( "steve_hud_score", "-1", FCVAR_CHEAT, "Show this number instead of the round score on the experience bar (-1 = the real score)." );
ConVar steve_selected_slot( "steve_selected_slot", "0", FCVAR_ARCHIVE, "Selected hotbar slot (0-5)." );
extern ConVar steve_cost_wool, steve_cost_rail, steve_cost_tnt, steve_cost_ladder, steve_crit_airtime;
extern float SteveMeleeRechargeLeft( C_TFPlayer *pPlayer, int iSlot, float flRechargeTicks );	// c_steve_grid.cpp: his own predicted swing
extern ConVar steve_cost_ice, steve_cost_planks, steve_cost_end_stone, steve_cost_obsidian;

// First-person swing animation (Minecraft's swingProgress), driven by the mouse buttons.
static bool s_bSteveLeftHeld = false;
static float s_flSteveSwingStart = -10.0f;
static const float kSteveSwingTime = 0.3f;	// Minecraft's 6-tick swing

// Bow / crossbow draw: the time the right button went down with either held, or -1.
static float s_flSteveDrawStart = -1.0f;

// The Spawn Egg Chicken: the mob picked from its menu (steve::MobType), or -1 while the menu is up. The server keeps its own
// copy (steve_egg_pick). s_iEggLast is the last pick, which the menu's frame stays on; s_iPrevSlot is the slot held
// before the chicken, which the chicken goes back to; the menu stays down until s_flEggMenuAt while the server confirms a placement.
static int s_iEggPick = -1, s_iEggLast = 0, s_iPrevSlot = 0;
static float s_flEggMenuAt = 0.0f;
int SteveEggPick() { return s_iEggPick; }

// A placement the client predicted: the chicken puts its menu away until the server's "steve_egg_done" switches back.
void SteveEggPlaced()
{
	s_iEggLast = s_iEggPick;
	s_iEggPick = -1;
	s_flEggMenuAt = gpGlobals->curtime + ( steve_egg_stay.GetBool() ? 0.2f : 1.0f );
}

// Ticks the bow has been drawn for, or -1 when it is not being drawn.
int SteveDrawTicks()
{
	if ( s_flSteveDrawStart < 0.0f )
		return -1;
	return (int)( ( gpGlobals->curtime - s_flSteveDrawStart ) / STEVE_TICK_INTERVAL );
}

int SteveHeldSlot()
{
	return SteveHotbarResolve( C_TFPlayer::GetLocalTFPlayer(), clamp( steve_selected_slot.GetInt(), 0, (int)STEVE_HOTBAR_COUNT - 1 ) );
}

// One egg sprite per mob (steve::HeldItem::SpawnEgg*, by steve::MobType).
static steve::HeldItem SteveEggItem( int iMob )
{
	switch ( iMob )
	{
	case (int)steve::MobType::Ravager:	return steve::HeldItem::SpawnEggRavager;
	case (int)steve::MobType::Skeleton:	return steve::HeldItem::SpawnEggSkeleton;
	case (int)steve::MobType::WitherSkeleton: return steve::HeldItem::SpawnEggWitherSkeleton;
	case (int)steve::MobType::Creeper:	return steve::HeldItem::SpawnEggCreeper;
	case (int)steve::MobType::Vindicator: return steve::HeldItem::SpawnEggVindicator;
	case (int)steve::MobType::Ghast:	return steve::HeldItem::SpawnEggGhast;
	case (int)steve::MobType::Wither:	return steve::HeldItem::WitherSummon;
	case (int)steve::MobType::Enderman:	return steve::HeldItem::SpawnEggEnderman;
	case (int)steve::MobType::MagmaCube: return steve::HeldItem::SpawnEggMagmaCube;
	case (int)steve::MobType::PiglinBrute: return steve::HeldItem::SpawnEggPiglinBrute;
	case (int)steve::MobType::Zombie:
	default:						return steve::HeldItem::SpawnEggZombie;
	}
}

// The mobs Steve can spawn (SteveMobPlayable), shortest cooldown first: the egg grid's order and the Spawn Egg
// Chicken's keys. The lengths are the server's ConVars (networked), so this follows any change to them.
static int SteveEggOrder( C_TFPlayer *pPlayer, int *order )
{
	int n = 0;
	for ( int i = 0; i < (int)steve::MobType::Count; ++i )
	{
		if ( !SteveMobPlayable( i ) )
			continue;
		int j = n++;	// insertion sort; stable, so equal (or not yet networked) lengths keep MobType order
		for ( ; j > 0 && pPlayer->GetSteveCooldownLength( 3 + order[j - 1] ) > pPlayer->GetSteveCooldownLength( 3 + i ); --j )
			order[j] = order[j - 1];
		order[j] = i;
	}
	return n;
}

// The item an item kind is held as; iMob is only read for a spawn egg.
static steve::HeldItem SteveKindItem( SteveItemKind_t eKind, int iMob )
{
	switch ( eKind )
	{
	case STEVE_ITEM_CROSSBOW:		return steve::HeldItem::Crossbow;
	case STEVE_ITEM_ENDER_PEARL:	return steve::HeldItem::EnderPearl;
	case STEVE_ITEM_TNT:			return steve::HeldItem::Tnt;
	case STEVE_ITEM_RAIL:			return steve::HeldItem::Rail;
	case STEVE_ITEM_LADDER:			return steve::HeldItem::Ladder;
	case STEVE_ITEM_FIRE_CHARGE:	return steve::HeldItem::FireCharge;
	case STEVE_ITEM_SWORD:			return steve::HeldItem::Sword;
	case STEVE_ITEM_AXE:			return steve::HeldItem::DiamondAxe;
	case STEVE_ITEM_PICKAXE:		return steve::HeldItem::DiamondPickaxe;
	case STEVE_ITEM_HOE:			return steve::HeldItem::NetheriteHoe;
	case STEVE_ITEM_MACE:			return steve::HeldItem::Mace;
	case STEVE_ITEM_WIND_CHARGE:	return steve::HeldItem::WindCharge;
	case STEVE_ITEM_SPAWN_EGG:		return steve::HeldItem::SpawnEggChicken;
	case STEVE_ITEM_BOW:
	default:						return steve::HeldItem::Bow;
	}
}

// The item in a hotbar slot, from the weapons a player was given.
steve::HeldItem SteveHotbarItem( C_TFPlayer *pPlayer, int iSlot )
{
	switch ( iSlot )
	{
	case STEVE_HOTBAR_RANGED:
	case STEVE_HOTBAR_MELEE:
	case STEVE_HOTBAR_SECONDARY:
	{
		const SteveItemKind_t eKind = SteveHotbarKind( pPlayer, iSlot );
		return SteveKindItem( eKind, eKind == STEVE_ITEM_SPAWN_EGG ? SteveHotbarMob( pPlayer, iSlot ) : -1 );
	}
	case STEVE_HOTBAR_BLOCK:
		switch ( (steve::BlockType)SteveSlotBlock( pPlayer ) )
		{
		case steve::BlockType::Ice:		return steve::HeldItem::Ice;
		case steve::BlockType::Planks:	return steve::HeldItem::Planks;
		case steve::BlockType::EndStone: return steve::HeldItem::EndStone;
		case steve::BlockType::Obsidian: return steve::HeldItem::Obsidian;
		default:						return steve::HeldItem::Wool;
		}
	case STEVE_HOTBAR_FLINT:		return steve::HeldItem::FlintAndSteel;
	case STEVE_HOTBAR_RAIL_UP:		return steve::HeldItem::RailUp;
	case STEVE_HOTBAR_RAIL_DOWN:	return steve::HeldItem::RailDown;
	case STEVE_HOTBAR_HORN:			return steve::HeldItem::GoatHorn;
	default:						return steve::HeldItem::Bow;
	}
}

steve::HeldItem SteveHotbarItem( int iSlot )
{
	return SteveHotbarItem( C_TFPlayer::GetLocalTFPlayer(), iSlot );
}

// The item in another player's hand (or ours, in the third-person view): the hotbar slot whose weapon
// is their active one.
steve::HeldItem SteveHeldItemOf( C_TFPlayer *pPlayer )
{
	if ( pPlayer == C_TFPlayer::GetLocalTFPlayer() )
		return SteveHotbarItem( pPlayer, SteveHeldSlot() );
	// A Spy disguised as Steve holds what his disguise weapon is.
	if ( !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
	{
		C_TFSteveWeapon *pDisguise = dynamic_cast< C_TFSteveWeapon * >( pPlayer->m_Shared.GetDisguiseWeapon() );
		return pDisguise ? SteveKindItem( pDisguise->GetSteveItemKind(), pDisguise->GetSteveMob() ) : steve::HeldItem::Bow;
	}
	for ( int iSlot = 0; iSlot < STEVE_HOTBAR_COUNT; ++iSlot )
	{
		if ( pPlayer->GetActiveWeapon() && SteveHotbarWeapon( pPlayer, iSlot ) == pPlayer->GetActiveWeapon() )
			return SteveHotbarItem( pPlayer, iSlot );
	}
	return steve::HeldItem::Bow;
}

// The item in Steve's hand.
steve::HeldItem SteveHeldItem()
{
	return SteveHotbarItem( SteveHeldSlot() );
}

// The Spawn Egg Chicken is in hand and no mob is picked: its menu is up, and 1-6 pick from it (SteveHandlesKeyInput).
static bool SteveEggMenuOpen( C_TFPlayer *pPlayer )
{
	return pPlayer && pPlayer->IsAlive() && !SteveMedieval() && SteveHeldItem() == steve::HeldItem::SpawnEggChicken
		&& s_iEggPick < 0 && gpGlobals->curtime >= s_flEggMenuAt;
}

// The goat horn is in hand: its four modes are the menu, and 1-4 toot them (steve_horn_toot). Target first has him
// aim (the marker follows the crosshair); a right click sends it, a left click goes back to the menu.
static bool s_bHornAiming = false;

static bool SteveHornHeld( C_TFPlayer *pPlayer )
{
	return pPlayer && pPlayer->IsAlive() && !SteveMedieval() && SteveHeldItem() == steve::HeldItem::GoatHorn;
}

static bool SteveHornMenuOpen( C_TFPlayer *pPlayer )
{
	return SteveHornHeld( pPlayer ) && !s_bHornAiming;
}

// Where the crosshair meets the world, 4 units off the surface (the spot Target sends mobs to). False at the sky.
static bool SteveHornTrace( C_TFPlayer *pPlayer, Vector &vecAt )
{
	Vector vecFwd;
	AngleVectors( pPlayer->EyeAngles(), &vecFwd );
	trace_t tr;
	CTraceFilterSimple filter( pPlayer, COLLISION_GROUP_NONE );
	UTIL_TraceLine( pPlayer->EyePosition(), pPlayer->EyePosition() + vecFwd * 8192.0f, MASK_SOLID, &filter, &tr );
	if ( tr.fraction >= 1.0f )
		return false;
	vecAt = tr.endpos + tr.plane.normal * 4.0f;
	return true;
}

// For the Target marker (c_steve_grid.cpp), shown only while the horn is held: at his crosshair while he aims, otherwise on the
// spot the mobs were last sent to (Target mode). False when there's nothing to show.
bool SteveHornMarkerPoint( Vector &vecAt )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !SteveHornHeld( pPlayer ) )
		return false;
	if ( s_bHornAiming )
		return SteveHornTrace( pPlayer, vecAt );
	if ( pPlayer->GetSteveHornMode() != 1 )
		return false;
	vecAt = pPlayer->GetSteveHornTarget();
	return true;
}

// Mode 0 attack, 1 target, 2 stop, 3 return. Target aims first unless bNow, which sends the spot he's aiming at.
static void SteveHornChoose( int iMode, bool bNow )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !SteveHornHeld( pPlayer ) || iMode < 0 || iMode > 3 )
		return;
	if ( pPlayer->GetSteveCooldownFraction( STEVE_COOLDOWN_HORN ) > 0.0f )
	{
		pPlayer->EmitSound( "Player.DenyWeaponSelection" );	// the horn is still cooling down
		return;
	}
	if ( iMode == 1 && !bNow )
	{
		s_bHornAiming = true;
		return;
	}
	Vector vecAt;
	if ( iMode == 1 )
	{
		if ( !SteveHornTrace( pPlayer, vecAt ) )
		{
			pPlayer->EmitSound( "Player.DenyWeaponSelection" );	// aiming at the sky
			return;
		}
		engine->ClientCmd( VarArgs( "steve_horn_toot 1 %f %f %f\n", vecAt.x, vecAt.y, vecAt.z ) );
	}
	else
		engine->ClientCmd( VarArgs( "steve_horn_toot %d\n", iMode ) );
	s_bHornAiming = false;
}

static bool SteveItemIsDrawn( steve::HeldItem item )
{
	return item == steve::HeldItem::Bow || item == steve::HeldItem::Crossbow;
}

bool SteveLeftHeld()
{
	return s_bSteveLeftHeld;
}

float SteveSwingProgress()
{
	const float t = ( gpGlobals->curtime - s_flSteveSwingStart ) / kSteveSwingTime;
	if ( s_bSteveLeftHeld )
		return t - floorf( t );			// keeps swinging while breaking blocks
	return t >= 0.0f && t < 1.0f ? t : 0.0f;
}

// Any Steve's arm swing for his third-person model: ours from the mouse straight away, anyone else's from the
// server's copy of the same rules (steve_weapons_server.cpp SteveButton).
float SteveSwingProgressOf( C_TFPlayer *pPlayer )
{
	if ( pPlayer == C_TFPlayer::GetLocalTFPlayer() )
		return SteveSwingProgress();
	if ( pPlayer->GetSteveSwingStart() <= 0.0f )
		return 0.0f;
	const float t = ( gpGlobals->curtime - pPlayer->GetSteveSwingStart() ) / kSteveSwingTime;
	if ( pPlayer->IsSteveMining() )
		return MAX( 0.0f, t - floorf( t ) );
	return t >= 0.0f && t < 1.0f ? t : 0.0f;
}

// Metal cost of an item, or 0 for the weapons.
static int SteveItemCost( steve::HeldItem item )
{
	switch ( item )
	{
	case steve::HeldItem::Wool: return steve_cost_wool.GetInt();
	case steve::HeldItem::Ice: return steve_cost_ice.GetInt();
	case steve::HeldItem::Planks: return steve_cost_planks.GetInt();
	case steve::HeldItem::EndStone: return steve_cost_end_stone.GetInt();
	case steve::HeldItem::Obsidian: return steve_cost_obsidian.GetInt();
	case steve::HeldItem::Rail:
	case steve::HeldItem::RailUp:
	case steve::HeldItem::RailDown: return steve_cost_rail.GetInt();
	case steve::HeldItem::Tnt: return steve_cost_tnt.GetInt();
	case steve::HeldItem::Ladder: return steve_cost_ladder.GetInt();
	default: return 0;
	}
}

static void SteveSelectHotbarSlot( int iSlot )
{
	// The slot to go back to is the last real weapon: the Spawn Egg Chicken and the Goat Horn are menus, so switching from one to
	// the other (or into either from a weapon and back) never makes them the one to return to.
	const steve::HeldItem current = SteveHotbarItem( steve_selected_slot.GetInt() );
	if ( iSlot != steve_selected_slot.GetInt() && current != steve::HeldItem::SpawnEggChicken && current != steve::HeldItem::GoatHorn )
		s_iPrevSlot = steve_selected_slot.GetInt();
	steve_selected_slot.SetValue( iSlot );
	s_iEggPick = -1;	// the chicken's menu is up again whenever it is picked
	s_flEggMenuAt = 0.0f;
	s_bHornAiming = false;
	s_flSteveDrawStart = -1.0f;
	engine->ClientCmd( VarArgs( "steve_select %d\n", steve_selected_slot.GetInt() + 1 ) );

	// Switch TF2's active weapon too (the server does the same), so prediction agrees.
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	C_TFSteveWeapon *pWeapon = SteveHotbarWeapon( pPlayer, steve_selected_slot.GetInt() );
	if ( pPlayer && pWeapon && pPlayer->GetActiveWeapon() != pWeapon )
		::input->MakeWeaponSelection( pWeapon );
}

CON_COMMAND( steve_slot, "Select Steve's hotbar key: steve_slot <1-7>" )
{
	if ( args.ArgC() < 2 )
		return;
	// The key number, mapped to the slot it holds for this loadout.
	int iLayout[STEVE_HOTBAR_COUNT];
	const int nKeys = SteveHotbarLayout( C_TFPlayer::GetLocalTFPlayer(), iLayout );
	const int iKey = atoi( args.Arg( 1 ) ) - 1;
	if ( iKey < 0 || iKey >= nKeys )
		return;
	SteveSelectHotbarSlot( iLayout[iKey] );
}

// Picks the Spawn Egg Chicken's next mob. iQuick: 1 places it at once, 0 shows its preview, -1 follows steve_egg_quick.
static void SteveEggChoose( int iMob, int iQuick )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !pPlayer || !SteveMobPlayable( iMob ) || SteveHeldItem() != steve::HeldItem::SpawnEggChicken )
		return;
	if ( pPlayer->GetSteveMobCount( iMob ) >= SteveMobCap( iMob ) || pPlayer->GetSteveCooldownFraction( 3 + iMob ) > 0.0f )
	{
		pPlayer->EmitSound( "Player.DenyWeaponSelection" );	// at its cap, or still cooling down
		return;
	}
	s_iEggPick = s_iEggLast = iMob;
	engine->ClientCmd( VarArgs( "steve_egg_pick %d\n", iMob ) );
	if ( iQuick < 0 ? steve_egg_quick.GetBool() : iQuick != 0 )
		s_flEggQuickDown = gpGlobals->curtime + 0.1f;
}

// The chicken's menu keys (and the autotest): steve_egg_choose <steve::MobType>, while the chicken is held.
CON_COMMAND( steve_egg_choose, "steve_egg_choose <mob>: the mob the held Spawn Egg Chicken places next (steve::MobType: 0 zombie, 1 skeleton, 2 wither skeleton, 3 creeper, 4 vindicator, 6 ghast, 8 enderman, 9 magma cube, 10 piglin brute)." )
{
	SteveEggChoose( args.ArgC() < 2 ? -1 : atoi( args.Arg( 1 ) ), -1 );
}

// For binds, like the Engineer's "build": works from any weapon.
CON_COMMAND( steve_egg, "steve_egg <zombie|skeleton|wither_skeleton|creeper|vindicator|ghast|enderman|magma_cube|piglin_brute> [0|1]: take out the Spawn Egg Chicken and pick that mob. Then 1 places it at once, 0 shows its preview first; left out, steve_egg_quick decides." )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) || args.ArgC() < 2 )
		return;
	int iMob = -1;
	for ( int i = 0; i < (int)steve::MobType::Count; ++i )
		if ( FStrEq( args.Arg( 1 ), steve::mobStats( (steve::MobType)i ).name ) )
			iMob = i;
	if ( !SteveMobPlayable( iMob ) )
	{
		Msg( "steve_egg: %s isn't a mob the Spawn Egg Chicken places (zombie, skeleton, wither_skeleton, creeper, vindicator, ghast, enderman, magma_cube, piglin_brute)\n", args.Arg( 1 ) );
		return;
	}
	if ( SteveHotbarKind( pPlayer, STEVE_HOTBAR_SECONDARY ) != STEVE_ITEM_SPAWN_EGG )
	{
		Msg( "steve_egg: the Spawn Egg Chicken isn't your secondary; pick it on the loadout screen\n" );
		return;
	}
	SteveSelectHotbarSlot( STEVE_HOTBAR_SECONDARY );
	SteveEggChoose( iMob, args.ArgC() > 2 ? atoi( args.Arg( 2 ) ) : -1 );
}

// For binds, like steve_egg: works from any weapon, and goes back to it after the toot.
CON_COMMAND( steve_horn, "steve_horn <attack|target|stop|return> [0|1]: toot the Goat Horn. Target shows its marker first (right-click sends it, left-click goes back); with a trailing 1 it sends the spot you're aiming at at once." )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) || SteveMedieval() || args.ArgC() < 2 )
		return;
	static const char *const s_pszModes[] = { "attack", "target", "stop", "return" };
	int iMode = -1;
	for ( int i = 0; i < 4; ++i )
		if ( FStrEq( args.Arg( 1 ), s_pszModes[i] ) )
			iMode = i;
	if ( iMode < 0 )
	{
		Msg( "steve_horn: %s isn't a mode (attack, target, stop, return)\n", args.Arg( 1 ) );
		return;
	}
	SteveSelectHotbarSlot( STEVE_HOTBAR_HORN );
	SteveHornChoose( iMode, args.ArgC() > 2 && atoi( args.Arg( 2 ) ) != 0 );
}

// Back to the weapon held before the Spawn Egg Chicken or the Goat Horn, as the Engineer's PDA goes back to his last one. The
// server sends it once a mob is placed or the horn is blown (steve_weapons_server.cpp SteveEggUse, steve_horn_toot).
CON_COMMAND_F( steve_egg_done, "Go back to the weapon held before the Spawn Egg Chicken or the Goat Horn.", FCVAR_HIDDEN | FCVAR_SERVER_CAN_EXECUTE )
{
	if ( args.ArgC() > 1 && steve_egg_stay.GetBool() )	// "steve_egg_done egg": a placed mob, and he stays on the chicken
		return;
	SteveSelectHotbarSlot( s_iPrevSlot );
}

// Equips one of Steve's items as the loadout screen would, then tells the server. A stock item
// clears its slot back to the base item. Used by the autotest.
CON_COMMAND( steve_equip, "steve_equip <item definition index>: equip one of Steve's items (60000 bow, 60001 crossbow, 60002 ender pearl, 60010 TNT, 60011 rails, 60012 fire charge, 60014 wind charge, 60034 mace)." )
{
	if ( args.ArgC() < 2 )
		return;
	const int iDefIndex = atoi( args.Arg( 1 ) );
	CTFItemDefinition *pDef = SteveFindItem( iDefIndex ) ? ItemSystem()->GetStaticDataForItemByDefIndex( iDefIndex ) : NULL;
	if ( !pDef )
	{
		Msg( "steve_equip: %d isn't one of Steve's items\n", iDefIndex );
		return;
	}
	const int iSlot = pDef->GetLoadoutSlot( TF_CLASS_STEVE );
	itemid_t ulItemID = SteveVirtualItemId( iDefIndex );
	if ( !TFInventoryManager()->GetLocalTFInventory() || !TFInventoryManager()->GetLocalTFInventory()->GetInventoryItemByItemID( ulItemID ) )
		ulItemID = INVALID_ITEM_ID;	// a stock item (or the inventory hasn't loaded): the base item
	// (Clearing a slot that already holds the stock item reports failure; that's fine.)
	if ( !TFInventoryManager()->EquipItemInLoadout( TF_CLASS_STEVE, iSlot, ulItemID ) && ulItemID != INVALID_ITEM_ID )
		Msg( "steve_equip: couldn't equip %d\n", iDefIndex );
	SendLoadoutToServer( TF_CLASS_STEVE );
}

CON_COMMAND( steve_cl_items, "Print Steve's item definitions, the local inventory's copies and his loadout (client)." )
{
	for ( int i = 0; i < SteveItemCount(); ++i )
	{
		const int iDef = SteveGetItem( i ).iDefIndex;
		CTFPlayerInventory *pInv = TFInventoryManager()->GetLocalTFInventory();
		CEconItemView *pOwned = pInv ? pInv->GetInventoryItemByItemID( SteveVirtualItemId( iDef ) ) : NULL;
		Msg( "steve_cl_items: def %d schema %s, owned copy %s\n", iDef,
			 ItemSystem()->GetStaticDataForItemByDefIndex( iDef ) ? "yes" : "NO", pOwned ? "yes" : "no" );
	}
	const int iSlots[] = { LOADOUT_POSITION_PRIMARY, LOADOUT_POSITION_SECONDARY, LOADOUT_POSITION_MELEE, LOADOUT_POSITION_BUILDING };
	for ( int i = 0; i < ARRAYSIZE( iSlots ); ++i )
	{
		CEconItemView *pItem = TFInventoryManager()->GetItemInLoadoutForClass( TF_CLASS_STEVE, iSlots[i] );
		Msg( "steve_cl_items: loadout slot %d: def %d\n", iSlots[i], pItem && pItem->IsValid() ? pItem->GetItemDefIndex() : -1 );
	}
}

CON_COMMAND( steve_use, "Place the item in Steve's selected hotbar slot." )
{
	switch ( SteveHeldItem() )
	{
	case steve::HeldItem::Wool:
	case steve::HeldItem::Ice:
	case steve::HeldItem::Planks:
	case steve::HeldItem::EndStone:
	case steve::HeldItem::Obsidian: engine->ClientCmd( "steve_place block\n" ); break;
	case steve::HeldItem::Rail: engine->ClientCmd( "steve_place rail\n" ); break;
	case steve::HeldItem::RailUp: engine->ClientCmd( "steve_place rail_up\n" ); break;
	case steve::HeldItem::RailDown: engine->ClientCmd( "steve_place rail_down\n" ); break;
	case steve::HeldItem::Tnt: engine->ClientCmd( "steve_place tnt\n" ); break;
	case steve::HeldItem::Ladder: engine->ClientCmd( "steve_place ladder\n" ); break;
	default: break;
	}
}

static bool SteveHudMinMode()
{
	static ConVarRef cl_hud_minmode( "cl_hud_minmode", true );
	return cl_hud_minmode.IsValid() && cl_hud_minmode.GetBool();
}

// Minecraft's automatic GUI scale (Window.calculateScale), one step smaller under TF2's minimal HUD.
static int SteveGuiScale()
{
	const int sw = ScreenWidth(), sh = ScreenHeight();
	int scale = 1;
	while ( sw / ( scale + 1 ) >= 320 && sh / ( scale + 1 ) >= 240 )
		++scale;
	return SteveHudMinMode() ? MAX( 1, scale - 1 ) : scale;
}

// How far up (in screen pixels) the bottom-of-screen objective UI must move to clear Steve's hotbar and
// hearts, or 0 when the local player isn't Steve. Uses the hotbar's Minecraft GUI scale (see Paint).
int SteveHudObjectiveOffset()
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !steve_hud.GetBool() && !( pPlayer && pPlayer->IsPlayerClass( TF_CLASS_STEVE ) ) )
		return 0;

	// The hotbar is 22 px tall, the hearts' first row tops out 39 px up, and overheal adds a second row.
	return 50 * SteveGuiScale();
}

// Minecraft's name for the item in hand (IngameGui.renderSelectedItemName). The weapons' names come from the
// mod's language file; "Rails (Up)" and "Rails (Down)" are the two sloped variants.
static void SteveItemName( steve::HeldItem item, int iTeam, char *pszOut, int nOut )
{
	const char *pszToken = NULL, *pszFixed = NULL;
	switch ( item )
	{
	case steve::HeldItem::Wool:         pszFixed = iTeam == TF_TEAM_BLUE ? "Blue Wool" : "Red Wool"; break;
	case steve::HeldItem::Ice:          pszFixed = "Ice"; break;
	case steve::HeldItem::Planks:       pszFixed = iTeam == TF_TEAM_BLUE ? "Warped Planks" : "Crimson Planks"; break;
	case steve::HeldItem::EndStone:     pszFixed = "End Stone"; break;
	case steve::HeldItem::Obsidian:     pszFixed = "Obsidian"; break;
	case steve::HeldItem::Rail:         pszFixed = "Rails"; break;
	case steve::HeldItem::RailUp:       pszFixed = "Rails (Up)"; break;
	case steve::HeldItem::RailDown:     pszFixed = "Rails (Down)"; break;
	case steve::HeldItem::FlintAndSteel: pszFixed = "Flint and Steel"; break;
	case steve::HeldItem::Minecart:     pszFixed = "Minecart"; break;
	case steve::HeldItem::GoatHorn:     pszFixed = "Goat Horn"; break;
	case steve::HeldItem::Ladder:       pszFixed = "Ladder"; break;
	case steve::HeldItem::Tnt:          pszToken = "#Steve_Item_TNT"; break;
	case steve::HeldItem::Sword:        pszToken = "#Steve_Item_Sword"; break;
	case steve::HeldItem::DiamondAxe:   pszToken = "#Steve_Item_Axe"; break;
	case steve::HeldItem::DiamondPickaxe: pszToken = "#Steve_Item_Pickaxe"; break;
	case steve::HeldItem::NetheriteHoe: pszToken = "#Steve_Item_Hoe"; break;
	case steve::HeldItem::Mace:         pszToken = "#Steve_Item_Mace"; break;
	case steve::HeldItem::WindCharge:   pszToken = "#Steve_Item_WindCharge"; break;
	case steve::HeldItem::Bow:          pszToken = "#Steve_Item_Bow"; break;
	case steve::HeldItem::Crossbow:     pszToken = "#Steve_Item_Crossbow"; break;
	case steve::HeldItem::EnderPearl:   pszToken = "#Steve_Item_EnderPearl"; break;
	case steve::HeldItem::FireCharge:   pszToken = "#Steve_Item_Fireball"; break;
	case steve::HeldItem::SpawnEggZombie:           pszToken = "#Steve_Item_EggZombie"; break;
	case steve::HeldItem::SpawnEggRavager:          pszToken = "#Steve_Item_EggRavager"; break;
	case steve::HeldItem::SpawnEggSkeleton:         pszToken = "#Steve_Item_EggSkeleton"; break;
	case steve::HeldItem::SpawnEggWitherSkeleton:   pszToken = "#Steve_Item_EggWitherSkeleton"; break;
	case steve::HeldItem::SpawnEggCreeper:          pszToken = "#Steve_Item_EggCreeper"; break;
	case steve::HeldItem::SpawnEggVindicator:       pszToken = "#Steve_Item_EggVindicator"; break;
	case steve::HeldItem::SpawnEggGhast:            pszToken = "#Steve_Item_EggGhast"; break;
	case steve::HeldItem::WitherSummon:             pszToken = "#Steve_Item_SummonWither"; break;
	case steve::HeldItem::SpawnEggEnderman:         pszToken = "#Steve_Item_EggEnderman"; break;
	case steve::HeldItem::SpawnEggMagmaCube:        pszToken = "#Steve_Item_EggMagmaCube"; break;
	case steve::HeldItem::SpawnEggPiglinBrute:      pszToken = "#Steve_Item_EggPiglinBrute"; break;
	case steve::HeldItem::SpawnEggChicken:          pszToken = "#Steve_Item_SpawnChicken"; break;
	default: break;
	}
	pszOut[0] = '\0';
	if ( pszFixed )
		V_strncpy( pszOut, pszFixed, nOut );
	else if ( pszToken )
	{
		const wchar_t *pwsz = g_pVGuiLocalize->Find( pszToken );
		if ( pwsz )
			g_pVGuiLocalize->ConvertUnicodeToANSI( pwsz, pszOut, nOut );
	}
}

bool SteveWitherBar( int n, int &iTeam, float &flFraction, bool &bOwned, char *pszOwner, int nOwner );

bool SteveMobObjectName( int iObjectType, char *pszName, int nSize );

// Screen y of the lowest edge drawn by a panel's visible descendants (tall backdrops excluded).
static int SteveDrawnBottom( vgui::Panel *p, int nMaxTall )
{
	int iBottom = 0;
	for ( int i = 0; i < p->GetChildCount(); ++i )
	{
		vgui::Panel *pChild = p->GetChild( i );
		if ( !pChild->IsVisible() || pChild->GetTall() <= 0 || pChild->GetTall() > nMaxTall )
			continue;
		int x = 0, y = 0;
		pChild->LocalToScreen( x, y );
		iBottom = MAX( iBottom, MAX( y + pChild->GetTall(), SteveDrawnBottom( pChild, nMaxTall ) ) );
	}
	return iBottom;
}

// The lowest edge of the round timer on screen, 0 if none shows. Looks at every panel named like the timer: the match
// HUD and the tournament HUD each make one called ObjectiveStatusTimePanel, and only one is in use; the KOTH timer is
// HudKothTimeStatus, whose own box is much taller than what it draws.
static int SteveTimerBottom( vgui::Panel *p, int nMaxTall )
{
	if ( !p->IsVisible() )
		return 0;
	if ( !V_strcmp( p->GetName(), "ObjectiveStatusTimePanel" ) || !V_strcmp( p->GetName(), "HudKothTimeStatus" ) )
		return SteveDrawnBottom( p, nMaxTall );
	int iBottom = 0;
	for ( int i = 0; i < p->GetChildCount(); ++i )
		iBottom = MAX( iBottom, SteveTimerBottom( p->GetChild( i ), nMaxTall ) );
	return iBottom;
}


class CHudSteve : public CHudElement, public vgui::Panel
{
	DECLARE_CLASS_SIMPLE( CHudSteve, vgui::Panel );
public:
	CHudSteve( const char *pElementName )
		: CHudElement( pElementName ), BaseClass( NULL, "HudSteve" )
	{
		SetParent( g_pClientMode->GetViewport() );
		SetZPos( 1000 );	// above the stock escort bar, which otherwise covers the item name
		SetHiddenBits( HIDEHUD_MISCSTATUS | HIDEHUD_BUILDING_STATUS );	// the Engineer's building panels' bits: observing hides health, not these
		m_iIcons = m_iIconsBlu = m_iWidgets = m_iBars = m_iSwitcher = -1;
		for ( int i = 0; i < ARRAYSIZE( m_iItems ); ++i )
			m_iItems[i] = -1;
		m_iWoolTeam = -1;
		m_iFont = -1;
		for ( int i = 0; i < 256; ++i )
			m_Advances[i] = 6;
		m_bWidthsLoaded = false;
		m_NameItem = steve::HeldItem::Wool;
		m_iNameTeam = -1;
		m_flNameStart = -10.0f;
		m_iLastHealth = m_iDisplayHealth = 0;
		m_flLastHealthTime = 0;
		m_iHealthBlinkTime = 0;
	}

	virtual void ApplySchemeSettings( vgui::IScheme *pScheme ) OVERRIDE
	{
		BaseClass::ApplySchemeSettings( pScheme );
		SetPaintBackgroundEnabled( false );
	}

	virtual bool ShouldDraw() OVERRIDE
	{
		C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
		if ( !pPlayer || pPlayer->GetObserverMode() == OBS_MODE_FREEZECAM || pPlayer->GetTeamNumber() <= TEAM_SPECTATOR )
			return false;
		int iTeam;
		float flFraction;
		bool bOwned;
		char szOwner[2];
		const bool bBars = SteveWitherBar( 0, iTeam, flFraction, bOwned, szOwner, sizeof( szOwner ) );	// every class sees the Withers' boss bars
		return ( bBars || steve_hud.GetBool() || pPlayer->IsPlayerClass( TF_CLASS_STEVE ) ) && CHudElement::ShouldDraw();
	}

	virtual void OnThink() OVERRIDE
	{
		SetBounds( 0, 0, ScreenWidth(), ScreenHeight() );
	}

	virtual void Paint() OVERRIDE
	{
		C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
		if ( !pPlayer )
			return;
		LoadTextures( pPlayer );

		const int scale = SteveGuiScale();
		const int w = ScreenWidth() / scale, h = ScreenHeight() / scale;

		DrawWitherBars( pPlayer, scale, w, h );
		if ( !steve_hud.GetBool() && !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
			return;

		// Every egg's cooldown, in a 3-wide grid of hotbar cells where the Engineer's building panels go
		// (CHudBuildingStatusContainer::RepositionObjectPanels). Rows overlap by a pixel to share a border.
		// Below the spectator GUI's top bar while it's up, as CTFSpectatorGUI::ShowPanel moves the Engineer's panels.
		const int iTopBar = g_pSpectatorGUI && g_pSpectatorGUI->IsVisible() ? g_pSpectatorGUI->GetTopBarHeight() : 0;
		const int gx = (int)XRES( 9 ) / scale, gy = ( iTopBar + (int)YRES( 9 ) ) / scale;
		int order[ (int)steve::MobType::Count ];
		const int nMobs = SteveMedieval() ? 0 : SteveEggOrder( pPlayer, order ), nRows = ( nMobs + 2 ) / 3;	// no eggs in Medieval
		for ( int r = 0; r < nRows; ++r )
		{
			DrawSprite( m_iWidgets, scale, gx, gy + 21 * r, 0, 0, 61, 22 );		// the hotbar's first three cells
			DrawSprite( m_iWidgets, scale, gx + 61, gy + 21 * r, 181, 0, 1, 22 );	// and its right edge
		}
		for ( int n = 0; n < nMobs; ++n )
		{
			const int i = order[n];
			// A last row with fewer than three eggs is centred in the row, like justify-content: center (half a cell, 10 px, per empty cell).
			const int nInRow = MIN( 3, nMobs - n / 3 * 3 );
			const int x = gx + 3 + 20 * ( n % 3 ) + ( 3 - nInRow ) * 10, y = gy + 3 + 21 * ( n / 3 );
			const int iTexture = m_iItems[ (int)SteveEggItem( i ) ];
			if ( iTexture != -1 )
			{
				vgui::surface()->DrawSetColor( 255, 255, 255, 255 );
				vgui::surface()->DrawSetTexture( iTexture );
				vgui::surface()->DrawTexturedRect( x * scale, y * scale, ( x + 16 ) * scale, ( y + 16 ) * scale );
			}
			DrawDurabilityBar( x, y, scale, pPlayer->GetSteveMobLowHealth( i ) );
			DrawCooldown( x, y, scale, pPlayer->GetSteveCooldownFraction( 3 + i ) );
			// Alive mobs of this type, in the corner like a stack count; nothing at 0, yellow at its cap.
			if ( const int nAlive = pPlayer->GetSteveMobCount( i ) )
			{
				char szCount[16];
				V_snprintf( szCount, sizeof( szCount ), "%d", nAlive );
				DrawMcText( szCount, x + 17 - TextWidth( szCount ), y + 9, nAlive >= SteveMobCap( i ) ? 0xFFFF55 : 0xFFFFFF, 255, scale, true );
			}
		}

		// The grid stays up while Steve waits to respawn, like the Engineer's building panels; the rest needs him alive.
		if ( !pPlayer->IsAlive() )
			m_iHealthBlinkTime = 0;	// dying at full hearts and respawning at full isn't a change UpdateBlink sees
		if ( !pPlayer->IsAlive() || gHUD.IsHidden( HIDEHUD_HEALTH ) )	// menus hide the health HUD this way
			return;

		// Minecraft's crosshair.
		DrawSprite( m_iIcons, scale, w / 2 - 7, h / 2 - 7, 0, 0, 15, 15 );
		DrawAttackIndicator( pPlayer, scale, w, h );
		if ( SteveEggMenuOpen( pPlayer ) )
			DrawEggMenu( pPlayer, scale, w, h );
		else if ( SteveHornMenuOpen( pPlayer ) )
			DrawHornMenu( pPlayer, scale, w, h );
		else if ( s_bHornAiming && SteveHornHeld( pPlayer ) && !SteveHudMinMode() )
		{
			const char *pszHint = "Right-click to send, left-click to go back";
			DrawMcText( pszHint, w / 2 - TextWidth( pszHint ) / 2, h / 2 + 40, 0xAAAAAA, 255, scale, true );
		}

		// Hotbar
		int iLayout[STEVE_HOTBAR_COUNT];
		const int nKeys = SteveHotbarLayout( pPlayer, iLayout );
		int iHeldKey = 0;
		while ( iHeldKey < nKeys - 1 && iLayout[iHeldKey] != SteveHeldSlot() )
			++iHeldKey;
		const steve::hud::HotbarLayout bar = steve::hud::layoutHotbar( w, h, iHeldKey );
		DrawSprite( m_iWidgets, scale, bar.barX, bar.barY, 0, 0, 182, 22 );
		DrawSprite( m_iWidgets, scale, bar.selectorX, bar.selectorY, 0, 22, 24, 22 );
		const int metal = pPlayer->GetAmmoCount( TF_AMMO_METAL );
		for ( int k = 0; k < nKeys; ++k )
		{
			const int s = iLayout[k];
			const steve::hud::HotbarSlot &slot = bar.slots[k];
			const steve::HeldItem item = SteveHotbarItem( s );
			int iTexture = m_iItems[ (int)item ];
			// The bow's and crossbow's icons draw and load like the held model (bow.json, crossbow.json).
			const float flDraw = s == SteveHeldSlot() ? (float)SteveDrawTicks() : -1.0f;
			if ( item == steve::HeldItem::Crossbow || item == steve::HeldItem::Bow )
				iTexture = LoadTexture( CFmtStr( "vgui/%s", SteveMaterialName( item == steve::HeldItem::Bow ? steve::bowTexture( flDraw ) :
					steve::crossbowTexture( flDraw, pPlayer->IsSteveCrossbowLoaded() ), steve::DyeColor::White ) ) );
			if ( iTexture != -1 )
			{
				vgui::surface()->DrawSetColor( 255, 255, 255, 255 );
				vgui::surface()->DrawSetTexture( iTexture );
				if ( item == steve::HeldItem::RailUp || item == steve::HeldItem::RailDown )
					DrawSlantedIcon( slot.x, slot.y, scale, item == steve::HeldItem::RailUp );
				else
					vgui::surface()->DrawTexturedRect( slot.x * scale, slot.y * scale, ( slot.x + 16 ) * scale, ( slot.y + 16 ) * scale );
			}
			// ItemRenderer.renderGuiItemDecorations: the item cooldown (pearls, the rod, fire charges, spawn eggs).
			if ( s < 3 && !steve::isMeleeHeld( item ) )	// a melee item's recharge is the crosshair's indicator
				DrawCooldown( slot.x, slot.y, scale, pPlayer->GetSteveCooldownFraction( s ) );
			if ( item == steve::HeldItem::GoatHorn )
				DrawCooldown( slot.x, slot.y, scale, pPlayer->GetSteveCooldownFraction( STEVE_COOLDOWN_HORN ) );
			// ItemRenderer.renderGuiItemDecorations: count at the bottom right, with a shadow.
			// The bow, crossbow, ender pearls and fireballs carry their own ammo; the sword and rod have no count;
			// the rest is bought with metal.
			int count;
			if ( item == steve::HeldItem::Bow )
				count = pPlayer->GetAmmoCount( TF_AMMO_PRIMARY );
			else if ( item == steve::HeldItem::Crossbow )
				count = pPlayer->GetAmmoCount( TF_AMMO_SECONDARY );
			else if ( item == steve::HeldItem::EnderPearl )
				count = pPlayer->GetAmmoCount( TF_AMMO_GRENADES1 );
			else if ( item == steve::HeldItem::FireCharge || item == steve::HeldItem::WindCharge )
				count = pPlayer->GetAmmoCount( TF_AMMO_GRENADES2 );
			else if ( SteveItemCost( item ) > 0 )
				count = steve::hud::itemCountForMetal( metal, SteveItemCost( item ) );
			else
				continue;
			// Minecraft hides a count of 1; an empty stack here (no metal or ammo) is shown in red.
			if ( count == 1 )
				continue;
			char text[16];
			V_snprintf( text, ARRAYSIZE( text ), "%d", count );
			DrawMcText( text, slot.x + 19 - 2 - TextWidth( text ), slot.y + 6 + 3, count > 0 ? 0xFFFFFF : 0xFF5555, 255, scale, true );
		}

		// The minimal HUD drops the experience bar and the item name.
		if ( !SteveHudMinMode() )
			DrawExpBarAndItemName( pPlayer, scale, w, h );

		// Hearts, with overheal as golden absorption hearts.
		steve::hud::HealthState state;
		state.current = steve::hud::fromTf2Health( pPlayer->GetHealth(), pPlayer->GetMaxHealth() );
		state.tickCount = (int)( gpGlobals->curtime / STEVE_TICK_INTERVAL );
		UpdateBlink( state );
		const std::vector< steve::hud::HeartIcon > hearts = steve::hud::layoutHealth( w, h, state );
		// Minecraft overlaps hearts by a pixel (8 px steps for 9 px sprites), so the neighbours share an outline.
		const int iHeartSheet = pPlayer->GetTeamNumber() == TF_TEAM_BLUE ? m_iIconsBlu : m_iIcons;
		for ( size_t i = 0; i < hearts.size(); ++i )
			DrawSprite( iHeartSheet, scale, hearts[i].x, hearts[i].y, hearts[i].u, hearts[i].v, 9, 9 );
	}

private:
	void DrawExpBarAndItemName( C_TFPlayer *pPlayer, int scale, int w, int h )
	{
		// Experience bar (IngameGui.renderExpBar): the round score stands in for the level, over an empty bar.
		const int iScore = steve_hud_score.GetInt() >= 0 ? steve_hud_score.GetInt() : pPlayer->m_Shared.GetRoundScoringData()->m_iPoints;
		char szScore[16];
		V_snprintf( szScore, ARRAYSIZE( szScore ), "%d", iScore );
		const steve::hud::ExpBarLayout xp = steve::hud::layoutExpBar( w, h, TextWidth( szScore ) );
		DrawSprite( m_iIcons, scale, xp.barX, xp.barY, 0, 64, 182, 5 );
		if ( iScore > 0 )
		{
			DrawMcText( szScore, xp.levelX + 1, xp.levelY, 0, 255, scale, false );
			DrawMcText( szScore, xp.levelX - 1, xp.levelY, 0, 255, scale, false );
			DrawMcText( szScore, xp.levelX, xp.levelY + 1, 0, 255, scale, false );
			DrawMcText( szScore, xp.levelX, xp.levelY - 1, 0, 255, scale, false );
			DrawMcText( szScore, xp.levelX, xp.levelY, 0x80FF20, 255, scale, false );
		}

		// The selected item's name (renderSelectedItemName): shown for 40 ticks, fading over the last 10.
		const steve::HeldItem held = SteveHeldItem();
		if ( held != m_NameItem || pPlayer->GetTeamNumber() != m_iNameTeam )
		{
			m_NameItem = held;
			m_iNameTeam = pPlayer->GetTeamNumber();
			m_flNameStart = gpGlobals->curtime;
		}
		const int iAlpha = steve::hud::itemNameAlpha( (int)( ( gpGlobals->curtime - m_flNameStart ) / STEVE_TICK_INTERVAL ) );
		if ( iAlpha > 0 )
		{
			char szName[64];
			SteveItemName( held, m_iNameTeam, szName, sizeof( szName ) );
			const steve::hud::ItemNameLayout nm = steve::hud::layoutItemName( w, h, TextWidth( szName ) );
			DrawMcText( szName, nm.x, nm.y, 0xFFFFFF, iAlpha, scale, true );
		}
	}

	// BossOverlayGui.render for the Withers: a bar per live Wither under the round timer, the enemy's first, in its
	// team's colour (bars.png: blue row 10, red row 20; the fill is 5 below). Bars are 19 apart, and as in Minecraft
	// no more are started once the next would begin a third of the way down the screen.
	void DrawWitherBars( C_TFPlayer *pPlayer, int scale, int w, int h )
	{
		if ( m_iBars == -1 )
			return;
		struct Bar { int team; float fraction; bool owned; char owner[MAX_PLAYER_NAME_LENGTH]; };
		std::vector< Bar > bars;
		Bar bar;
		for ( int n = 0; SteveWitherBar( n, bar.team, bar.fraction, bar.owned, bar.owner, sizeof( bar.owner ) ); ++n )
			bars.push_back( bar );
		if ( bars.empty() )
			return;
		// Below the timer: the lowest bottom edge of the round timer panels that are showing (26 at least).
		int y = 26;	// clears the timer pill with room for the name (Minecraft's own is 12)
		if ( const int iBottom = SteveTimerBottom( g_pClientMode->GetViewport(), ScreenHeight() / 4 ) )
			y = MAX( y, iBottom / scale + 9 + 3 );	// room for the name above the bar
		// Enemy team's group first, then the other's (a spectator's "own" is RED); least health first within a group.
		const int iOwnTeam = pPlayer->GetTeamNumber() == TF_TEAM_BLUE ? TF_TEAM_BLUE : TF_TEAM_RED;
		std::stable_sort( bars.begin(), bars.end(), [iOwnTeam]( const Bar &a, const Bar &b ) {
			if ( ( a.team == iOwnTeam ) != ( b.team == iOwnTeam ) )
				return a.team != iOwnTeam;
			return a.fraction < b.fraction;
		} );
		// As in Minecraft no bar starts a third of the way down the screen (the first always draws). When they don't all fit,
		// the ones that go are taken from the bottom of the list, skipping your own Withers while any other is left.
		const int nFit = MAX( 1, ( h / 3 - y + 18 ) / 19 );
		while ( (int)bars.size() > nFit )
		{
			int i = (int)bars.size() - 1;
			while ( i > 0 && bars[i].owned )
				--i;
			if ( bars[i].owned )
				i = (int)bars.size() - 1;	// all of them are yours
			bars.erase( bars.begin() + i );
		}
		for ( size_t i = 0; i < bars.size(); ++i, y += 19 )
		{
			const int x = w / 2 - 91, v = bars[i].team == TF_TEAM_BLUE ? 10 : 20;
			DrawSprite( m_iBars, scale, x, y, 0, v, 182, 5 );
			if ( const int fill = MIN( 182, (int)( bars[i].fraction * 183.0f ) ) )
				DrawSprite( m_iBars, scale, x, y, 0, v + 5, fill, 5 );
			char szName[64 + MAX_PLAYER_NAME_LENGTH + 4];
			if ( SteveMobObjectName( STEVE_MOB_OBJECTTYPE_BASE + (int)steve::MobType::Wither, szName, 64 ) )
			{
				if ( bars[i].owner[0] )
					V_snprintf( szName + V_strlen( szName ), sizeof( szName ) - V_strlen( szName ), " (%s)", bars[i].owner );
				DrawMcText( szName, w / 2 - TextWidth( szName ) / 2, y - 9, 0xFFFFFF, 255, scale, true );
			}
		}
	}

	// GuiGraphicsExtractor.itemBar under the 16x16 icon at (x, y), for the weakest mob of a type: a 13 x 2 black strip, shown
	// once it's hurt, filled for round(13 * health) px (Item.getBarWidth) in Mth.hsvToRgb(health / 3, 1, 1) (Item.getBarColor).
	// iLow is its health as 0-255 of the maximum, 255 for unhurt.
	static void DrawDurabilityBar( int x, int y, int scale, int iLow )
	{
		if ( iLow <= 0 || iLow >= 255 )
			return;
		const float flHealth = iLow / 255.0f, flHue6 = flHealth * 2.0f;	// the hue, times six
		const int r = (int)( 255.0f * ( flHue6 < 1.0f ? 1.0f : 2.0f - flHue6 ) ), g = (int)( 255.0f * MIN( 1.0f, flHue6 ) );
		vgui::surface()->DrawSetColor( 0, 0, 0, 255 );
		vgui::surface()->DrawFilledRect( ( x + 2 ) * scale, ( y + 13 ) * scale, ( x + 15 ) * scale, ( y + 15 ) * scale );
		vgui::surface()->DrawSetColor( r, g, 0, 255 );
		vgui::surface()->DrawFilledRect( ( x + 2 ) * scale, ( y + 13 ) * scale, ( x + 2 + (int)( flHealth * 13.0f + 0.5f ) ) * scale, ( y + 14 ) * scale );
	}

	// What a mob costs in metal: 0 while the mobs only have cooldowns. Above 0 the menu shows it in place of the cooldown's
	// length, and "Need" while there isn't enough (the server would have to take it in SteveEggUse as well).
	static int SteveEggCost( int iMob ) { return 0; }

	// The Spawn Egg Chicken's menu, laid out like Minecraft's game mode switcher (gamemode_switcher.png, drawn from the
	// "switcher" sheet: the panel at 0, 0 and the slot and selection frame under it). A slot per mob in the egg grid's order:
	// its key, its icon, alive / most allowed, its cooldown's length, and what it's doing now.
	void DrawEggMenu( C_TFPlayer *pPlayer, int scale, int w, int h )
	{
		int order[ (int)steve::MobType::Count ];
		const int n = SteveEggOrder( pPlayer, order );
		const bool bCompact = SteveHudMinMode();
		const int kPitch = 34, W = n * kPitch + 8, H = bCompact ? 50 : 84;
		const int px = w / 2 - W / 2, py = h / 2 - H / 2 - 20;
		const int t = m_iSwitcher;
		DrawSwitcherPanel( scale, px, py, W, H );
		char sz[64];
		const int iMetal = pPlayer->GetAmmoCount( TF_AMMO_METAL );
		for ( int k = 0; k < n; ++k )
		{
			const int iMob = order[k], sx = px + 8 + kPitch * k, sy = py + 8, cx = sx + 13;
			DrawSprite( t, scale, sx, sy, 0, 128, 26, 26 );
			const int iTexture = m_iItems[ (int)SteveEggItem( iMob ) ];
			if ( iTexture != -1 )
			{
				// Compact: no timer, the icon just dims while it cools.
				const int iShade = bCompact && pPlayer->GetSteveCooldownFraction( 3 + iMob ) > 0.0f ? 115 : 255;
				vgui::surface()->DrawSetColor( iShade, iShade, iShade, 255 );
				vgui::surface()->DrawSetTexture( iTexture );
				vgui::surface()->DrawTexturedRect( ( sx + 5 ) * scale, ( sy + 5 ) * scale, ( sx + 21 ) * scale, ( sy + 21 ) * scale );
			}
			DrawDurabilityBar( sx + 5, sy + 5, scale, pPlayer->GetSteveMobLowHealth( iMob ) );
			const float flLeft = pPlayer->GetSteveCooldownFraction( 3 + iMob );
			if ( !bCompact )
				DrawCooldown( sx + 5, sy + 5, scale, flLeft );
			if ( iMob == s_iEggLast )
				DrawSprite( t, scale, sx, sy, 26, 128, 26, 26 );
			V_snprintf( sz, sizeof( sz ), "%d", ( k + 1 ) % 10 );	// the tenth is key 0
			DrawMcText( sz, sx + 3, sy + 3, 0xAAAAAA, 255, scale, true );
			// Alive / most allowed, yellow at the most.
			const int nAlive = pPlayer->GetSteveMobCount( iMob ), nMost = SteveMobCap( iMob );
			V_snprintf( sz, sizeof( sz ), "%d/%d", nAlive, nMost );
			DrawMcText( sz, cx - TextWidth( sz ) / 2, sy + 29, nAlive >= nMost ? 0xFFFF55 : 0xFFFFFF, 255, scale, true );
			if ( bCompact )
				continue;
			// Its cooldown's length, or its cost in metal.
			const int iCost = SteveEggCost( iMob );
			const float flLength = pPlayer->GetSteveCooldownLength( 3 + iMob );
			if ( iCost > 0 )
				V_snprintf( sz, sizeof( sz ), "%d", iCost );
			else
				V_snprintf( sz, sizeof( sz ), "%gs", floorf( flLength + 0.5f ) );
			DrawMcText( sz, cx - TextWidth( sz ) / 2, sy + 41, 0xAAAAAA, 255, scale, true );
			// What it's doing now.
			int rgb = 0xFFFFFF;
			if ( nAlive >= nMost )
			{
				V_strncpy( sz, "Max", sizeof( sz ) );
				rgb = 0xFFFF55;
			}
			else if ( flLeft > 0.0f )
			{
				const float flSeconds = flLeft * flLength;
				V_snprintf( sz, sizeof( sz ), flSeconds >= 10.0f ? "%.0fs" : "%.1fs", flSeconds );
			}
			else if ( iCost > iMetal )
			{
				V_strncpy( sz, "Need", sizeof( sz ) );
				rgb = 0xFF5555;
			}
			else
			{
				V_strncpy( sz, "Ready", sizeof( sz ) );
				rgb = 0x55FF55;
			}
			DrawMcText( sz, cx - TextWidth( sz ) / 2, sy + 51, rgb, 255, scale, true );
		}
		if ( bCompact )
			return;
		if ( n > 9 )
			V_snprintf( sz, sizeof( sz ), "Press 1-9 or 0, then right-click" );
		else
			V_snprintf( sz, sizeof( sz ), "Press 1-%d, then right-click", n );
		DrawMcText( sz, px + W / 2 - TextWidth( sz ) / 2, py + H - 13, 0xAAAAAA, 255, scale, true );
	}

	// The body of Minecraft's game mode switcher panel, W x H at (px, py).
	void DrawSwitcherPanel( int scale, int px, int py, int W, int H )
	{
		const int t = m_iSwitcher;
		// The panel: the body of Minecraft's nine-slice (no title band), its 4 px edges kept and the flat rest stretched.
		// The top corners and edge are the bottom ones turned over (the sheet's body has no rounded top), a row at a time.
		for ( int r = 0; r < 4; ++r )
		{
			DrawTexels( t, scale, px, py + r, 0, 74 - r, 4, 1, 255, 255, 255, 255 );
			DrawTexels( t, scale, px + W - 4, py + r, 121, 74 - r, 4, 1, 255, 255, 255, 255 );
			DrawTexels( t, scale, px + 4, py + r, 60, 74 - r, 1, 1, 255, 255, 255, 255, false, W - 8, 1 );
		}
		DrawSprite( t, scale, px, py + H - 4, 0, 71, 4, 4 );
		DrawSprite( t, scale, px + W - 4, py + H - 4, 121, 71, 4, 4 );
		DrawTexels( t, scale, px + 4, py + H - 4, 60, 71, 1, 4, 255, 255, 255, 255, false, W - 8, 4 );
		DrawTexels( t, scale, px, py + 4, 0, 40, 4, 1, 255, 255, 255, 255, false, 4, H - 8 );
		DrawTexels( t, scale, px + W - 4, py + 4, 121, 40, 4, 1, 255, 255, 255, 255, false, 4, H - 8 );
		DrawTexels( t, scale, px + 4, py + 4, 60, 40, 1, 1, 255, 255, 255, 255, false, W - 8, H - 8 );

	}

	// The goat horn's menu: the same switcher, a cell per mode (steve_horn 0-3), the current one framed.
	void DrawHornMenu( C_TFPlayer *pPlayer, int scale, int w, int h )
	{
		static const char *const s_pszMode[] = { "Attack", "Target", "Stop", "Return" };
		const bool bCompact = SteveHudMinMode();
		const int n = 4, kPitch = 34, W = n * kPitch + 8, H = bCompact ? 38 : 56;
		const int px = w / 2 - W / 2, py = h / 2 - H / 2 - 20;
		const int t = m_iSwitcher;
		DrawSwitcherPanel( scale, px, py, W, H );
		const float flLeft = pPlayer->GetSteveCooldownFraction( STEVE_COOLDOWN_HORN );
		char sz[64];
		for ( int k = 0; k < n; ++k )
		{
			const int sx = px + 8 + kPitch * k, sy = py + 8, cx = sx + 13;
			DrawSprite( t, scale, sx, sy, 0, 128, 26, 26 );
			const int iTexture = m_iItems[ (int)steve::HeldItem::GoatHorn ];
			if ( iTexture != -1 )
			{
				const int iShade = bCompact && flLeft > 0.0f ? 115 : 255;
				vgui::surface()->DrawSetColor( iShade, iShade, iShade, 255 );
				vgui::surface()->DrawSetTexture( iTexture );
				vgui::surface()->DrawTexturedRect( ( sx + 5 ) * scale, ( sy + 5 ) * scale, ( sx + 21 ) * scale, ( sy + 21 ) * scale );
			}
			if ( !bCompact )
				DrawCooldown( sx + 5, sy + 5, scale, flLeft );
			if ( k == pPlayer->GetSteveHornMode() )
				DrawSprite( t, scale, sx, sy, 26, 128, 26, 26 );
			V_snprintf( sz, sizeof( sz ), "%d", k + 1 );
			DrawMcText( sz, sx + 3, sy + 3, 0xAAAAAA, 255, scale, true );
			if ( !bCompact )
				DrawMcText( s_pszMode[k], cx - TextWidth( s_pszMode[k] ) / 2, sy + 29, 0xFFFFFF, 255, scale, true );
		}
	}

	// ItemRenderer.renderGuiItemDecorations' cooldown over the 16x16 icon at (x, y).
	static void DrawCooldown( int x, int y, int scale, float flFraction )
	{
		const steve::hud::CooldownRect cd = steve::hud::cooldownOverlay( x, y, flFraction );
		if ( cd.h <= 0 )
			return;
		vgui::surface()->DrawSetColor( 255, 255, 255, 127 );
		vgui::surface()->DrawFilledRect( cd.x * scale, cd.y * scale, ( cd.x + cd.w ) * scale, ( cd.y + cd.h ) * scale );
	}

	// IngameGui.renderCrosshair's attack indicator for the sword: a recharge bar under the crosshair, then the
	// sword once it is charged and a living enemy is in reach. Steve's crit is a charged swing made in the air,
	// so the sword turns gold then.
	float m_flLastGrounded = 0.0f;

	void DrawAttackIndicator( C_TFPlayer *pPlayer, int scale, int w, int h )
	{
		const int iSlot = SteveHeldSlot();
		const steve::HeldItem heldItem = SteveHotbarItem( iSlot );
		if ( !steve::isMeleeHeld( heldItem ) || iSlot >= 3 )
			return;
		const steve::MeleeTool *pTool = SteveMeleeTool( SteveHotbarKind( pPlayer, iSlot ) );
		const float flRecharge = steve::hud::meleeRechargeTicks( pTool ? pTool->attackSpeed : steve::kSword.attackSpeed );
		Vector vecForward;
		AngleVectors( pPlayer->EyeAngles(), &vecForward );
		const Vector vecStart = pPlayer->EyePosition();
		trace_t tr;
		CTraceFilterSimple filter( pPlayer, COLLISION_GROUP_NONE );
		const Vector vecExtent( 10, 10, 10 );	// the server's sword trace (SteveSwordSwing); reach is steve_sword_reach, 3 blocks
		UTIL_TraceHull( vecStart, vecStart + vecForward * 3.0f * STEVE_BLOCK_HU, -vecExtent, vecExtent, MASK_SOLID, &filter, &tr );
		C_BaseCombatCharacter *pTarget = tr.m_pEnt ? tr.m_pEnt->MyCombatCharacterPointer() : NULL;
		const bool bTarget = pTarget && pTarget->IsAlive() && pTarget->GetTeamNumber() != pPlayer->GetTeamNumber();
		// Mirror the server's crit rule: off the ground for steve_crit_airtime seconds (negative: always).
		if ( pPlayer->GetGroundEntity() != NULL )
			m_flLastGrounded = gpGlobals->curtime;
		const float flAirtime = steve_crit_airtime.GetFloat();
		const bool bCrit = flAirtime < 0.0f || ( pPlayer->GetGroundEntity() == NULL && gpGlobals->curtime - m_flLastGrounded >= flAirtime );
		const steve::hud::AttackIndicator ind = steve::hud::layoutAttackIndicator( w, h, SteveMeleeRechargeLeft( pPlayer, iSlot, flRecharge ), bTarget, bCrit, flRecharge );
		if ( ind.kind == steve::hud::AttackIndicator::Kind::Charging )
		{
			DrawSprite( m_iIcons, scale, ind.x, ind.y, 36, 94, 16, 4 );
			if ( ind.fill > 0 )
				DrawSprite( m_iIcons, scale, ind.x, ind.y, 52, 94, ind.fill, 4 );
		}
		else if ( ind.kind == steve::hud::AttackIndicator::Kind::Ready )
		{
			if ( ind.crit )
				DrawSprite( m_iIcons, scale, ind.x, ind.y, 68, 94, 16, 16, 255, 200, 40 );
			else
				DrawSprite( m_iIcons, scale, ind.x, ind.y, 68, 94, 16, 16 );
		}
	}

	// Minecraft's font (font/ascii.png): 8x8 cells at each glyph's advance, with a shadow one GUI pixel
	// down and right in a quarter of the colour.
	void DrawMcText( const char *psz, int x, int y, int rgb, int alpha, int scale, bool bShadow )
	{
		if ( m_iFont == -1 )
			return;
		if ( bShadow )
			DrawMcText( psz, x + 1, y + 1, ( rgb & 0xFCFCFC ) >> 2, alpha, scale, false );
		for ( ; *psz; ++psz )
		{
			const unsigned char c = (unsigned char)*psz;
			// font_ascii: 8x8 glyphs 16 apart on a 256x256 sheet (tools/extract_minecraft_assets.py).
			if ( c != ' ' )
				DrawTexels( m_iFont, scale, x, y, ( c % 16 ) * 16, ( c / 16 ) * 16, 8, 8, ( rgb >> 16 ) & 255, ( rgb >> 8 ) & 255, rgb & 255, alpha, true );
			x += m_Advances[c];
		}
	}

	int TextWidth( const char *psz ) const { return steve::hud::textWidth( psz, m_Advances ); }

	// scripts/steve_font_widths.txt: 256 glyph advances written by the asset extractor.
	void LoadFontWidths()
	{
		m_bWidthsLoaded = true;
		CUtlBuffer buf( 0, 0, CUtlBuffer::TEXT_BUFFER );
		if ( !filesystem->ReadFile( "scripts/steve_font_widths.txt", "GAME", buf ) )
		{
			Warning( "steve: scripts/steve_font_widths.txt not found; HUD text spacing is approximate (run tools/extract_minecraft_assets.py)\n" );
			return;
		}
		buf.PutChar( '\0' );
		const char *p = (const char *)buf.Base();
		for ( int i = 0; i < 256 && p && *p; ++i )
			m_Advances[i] = (unsigned char)strtol( p, (char **)&p, 10 );
	}

	// ForgeIngameGui.renderHealth's blink when health changes.
	void UpdateBlink( steve::hud::HealthState &state )
	{
		const int health = state.current.health;
		const float now = gpGlobals->realtime;
		// Ticks of realtime, not curtime: curtime jumps back on map change or clock resync, which would leave the blink's end far ahead.
		const int tick = (int)( now / STEVE_TICK_INTERVAL );
		if ( health < m_iLastHealth )
		{
			m_flLastHealthTime = now;
			m_iHealthBlinkTime = tick + 20;
		}
		else if ( health > m_iLastHealth )
		{
			m_flLastHealthTime = now;
			m_iHealthBlinkTime = tick + 10;
		}
		if ( now - m_flLastHealthTime > 1.0f )
		{
			m_iDisplayHealth = health;
			m_flLastHealthTime = now;
		}
		m_iLastHealth = health;
		state.displayHealth = m_iDisplayHealth;
		state.highlight = m_iHealthBlinkTime > tick && ( m_iHealthBlinkTime - tick ) / 3 % 2 == 1;
	}

	// A sheet's pixels, read once from its VTF, and for each sprite drawn the rectangles of identical texels it
	// merges into. Drawing those as constant-UV quads is exact at any scale: stretching the sheet over one quad
	// samples at positions that drift with the hardware (rows lost, the neighbouring sprite leaking in), and a
	// quad per texel overflows the surface's vertex buffer and crashes.
	struct SheetRect { short x, y, w, h; unsigned char r, g, b, a; };
	struct Sheet
	{
		std::vector< unsigned char > rgba;	// 256 x 256
		std::map< unsigned, std::vector< SheetRect > > sprites;	// by u, v, width, height
	};
	std::map< int, Sheet > m_Sheets;
	std::map< unsigned long long, int > m_Baked;	// DrawTexels' pre-scaled sprite textures

	// The texture, plus its pixels from materials/<name>.vtf: BGRA8888, one mip, no thumbnail, so the last 256 x 256 x 4 bytes.
	int LoadSheet( const char *pszMaterial )
	{
		const int id = LoadTexture( pszMaterial );
		CUtlBuffer buf;
		const int kBytes = 256 * 256 * 4;
		if ( !filesystem->ReadFile( CFmtStr( "materials/%s.vtf", pszMaterial ), "GAME", buf ) || buf.TellPut() < kBytes )
		{
			Warning( "steve: can't read the pixels of %s; its HUD sprites won't draw (run tools/extract_minecraft_assets.py)\n", pszMaterial );
			return id;
		}
		const unsigned char *pSrc = (const unsigned char *)buf.Base() + buf.TellPut() - kBytes;
		std::vector< unsigned char > &px = m_Sheets[id].rgba;
		px.resize( kBytes );
		for ( int i = 0; i < kBytes; i += 4 )
		{
			px[i] = pSrc[i + 2]; px[i + 1] = pSrc[i + 1]; px[i + 2] = pSrc[i]; px[i + 3] = pSrc[i + 3];
		}
		return id;
	}

	// The sw x sh texels at (u, v) of the sheet drawn at GUI position (x, y), each texel a scale x scale block,
	// tinted by (r, g, b) and alpha.
	void DrawTexels( int texture, int scale, int x, int y, int u, int v, int sw, int sh, int r, int g, int b, int a, bool bFilled = false, int dw = 0, int dh = 0 )
	{
		// dw, dh: stretch a sprite that is the same along that axis (a 1 texel strip) over a larger area.
		if ( !dw )
			dw = sw;
		if ( !dh )
			dh = sh;
		const std::map< int, Sheet >::iterator itSheet = m_Sheets.find( texture );
		if ( itSheet == m_Sheets.end() || itSheet->second.rgba.empty() )
			return;
		Sheet &sheet = itSheet->second;
		if ( !bFilled )
		{
			// One quad per sprite: bake it scaled up (nearest) into its own point-sampled texture, drawn 1:1 with the screen.
			// Thousands of tiny quads per frame overflowed the surface's mesh in materialsystem.dll and crashed the game.
			const unsigned long long bakedKey = (unsigned long long)texture << 40 | (unsigned long long)scale << 32
				| (unsigned)u | (unsigned)v << 8 | (unsigned)sw << 16 | (unsigned)sh << 24;
			int &id = m_Baked[bakedKey];
			int pw = 1, ph = 1;	// the surface wants power-of-two textures
			while ( pw < sw * scale )
				pw *= 2;
			while ( ph < sh * scale )
				ph *= 2;
			if ( id == 0 )
			{
				std::vector< unsigned char > baked( pw * ph * 4, 0 );
				for ( int py = 0; py < sh * scale; ++py )
					for ( int px = 0; px < sw * scale; ++px )
						memcpy( &baked[( py * pw + px ) * 4], &sheet.rgba[( ( v + py / scale ) * 256 + u + px / scale ) * 4], 4 );
				id = vgui::surface()->CreateNewTextureID( true );
				vgui::surface()->DrawSetTextureRGBA( id, &baked[0], pw, ph, false, true );
			}
			vgui::surface()->DrawSetColor( r, g, b, a );
			vgui::surface()->DrawSetTexture( id );
			vgui::surface()->DrawTexturedSubRect( x * scale, y * scale, ( x + dw ) * scale, ( y + dh ) * scale,
				0.0f, 0.0f, (float)( sw * scale ) / pw, (float)( sh * scale ) / ph );
			return;
		}
		const unsigned key = (unsigned)u | (unsigned)v << 8 | (unsigned)sw << 16 | (unsigned)sh << 24;
		std::vector< SheetRect > &rects = sheet.sprites[key];
		if ( rects.empty() )
		{
			std::vector< bool > done( sw * sh, false );
			for ( int ty = 0; ty < sh; ++ty )
				for ( int tx = 0; tx < sw; ++tx )
				{
					const unsigned char *p = &sheet.rgba[( ( v + ty ) * 256 + u + tx ) * 4];
					if ( done[ty * sw + tx] || p[3] == 0 )
						continue;
					const auto same = [&]( int cx, int cy ) {
						const unsigned char *q = &sheet.rgba[( ( v + cy ) * 256 + u + cx ) * 4];
						return !done[cy * sw + cx] && q[0] == p[0] && q[1] == p[1] && q[2] == p[2] && q[3] == p[3];
					};
					int w = 1, h = 1;
					while ( tx + w < sw && same( tx + w, ty ) )
						++w;
					for ( bool grow = true; grow && ty + h < sh; )
					{
						for ( int cx = tx; cx < tx + w && grow; ++cx )
							grow = same( cx, ty + h );
						if ( grow )
							++h;
					}
					for ( int cy = ty; cy < ty + h; ++cy )
						for ( int cx = tx; cx < tx + w; ++cx )
							done[cy * sw + cx] = true;
					const SheetRect rc = { (short)tx, (short)ty, (short)w, (short)h, p[0], p[1], p[2], p[3] };
					rects.push_back( rc );
				}
		}
		// Text is single-coloured, so plain filled rects do: sampling the sheet drops some glyph columns at some screen positions.
		if ( bFilled )
		{
			vgui::surface()->DrawSetColor( r, g, b, a );
			for ( size_t i = 0; i < rects.size(); ++i )
			{
				const SheetRect &rc = rects[i];
				vgui::surface()->DrawFilledRect( ( x + rc.x ) * scale, ( y + rc.y ) * scale, ( x + rc.x + rc.w ) * scale, ( y + rc.y + rc.h ) * scale );
			}
			return;
		}
		vgui::surface()->DrawSetColor( r, g, b, a );
		vgui::surface()->DrawSetTexture( texture );
		for ( size_t i = 0; i < rects.size(); ++i )
		{
			// One UV, a little inside the rectangle's first texel: every pixel of the quad gets that texel's colour
			// (filled rects with the colour set directly come out darker in the low channels).
			const SheetRect &rc = rects[i];
			const float fu = ( u + rc.x + 0.5f ) / 256.0f, fv = ( v + rc.y + 0.5f ) / 256.0f;
			vgui::surface()->DrawTexturedSubRect( ( x + rc.x ) * scale, ( y + rc.y ) * scale, ( x + rc.x + rc.w ) * scale, ( y + rc.y + rc.h ) * scale, fu, fv, fu, fv );
		}
	}

	void DrawSprite( int texture, int scale, int x, int y, int u, int v, int sw, int sh, int r = 255, int g = 255, int b = 255 )
	{
		DrawTexels( texture, scale, x, y, u, v, sw, sh, r, g, b, 255 );
	}

	int LoadTexture( const char *pszMaterial )
	{
		int id = vgui::surface()->DrawGetTextureId( pszMaterial );
		if ( id == -1 )
		{
			id = vgui::surface()->CreateNewTextureID();
			vgui::surface()->DrawSetTextureFile( id, pszMaterial, true, false );
		}
		return id;
	}

	// The rail sprite (its rails run up the icon) turned 45 degrees: clockwise for up-rails, so the track
	// climbs from left to right, counter-clockwise for down-rails. Shrunk so the corners stay in the slot.
	static void DrawSlantedIcon( int x, int y, int scale, bool bUp )
	{
		const float flHalf = 8.0f * 0.8f * scale;
		const float cx = ( x + 8 ) * scale, cy = ( y + 8 ) * scale;
		const float flAngle = bUp ? M_PI_F * 0.25f : -M_PI_F * 0.25f;	// screen y points down, so positive is clockwise
		const float c = cosf( flAngle ), s = sinf( flAngle );
		static const float kCorners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
		vgui::Vertex_t verts[4];
		for ( int i = 0; i < 4; ++i )
		{
			const float dx = kCorners[i][0] * flHalf, dy = kCorners[i][1] * flHalf;
			verts[i].Init( Vector2D( cx + dx * c - dy * s, cy + dx * s + dy * c ),
						   Vector2D( ( kCorners[i][0] + 1 ) * 0.5f, ( kCorners[i][1] + 1 ) * 0.5f ) );
		}
		vgui::surface()->DrawTexturedPolygon( 4, verts );
	}

	void LoadTextures( C_TFPlayer *pPlayer )
	{
		if ( m_iIcons == -1 )
			m_iIcons = LoadSheet( "vgui/steve/icons" );
		if ( m_iIconsBlu == -1 )
			m_iIconsBlu = LoadSheet( "vgui/steve/icons_blu" );
		if ( m_iWidgets == -1 )
			m_iWidgets = LoadSheet( "vgui/steve/widgets" );
		if ( m_iBars == -1 )
			m_iBars = LoadSheet( "vgui/steve/bars" );
		if ( m_iSwitcher == -1 )
			m_iSwitcher = LoadSheet( "vgui/steve/switcher" );
		if ( m_iFont == -1 )
			m_iFont = LoadSheet( "vgui/steve/font_ascii" );
		if ( !m_bWidthsLoaded )
			LoadFontWidths();
		// Icons by steve::HeldItem. Wool, TNT and the fire charge show the player's team colour.
		const int iTeam = pPlayer->GetTeamNumber();
		const char *pszWool = iTeam == TF_TEAM_BLUE ? "vgui/steve/items/blue_wool" : "vgui/steve/items/red_wool";
		const char *pszFireCharge = iTeam == TF_TEAM_BLUE ? "vgui/steve/items/fire_charge_blu" : "vgui/steve/items/fire_charge_red";
		const char *pszTnt = iTeam == TF_TEAM_BLUE ? "vgui/steve/items/tnt_side_blu" : "vgui/steve/items/tnt_side";
		const char *pszPlanks = iTeam == TF_TEAM_BLUE ? "vgui/steve/items/warped_planks" : "vgui/steve/items/crimson_planks";
		const char *pszItems[kNumItems] = { pszWool, "vgui/steve/items/rail", pszTnt,
											"vgui/steve/items/flint_and_steel", "vgui/steve/items/minecart",
											"vgui/steve/items/sword", "vgui/steve/items/bow", "vgui/steve/items/crossbow",
											"vgui/steve/items/rail", "vgui/steve/items/rail",
											"vgui/steve/items/ender_pearl", pszFireCharge,
											"vgui/steve/items/zombie_spawn_egg", "vgui/steve/items/ravager_spawn_egg",
											"vgui/steve/items/skeleton_spawn_egg", "vgui/steve/items/wither_skeleton_spawn_egg",
											"vgui/steve/items/creeper_spawn_egg", "vgui/steve/items/vindicator_spawn_egg",
											"vgui/steve/items/ghast_spawn_egg", "vgui/steve/items/wither_summon",
											"vgui/steve/items/goat_horn", "vgui/steve/items/ladder",
											"vgui/steve/items/diamond_axe", "vgui/steve/items/diamond_pickaxe", "vgui/steve/items/netherite_hoe",
											"vgui/steve/items/ice", pszPlanks, "vgui/steve/items/end_stone", "vgui/steve/items/obsidian",
											"vgui/steve/items/mace", "vgui/steve/items/wind_charge",
											"vgui/steve/items/chicken_spawn_egg",
											"vgui/steve/items/enderman_spawn_egg", "vgui/steve/items/magma_cube_spawn_egg",
											"vgui/steve/items/piglin_brute_spawn_egg" };
		for ( int i = 0; i < kNumItems; ++i )
		{
			const bool bWool = i == (int)steve::HeldItem::Wool || i == (int)steve::HeldItem::Planks || i == (int)steve::HeldItem::Tnt || i == (int)steve::HeldItem::FireCharge;	// team-coloured
			if ( m_iItems[i] == -1 || ( bWool && iTeam != m_iWoolTeam ) )
				m_iItems[i] = LoadTexture( pszItems[i] );
		}
		m_iWoolTeam = iTeam;
	}

	static const int kNumItems = steve::kHeldItemCount;
	int m_iIcons, m_iIconsBlu, m_iWidgets, m_iBars, m_iSwitcher;
	int m_iItems[kNumItems];
	int m_iWoolTeam;
	int m_iFont;
	unsigned char m_Advances[256];
	bool m_bWidthsLoaded;
	steve::HeldItem m_NameItem;
	int m_iNameTeam;
	float m_flNameStart;
	int m_iLastHealth, m_iDisplayHealth, m_iHealthBlinkTime;
	float m_flLastHealthTime;
};

DECLARE_HUDELEMENT( CHudSteve );


//-----------------------------------------------------------------------------
// Loads the mod's language file so the Steve class name and strings resolve.
//-----------------------------------------------------------------------------
class CSteveLocalization : public CAutoGameSystem
{
public:
	CSteveLocalization() : CAutoGameSystem( "CSteveLocalization" ) {}
	virtual bool Init()
	{
		g_pVGuiLocalize->AddFile( "resource/mod_tf_english.txt", "GAME", true );
		return true;
	}
};
static CSteveLocalization s_SteveLocalization;


//-----------------------------------------------------------------------------
// Steve's controls (called from ClientModeTFNormal::HudElementKeyInput):
// left click breaks blocks, right click places or uses, 1-9 and the wheel select a slot.
// Returns true when the key was used.
//-----------------------------------------------------------------------------
bool SteveHandlesKeyInput( int down, ButtonCode_t keynum, const char *pszCurrentBinding )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
		return false;

	// The Spawn Egg Chicken's menu has ten mobs: 0 picks the tenth.
	if ( keynum == KEY_0 )
	{
		CHudMenu *pMenu = GET_HUDELEMENT( CHudMenu );
		int order[ (int)steve::MobType::Count ];
		if ( ( pMenu && pMenu->IsMenuOpen() ) || !SteveEggMenuOpen( pPlayer ) || SteveEggOrder( pPlayer, order ) < 10 )
			return false;
		if ( down )
			engine->ClientCmd( VarArgs( "steve_egg_choose %d\n", order[9] ) );
		return true;
	}
	if ( keynum >= KEY_1 && keynum <= KEY_9 )
	{
		// An open HUD menu (the z/x/c voice menu) owns the number keys: let them reach its slotN binds.
		CHudMenu *pMenu = GET_HUDELEMENT( CHudMenu );
		if ( pMenu && pMenu->IsMenuOpen() )
			return false;
		// The Spawn Egg Chicken's menu: 1-6 pick a mob, as 1-4 pick a building from the Engineer's PDA. The rest are still the hotbar.
		int order[ (int)steve::MobType::Count ];
		if ( SteveEggMenuOpen( pPlayer ) && (int)( keynum - KEY_1 ) < SteveEggOrder( pPlayer, order ) )
		{
			if ( down )
				engine->ClientCmd( VarArgs( "steve_egg_choose %d\n", order[ keynum - KEY_1 ] ) );
			return true;
		}
		if ( SteveHornMenuOpen( pPlayer ) && keynum <= KEY_4 )
		{
			if ( down )
				SteveHornChoose( (int)( keynum - KEY_1 ), false );
			return true;
		}
		// 1-9 are the hotbar.
		const int iSlot = (int)( keynum - KEY_1 ) + 1;
		int iLayout[STEVE_HOTBAR_COUNT];
		if ( down && iSlot <= SteveHotbarLayout( C_TFPlayer::GetLocalTFPlayer(), iLayout ) )
			engine->ClientCmd( VarArgs( "steve_slot %d\n", iSlot ) );
		return true;
	}
	if ( keynum == MOUSE_WHEEL_UP || keynum == MOUSE_WHEEL_DOWN )
	{
		if ( down )
		{
			int iLayout[STEVE_HOTBAR_COUNT];
			const int nKeys = SteveHotbarLayout( C_TFPlayer::GetLocalTFPlayer(), iLayout );
			int iKey = 0;
			while ( iKey < nKeys - 1 && iLayout[iKey] != SteveHeldSlot() )
				++iKey;
			engine->ClientCmd( VarArgs( "steve_slot %d\n", ( iKey + ( keynum == MOUSE_WHEEL_UP ? nKeys - 1 : 1 ) ) % nKeys + 1 ) );
		}
		return true;
	}
	// Minecraft's controls: left click breaks blocks (or swings the sword), right click places or uses.
	if ( keynum == MOUSE_LEFT && down && SteveHeldItem() == steve::HeldItem::GoatHorn )
	{
		// Like the egg's menu: aiming goes back to the menu first, and from the menu a left click backs out.
		if ( s_bHornAiming )
			s_bHornAiming = false;
		else
			SteveSelectHotbarSlot( s_iPrevSlot );
		return true;
	}
	if ( keynum == MOUSE_RIGHT && SteveHeldItem() == steve::HeldItem::GoatHorn && s_bHornAiming )
	{
		if ( down )
			SteveHornChoose( 1, true );	// send the mobs to the marker
		return true;
	}
	if ( keynum == MOUSE_LEFT && down && SteveHeldItem() == steve::HeldItem::SpawnEggChicken )
	{
		// The Engineer's PDA goes back to his last weapon on a left click. With a mob picked it goes back to the menu first.
		if ( s_iEggPick >= 0 )
		{
			s_iEggPick = -1;
			s_flEggMenuAt = 0.0f;
			engine->ClientCmd( "steve_egg_pick -1\n" );
		}
		else
			SteveSelectHotbarSlot( s_iPrevSlot );
		return true;
	}
	if ( keynum == MOUSE_LEFT )
	{
		s_bSteveLeftHeld = down != 0;
		if ( down )
			s_flSteveSwingStart = gpGlobals->curtime;
		engine->ClientCmd_Unrestricted( down ? "+attack\n" : "-attack\n" );
		return true;
	}
	if ( keynum == MOUSE_RIGHT )
	{
		// Placing and casting swing the arm; drawing a bow does not.
		C_TFPlayer *pLocal = C_TFPlayer::GetLocalTFPlayer();
		const bool bDrawn = SteveItemIsDrawn( SteveHeldItem() ) &&
			!( SteveHeldItem() == steve::HeldItem::Crossbow && pLocal && pLocal->IsSteveCrossbowLoaded() );	// a loaded crossbow fires
		if ( down && !bDrawn )
			s_flSteveSwingStart = gpGlobals->curtime;
		if ( bDrawn )
			s_flSteveDrawStart = down ? gpGlobals->curtime : -1.0f;
		engine->ClientCmd_Unrestricted( down ? "+attack2\n" : "-attack2\n" );
		return true;
	}
	return false;
}

//-----------------------------------------------------------------------------
// SteveHandlesKeyInput ignores the mouse while Steve is dead, so a button released then would
// never send its "-steve_*" and the held state (and the bow draw) would carry into the next life.
// When Steve stops being alive, let go of both buttons here.
//-----------------------------------------------------------------------------
class CSteveInputReset : public CAutoGameSystemPerFrame
{
public:
	CSteveInputReset() : CAutoGameSystemPerFrame( "CSteveInputReset" ), m_bWasLive( false ) {}
	virtual void Update( float frametime ) OVERRIDE
	{
		C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
		const bool bLive = pPlayer && pPlayer->IsAlive() && pPlayer->IsPlayerClass( TF_CLASS_STEVE );
		if ( m_bWasLive && !bLive )
		{
			s_bSteveLeftHeld = false;
			s_flSteveDrawStart = -1.0f;
			engine->ClientCmd_Unrestricted( "-attack\n" );
			engine->ClientCmd_Unrestricted( "-attack2\n" );
		}
		m_bWasLive = bLive;
		// steve_egg_quick: the right click that places the mob just picked, then lets go of it.
		if ( s_flEggQuickDown > 0.0f && gpGlobals->curtime >= s_flEggQuickDown )
		{
			s_flEggQuickDown = 0.0f;
			if ( bLive && s_iEggPick >= 0 )
			{
				s_flSteveSwingStart = gpGlobals->curtime;
				engine->ClientCmd_Unrestricted( "+attack2\n" );
				s_flEggQuickUp = gpGlobals->curtime + 0.1f;
			}
		}
		if ( s_flEggQuickUp > 0.0f && gpGlobals->curtime >= s_flEggQuickUp )
		{
			s_flEggQuickUp = 0.0f;
			engine->ClientCmd_Unrestricted( "-attack2\n" );
		}
	}
private:
	bool m_bWasLive;
};
static CSteveInputReset s_SteveInputReset;
