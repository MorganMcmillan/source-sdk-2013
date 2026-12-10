//========= Steve (TF2 Realms) ================================================
//
// Steve's mobs: hostile Minecraft mobs from his spawn eggs, on his team and
// hunting the other one (steve_core's mobs.h has the Minecraft side).
//
//  - Server (steve_mob_server.cpp): a NextBotCombatCharacter that paths on
//    TF2's nav mesh, picks enemy players and enemy mobs like the Halloween
//    skeletons do, and runs the mob's Minecraft AI timers at 20 Hz.
//  - Client (c_steve_mob.cpp): draws the ported model with steve_core's
//    appendMobQuads, animated from its own velocity and the networked state.
//
// Mobs have no studio model: their hitbox is their bounding box, as in
// Minecraft. Health and damage are scaled like Steve's hearts (mobTf2Scale).
//
//=============================================================================
#ifndef STEVE_MOB_H
#define STEVE_MOB_H
#ifdef _WIN32
#pragma once
#endif

#include "steve_shared.h"

#include "tier0/valve_minmax_off.h"
#include "steve/mobs.h"
#include "tier0/valve_minmax_on.h"

// Mobs killed by a player go in the kill feed like an Engineer's buildings, through TF2's
// "object_destroyed" event, with this plus the steve::MobType as its "objecttype" (beyond TF2's own
// object types, which the event's other listeners check for).
#define STEVE_MOB_OBJECTTYPE_BASE 100

// Entity name of each mob (steve::MobType order).
inline const char *SteveMobClassname( steve::MobType type )
{
	switch ( type )
	{
	case steve::MobType::Zombie:			return "steve_zombie";
	case steve::MobType::Skeleton:			return "steve_skeleton";
	case steve::MobType::WitherSkeleton:	return "steve_wither_skeleton";
	case steve::MobType::Creeper:			return "steve_creeper";
	case steve::MobType::Vindicator:		return "steve_vindicator";
	case steve::MobType::Ravager:			return "steve_ravager";
	case steve::MobType::Ghast:				return "steve_ghast";
	case steve::MobType::Wither:			return "steve_wither";
	case steve::MobType::Enderman:			return "steve_enderman";
	case steve::MobType::MagmaCube:			return "steve_magma_cube";
	case steve::MobType::PiglinBrute:		return "steve_piglin_brute";
	case steve::MobType::Chicken:			return "steve_chicken";
	default:								return "steve_zombie";
	}
}

// The mobs Steve can spawn in play (the Spawn Egg Chicken's menu, the HUD's egg grid). The Ravager and the Wither are
// left out; steve_spawn_mob still makes them.
inline bool SteveMobPlayable( int iMob )
{
	return iMob >= 0 && iMob < (int)steve::MobType::Count && iMob != (int)steve::MobType::Ravager && iMob != (int)steve::MobType::Wither;
}

// How many of a mob one Steve can have alive at once (steve_mob_cap_*, steve_grid.cpp).
extern ConVar *const g_pSteveMobCaps[];
inline int SteveMobCap( int iMob )
{
	return iMob >= 0 && iMob < (int)steve::MobType::Count ? g_pSteveMobCaps[iMob]->GetInt() : 0;
}

// Size of a mob's hitbox in Hammer units: EntityType's width and height. A magma cube's depends on its size (iCubeSize,
// 0 for the large one the egg hatches).
inline void SteveMobBounds( steve::MobType type, Vector &mins, Vector &maxs, int iCubeSize = 0 )
{
	const steve::MobStats stats = steve::mobStatsFor( type, iCubeSize ? iCubeSize : steve::kMagmaCubeLargeSize );
	const float flHalf = stats.width * 0.5f * STEVE_BLOCK_HU;
	mins.Init( -flHalf, -flHalf, 0.0f );
	maxs.Init( flHalf, flHalf, stats.height * STEVE_BLOCK_HU );
}

#ifdef GAME_DLL
// The live mobs that can still be hurt (steve_mob_server.cpp), for damage that isn't a trace:
// TNT and fire charge explosions.
void SteveServer_CollectMobs( CUtlVector< CBaseCombatCharacter * > *pMobs );
// The "can't do that" sound, heard only by pPlayer (steve_weapons_server.cpp).
void SteveServer_Deny( CBasePlayer *pPlayer );
#endif

#endif // STEVE_MOB_H
