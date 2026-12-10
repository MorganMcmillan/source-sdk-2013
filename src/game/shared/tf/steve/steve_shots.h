//========= Steve (TF2 Realms) ================================================
//
// What a shot starts as. The server spawns the projectile when it runs the shooter's usercmd
// (SteveServer_RunCommand), and the shooter's client flies its own copy at once, from its own run of the same
// command (SteveClient_RunCommand): both work the start out here, from the same inputs, so the two copies
// fly the same path. The inputs are the shooter's eye, view angles, velocity and footing, and the command's shared
// random seed, which stands in for the world's random numbers (a spread, the gaussian inaccuracy).
//
//=============================================================================
#ifndef STEVE_SHOTS_H
#define STEVE_SHOTS_H
#ifdef _WIN32
#pragma once
#endif

#include "steve_shared.h"

#include "tier0/valve_minmax_off.h"
#include "steve/weapons.h"
#include "steve/world.h"
#include "steve/mobs.h"
#include "tier0/valve_minmax_on.h"
#include "steve/steve_hull.h"
#include "tf_classdata.h"
#include "steve/steve_mob.h"

extern ConVar steve_wind_speed, steve_wind_charge_knockback_scale, steve_fireball_damage_scale, steve_fireball_radius;	// steve_grid.cpp
extern ConVar steve_mob_max_hull_height, steve_mob_max_hull, steve_mob_spawn_reach;
extern ConVar steve_pearl_damage_scale;
extern ConVar steve_sword_reach, steve_mace_wind_burst_level;

struct SteveShot_t
{
	Vector vecEye;
	QAngle angEye;
	Vector vecVelocity;
	bool bGround;
	int iOwner;		// entity index
	int iTeam;
};

inline SteveShot_t SteveShotOf( CBasePlayer *pPlayer )
{
	SteveShot_t shot;
	shot.vecEye = pPlayer->EyePosition();
	shot.angEye = pPlayer->EyeAngles();
	shot.vecVelocity = pPlayer->GetAbsVelocity();
	shot.bGround = pPlayer->GetGroundEntity() != NULL;
	shot.iOwner = pPlayer->entindex();
	shot.iTeam = pPlayer->GetTeamNumber();
	return shot;
}

// The shooter's own velocity in blocks per tick, grid axes.
inline steve::Vec3d SteveShotVelocity( const SteveShot_t &shot )
{
	return steve::Vec3d{ shot.vecVelocity.x / STEVE_BLOCK_HU * 0.05, shot.vecVelocity.z / STEVE_BLOCK_HU * 0.05,
						 -shot.vecVelocity.y / STEVE_BLOCK_HU * 0.05 };
}

// Source yaw to Minecraft's: 0 faces south there and +X here.
inline float SteveShotYaw( const SteveShot_t &shot ) { return -90.0f - shot.angEye.y; }

// Where arrows start: the eye, a tenth of a block down.
inline steve::Vec3d SteveShotArrowPos( const SteveShot_t &shot )
{
	return SourceToSteve( shot.vecEye ) - steve::Vec3d{ 0, 0.1, 0 };
}

// One arrow's motion; flSpread turns it about the shooter's up vector (a crossbow's multishot).
inline steve::Vec3d SteveShotArrowDelta( const SteveShot_t &shot, float flVelocity, float flSpread, steve::JavaRandom &rng )
{
	return steve::arrowLaunchVelocity( shot.angEye.x, SteveShotYaw( shot ), flVelocity, 1.0f, flSpread, SteveShotVelocity( shot ), shot.bGround, rng );
}

// An ender pearl: ThrowableEntity spawns at the thrower's eye height minus 0.1.
inline void SteveShotPearl( const SteveShot_t &shot, steve::JavaRandom &rng, steve::Vec3d &pos, steve::Vec3d &delta )
{
	pos = SteveShotArrowPos( shot );
	delta = steve::pearlLaunchVelocity( shot.angEye.x, SteveShotYaw( shot ), SteveShotVelocity( shot ), shot.bGround, rng );
}

inline steve::FireballState SteveShotFireball( const SteveShot_t &shot )
{
	return steve::fireballLaunch( shot.angEye.x, SteveShotYaw( shot ), SourceToSteve( shot.vecEye ), shot.iOwner,
								  steve::BlockOwner{ shot.iOwner, shot.iTeam } );
}

inline steve::FireballState SteveShotWindCharge( const SteveShot_t &shot, steve::JavaRandom &rng )
{
	return steve::windChargeLaunch( shot.angEye.x, SteveShotYaw( shot ), SourceToSteve( shot.vecEye ), SteveShotVelocity( shot ), shot.bGround,
									shot.iOwner, steve::BlockOwner{ shot.iOwner, shot.iTeam }, rng );
}

// The random numbers a shot draws, the same on the server and on the shooter's client when it runs the shooter's
// command (each side's prediction sets the command's shared seed; it's -1 outside a command, and the caller then
// falls back to the world's random numbers).
inline bool SteveShotSeed( int64_t &seed )
{
	const int iSeed = CBaseEntity::GetPredictionRandomSeed();
	if ( iSeed == -1 )
		return false;
	seed = (int64_t)iSeed * 0x5DEECE66DLL + 0x2545F491LL;
	return true;
}

//-----------------------------------------------------------------------------
// Where Steve can't build. The server knows (func_nobuild and respawn rooms are server-only brushes) and sends
// each Crafter's client the active ones, as boxes, so it can see a refusal coming (SteveZone_t below; the "SteveNoBuild"
// message, c_steve_grid.cpp). A box is a little wider than a slanted brush, which only means the client doesn't try
// to place there, and the server's answer arrives as it used to.
//-----------------------------------------------------------------------------
struct SteveZone_t
{
	Vector mins, maxs;
	int iTeam;			// the team it denies (0: both); respawn rooms deny everyone
	bool bRespawn;
	bool operator==( const SteveZone_t &o ) const { return mins == o.mins && maxs == o.maxs && iTeam == o.iTeam && bRespawn == o.bRespawn; }
};

//-----------------------------------------------------------------------------
// A shot's burst on its own shooter: the push of a wind charge or a fireball's blast, or the teleport of an ender
// pearl. The server's shot works out where it burst, and queues the effect for the shooter's command that lands at
// the same moment as the burst (SteveBurstCommand); the shooter's client has flown its own copy of the shot and
// worked out the same burst, so it applies the effect in its own run of that command, and he moves at once
// instead of a round trip later. The effect is worked out from the shooter's state at that command on both
// sides, so the two agree.
//-----------------------------------------------------------------------------
enum SteveEffectKind_t { STEVE_EFFECT_NONE = 0, STEVE_EFFECT_WIND, STEVE_EFFECT_FIREBALL, STEVE_EFFECT_PEARL,
						 STEVE_EFFECT_MACE /* a mace smash: his fall stops and its wind burst bounces him; vecB.x is SteveMaceSmashSound's choice */,
						 STEVE_EFFECT_ARROW_LANDS /* not an effect on him: an arrow's landing sound, which the client plays when it predicts it */ };

struct SteveSelfEffect_t
{
	int id;				// the command that fired the shot: unique to it
	int applyCmd;		// the command at whose end the effect lands
	int kind;
	Vector vecA, vecB;	// WIND: the burst's centre and the surface normal; FIREBALL: the blast's centre;
						// PEARL: where it hit and the way it was flying
	SteveSelfEffect_t() : id( 0 ), applyCmd( 0 ), kind( STEVE_EFFECT_NONE ), vecA( vec3_origin ), vecB( vec3_origin ) {}
};

// The shooter's command at whose end a burst that happened on its shot's nTicks-th sim tick lands.
inline int SteveBurstCommand( int iShotCommand, int nTicks )
{
	return iShotCommand + (int)ceilf( nTicks * STEVE_TICK_INTERVAL / gpGlobals->interval_per_tick - 0.001f );
}

// Whether a burst is one the shooter's client predicts (and the server, for the shooter, leaves its own copy of the
// burst's sound and particles out): any that lands on a block or the map, as seen by the client's own flight, which sees
// the players and mobs that would stop it first. A burst out of his reach just plays its sound and smoke early.
inline bool SteveBurstIsPredicted( int iKind, const Vector &vecStart, const Vector &vecCenter )
{
	return true;
}

inline Vector SteveDeltaToSourceShared( const steve::Vec3d &v )
{
	return Vector( (float)v.x, (float)-v.z, (float)v.y ) * STEVE_BLOCK_HU;
}

// Minecraft half-hearts to TF2 damage (mobs.h mobTf2Scale), as Steve's hearts.
inline float SteveTfScaleShared()
{
	return steve::mobTf2Scale( GetPlayerClassData( TF_CLASS_STEVE )->m_nMaxHealth );
}

// Where a wind charge bursts, and the way it pushes (AbstractWindCharge.onHitBlock / onHitEntity): 0.25 blocks off the
// surface it hit, along that surface's normal. A hit on a player pushes along the flight instead. pos and delta are
// the charge's state after the tick that hit.
inline void SteveWindBurstSite( const steve::Vec3d &pos, const steve::Vec3d &delta, const steve::ProjectileTickResult &result, Vector &vecCenter, Vector &vecNormal )
{
	Vector vecFlight = SteveDeltaToSourceShared( delta );
	if ( VectorNormalize( vecFlight ) < 0.001f )
		vecFlight.Init( 1, 0, 0 );

	vecNormal = -vecFlight;	// a miss at the end of its flight: back the way it came
	if ( result.kind == steve::ProjectileTickResult::Kind::HitPlayer )
	{
		vecNormal = vecFlight;
	}
	else if ( result.kind == steve::ProjectileTickResult::Kind::HitBlock )
	{
		// The face of the block it struck that the hit point is nearest to.
		const double d[6] = { result.location.x - result.block.x, result.block.x + 1.0 - result.location.x,
							  result.location.y - result.block.y, result.block.y + 1.0 - result.location.y,
							  result.location.z - result.block.z, result.block.z + 1.0 - result.location.z };
		int iFace = 0;
		for ( int i = 1; i < 6; ++i )
		{
			if ( d[i] < d[iFace] )
				iFace = i;
		}
		const double dSign = ( iFace & 1 ) ? 1.0 : -1.0;
		const steve::Vec3d n{ iFace < 2 ? dSign : 0.0, ( iFace >= 2 && iFace < 4 ) ? dSign : 0.0, iFace >= 4 ? dSign : 0.0 };
		vecNormal = Vector( (float)n.x, (float)-n.z, (float)n.y );
	}
	else if ( result.kind == steve::ProjectileTickResult::Kind::HitWorld )
	{
		const Vector vecFrom = SteveToSource( pos );
		trace_t tr;
		UTIL_TraceLine( vecFrom, vecFrom + SteveDeltaToSourceShared( delta ) * 1.1f, MASK_SOLID_BRUSHONLY, NULL, COLLISION_GROUP_NONE, &tr );
		if ( tr.DidHit() )
			vecNormal = tr.plane.normal;
	}
	vecCenter = SteveToSource( result.location ) + vecNormal * ( steve::kWindChargeBurstOffset * STEVE_BLOCK_HU );
}

// Where a fireball explodes: its hit point, pulled a block back out of the wall along its flight.
inline Vector SteveFireballBlastSite( const steve::Vec3d &delta, const steve::ProjectileTickResult &result )
{
	Vector vecFlight = SteveDeltaToSourceShared( delta );
	if ( VectorNormalize( vecFlight ) < 0.001f )
		vecFlight = vec3_origin;
	return SteveToSource( result.location ) - vecFlight * 1.0f;
}

// Does the player's hull fit at this spot, clear of the map and of Steve's blocks?
inline bool SteveHullFitsShared( CBasePlayer *pPlayer, const Vector &pos )
{
	trace_t tr;
	UTIL_TraceHull( pos, pos, pPlayer->CollisionProp()->OBBMins(), pPlayer->CollisionProp()->OBBMaxs(), MASK_PLAYERSOLID, pPlayer,
					COLLISION_GROUP_PLAYER_MOVEMENT, &tr );
	return !tr.startsolid && !tr.allsolid && tr.fraction >= 1.0f;
}

// Where the thrower lands: the hit point backed off along the flight, then the nearest spot around it
// (close first) that the player's hull fits in. A pearl into a ceiling puts their head under it.
inline bool SteveFindPearlLandingShared( CBasePlayer *pPlayer, const Vector &vecHit, const Vector &vecFlight, Vector &vecOut )
{
	Vector dir = vecFlight;
	if ( VectorNormalize( dir ) < 0.001f )
		dir = vec3_origin;
	const Vector base = vecHit - dir * 20.0f;
	const float flTall = pPlayer->CollisionProp()->OBBMaxs().z;
	const float flHeights[] = { 0.0f, 8.0f, -flTall * 0.5f, -flTall, 18.0f, 36.0f, 54.0f };
	static const float s_Radii[] = { 0.0f, 16.0f, 32.0f, 48.0f };
	for ( int r = 0; r < ARRAYSIZE( s_Radii ); ++r )
	{
		for ( int h = 0; h < ARRAYSIZE( flHeights ); ++h )
		{
			const int nAngles = s_Radii[r] > 0.0f ? 8 : 1;
			for ( int a = 0; a < nAngles; ++a )
			{
				const float ang = DEG2RAD( a * 360.0f / nAngles );
				const Vector pos = base + Vector( cosf( ang ) * s_Radii[r], sinf( ang ) * s_Radii[r], flHeights[h] );
				if ( SteveHullFitsShared( pPlayer, pos ) )
				{
					vecOut = pos;
					return true;
				}
			}
		}
	}
	return false;
}

// TF's DamageForce (tf_player.cpp), which the server's push from damage and the shooter's client both use.
inline float SteveDamageForce( const Vector &size, float damage, float scale )
{
	const float force = damage * ( ( 48 * 48 * 82.0f ) / ( size.x * size.y * size.z ) ) * scale;
	return MIN( force, 1000.0f );
}

// The effect's movement, at the end of the shooter's command (not the damage, which the server deals when the shot bursts).
// False if it did nothing.
// *pflDamage, if given, is what the burst costs him in health (the server deals it): a fireball's blast on him, a pearl's fall.
inline bool SteveApplySelfEffect( CBasePlayer *pPlayer, const SteveSelfEffect_t &e, float *pflDamage = NULL )
{
	if ( pflDamage )
		*pflDamage = 0.0f;
	switch ( e.kind )
	{
	case STEVE_EFFECT_WIND:
	{
		const float flDist = ( pPlayer->GetAbsOrigin() - e.vecA ).Length() / STEVE_BLOCK_HU;
		const float flKnock = steve::windKnockback( flDist, steve::kWindChargeRadius, steve::kWindChargeKnockback * steve_wind_charge_knockback_scale.GetFloat() );
		if ( flKnock <= 0.0f )
			return false;
		// SteveWindPush for the shooter: it always works, and on the ground he's hopped off it as an airblast does.
		Vector vecImpulse = e.vecB * ( flKnock * steve_wind_speed.GetFloat() );
		if ( ( pPlayer->GetFlags() & FL_ONGROUND ) && vecImpulse.z < 268.3f )
			vecImpulse.z = 268.3f;
		pPlayer->RemoveFlag( FL_ONGROUND );
		pPlayer->ApplyAbsVelocityImpulse( vecImpulse );
		return true;
	}
	case STEVE_EFFECT_FIREBALL:
	{
		// TF's radius damage on its own attacker (CTFRadiusDamageInfo::ApplyToEntity: a half-falloff blast) and the
		// push CTFPlayer::ApplyPushFromDamage gives a class that isn't a Soldier from its own blast.
		const float flRadius = steve_fireball_radius.GetFloat();
		const float flBase = (float)steve::SteveWorld::kFireballImpactDamage * SteveTfScaleShared() * steve_fireball_damage_scale.GetFloat();
		const float flDist = MIN( ( e.vecA - pPlayer->WorldSpaceCenter() ).Length(), ( e.vecA - pPlayer->GetAbsOrigin() ).Length() );
		if ( flDist > flRadius )
			return false;
		const float flDamage = RemapValClamped( flDist, 0.0f, flRadius, flBase, flBase * 0.5f );
		// Aimed from the blast (a little lower than it is, so he tends to fly upward) at him.
		Vector vecDir = e.vecA - Vector( 0.0f, 0.0f, 10.0f ) - pPlayer->WorldSpaceCenter();
		VectorNormalize( vecDir );
		Vector vecSize = Steve_ForceSize( pPlayer );
		if ( vecSize == VEC_DUCK_HULL_MAX - VEC_DUCK_HULL_MIN )
			vecSize.z = 55;	// the ducking blast jump's size (tf_player.cpp)
		pPlayer->ApplyAbsVelocityImpulse( vecDir * -SteveDamageForce( vecSize, flDamage, 9 ) );	// DAMAGE_FORCE_SCALE_SELF
		if ( pflDamage )
			*pflDamage = flDamage;
		return true;
	}
	case STEVE_EFFECT_MACE:
	{
		// MaceItem.hurtEnemy: setDeltaMovement(Y 0.01), so he stops falling.
		Vector vecVel = pPlayer->GetAbsVelocity();
		vecVel.z = 0.01f * STEVE_BLOCK_HU / STEVE_TICK_INTERVAL;
		pPlayer->SetAbsVelocity( vecVel );
		// The Wind Burst enchantment: a burst at his feet. SteveWindPush for the one it's his: no line of sight needed, and
		// on the ground he's hopped off it.
		const int iLevel = clamp( steve_mace_wind_burst_level.GetInt(), 0, 3 );
		if ( iLevel > 0 )
		{
			const Vector vecCenter = pPlayer->GetAbsOrigin();
			const float flKnock = steve::windKnockback( 0.0f, steve::kWindBurstRadius, steve::kWindBurstKnockback[iLevel - 1] );
			Vector vecDir = pPlayer->EyePosition() - vecCenter;
			if ( VectorNormalize( vecDir ) < 0.001f )
				vecDir.Init( 0, 0, 1 );
			Vector vecImpulse = vecDir * ( flKnock * steve_wind_speed.GetFloat() );
			if ( ( pPlayer->GetFlags() & FL_ONGROUND ) && vecImpulse.z < 268.3f )
				vecImpulse.z = 268.3f;
			pPlayer->RemoveFlag( FL_ONGROUND );
			pPlayer->ApplyAbsVelocityImpulse( vecImpulse );
		}
		return true;
	}
	case STEVE_EFFECT_PEARL:
	{
		Vector vecLand;
		if ( !SteveFindPearlLandingShared( pPlayer, e.vecA, e.vecB, vecLand ) )
			return false;
		pPlayer->SetGroundEntity( NULL );
#ifdef GAME_DLL
		pPlayer->Teleport( &vecLand, NULL, &vec3_origin );
#else
		pPlayer->SetAbsOrigin( vecLand );
		pPlayer->SetAbsVelocity( vec3_origin );
#endif
		pPlayer->m_Local.m_flFallVelocity = 0.0f;	// fallDistance = 0
		if ( pflDamage )
			*pflDamage = steve::kPearlFallDamage * SteveTfScaleShared() * steve_pearl_damage_scale.GetFloat();
		return true;
	}
	default:
		return false;
	}
}

//-----------------------------------------------------------------------------
// Where a spawn egg puts a mob. The server places the mob there (steve_mob_server.cpp SteveServer_UseSpawnEgg, which
// goes on to check the nav mesh and no-build zones) and the Crafter's client shows it there at once.
//-----------------------------------------------------------------------------
// The height a mob moves with: its Minecraft height, capped by steve_mob_max_hull_height.
inline float SteveMobMoveHeight( steve::MobType type, int iCubeSize = 0 )
{
	return MIN( steve::mobStatsFor( type, iCubeSize ? iCubeSize : steve::kMagmaCubeLargeSize ).height, steve_mob_max_hull_height.GetFloat() ) * STEVE_BLOCK_HU;
}

// Half the width a mob moves with: its Minecraft width, capped by steve_mob_max_hull.
inline float SteveMobMoveHalfWidth( steve::MobType type, int iCubeSize = 0 )
{
	return MIN( steve::mobStatsFor( type, iCubeSize ? iCubeSize : steve::kMagmaCubeLargeSize ).width, steve_mob_max_hull.GetFloat() ) * 0.5f * STEVE_BLOCK_HU;
}

// The spot, or false with why not in szFail. flReach is in blocks.
inline bool SteveMobSpawnSite( CBasePlayer *pPlayer, steve::MobType type, float flReach, Vector &vecPos, char *szFail, int nFail )
{
	Vector vecFwd;
	AngleVectors( pPlayer->EyeAngles(), &vecFwd );
	const Vector vecStart = pPlayer->EyePosition();
	trace_t tr;
	CTraceFilterSimple filter( pPlayer, COLLISION_GROUP_NONE );
	UTIL_TraceLine( vecStart, vecStart + vecFwd * flReach * STEVE_BLOCK_HU, MASK_PLAYERSOLID, &filter, &tr );
	if ( tr.startsolid )
	{
		V_snprintf( szFail, nFail, "your eyes are inside a solid (%s)", tr.m_pEnt ? tr.m_pEnt->GetClassname() : "world" );
		return false;
	}
	if ( tr.fraction >= 1.0f ) // like Minecraft, the egg needs a surface to be used on
	{
		V_snprintf( szFail, nFail, "nothing to place it on within %.0f blocks (steve_mob_spawn_reach for eggs); aim at the ground", flReach );
		return false;
	}

	// Room to stand: its movement hull (big mobs' is narrower than their hitbox). A flier's whole hitbox is checked further down.
	Vector fullMins, fullMaxs;
	SteveMobBounds( type, fullMins, fullMaxs );
	const bool bFlies = steve::mobFlies( type );
	const float flHalf = SteveMobMoveHalfWidth( type );
	const Vector mins( -flHalf, -flHalf, 0.0f ), maxs( flHalf, flHalf, SteveMobMoveHeight( type ) );
	// Where the mob goes: under the aimed point, or out from a wall at its foot. Anything facing up at all
	// (floors, slopes, stair treads, bumpy displacements) counts as ground.
	Vector vecPoint = tr.endpos;
	float flDrop = 1.0f * STEVE_BLOCK_HU;
	if ( tr.plane.normal.z < -0.3f )
	{
		V_snprintf( szFail, nFail, "aimed at the underside of a surface (%s)", tr.m_pEnt ? tr.m_pEnt->GetClassname() : "world" );
		return false;
	}
	if ( tr.plane.normal.z < 0.3f )
	{
		// A wall (or a stair riser): out from it by half the mob's width, to find the floor at its foot.
		Vector vecOut = tr.plane.normal;
		vecOut.z = 0.0f;
		vecOut.NormalizeInPlace();
		vecPoint = tr.endpos + vecOut * ( ( bFlies ? fullMaxs.x : flHalf ) + 2.0f );	// a flier's whole width must clear the wall
		flDrop = 2.0f * STEVE_BLOCK_HU;
	}

	// Settle its box onto the ground there, swept down from above so that slopes, steps and bumps don't
	// block it (a box set down at the aimed point digs its corners into uneven ground). A low ceiling
	// just means it starts lower.
	vecPos = vecPoint;
	bool bPlaced = false;
	const char *pszBlocker = "?";
	const float flLifts[] = { 1.5f, 1.0f, 0.5f, 0.1f };
	for ( int i = 0; i < ARRAYSIZE( flLifts ) && !bPlaced; ++i )
	{
		trace_t up, hull;
		const Vector vecFrom = vecPoint + Vector( 0, 0, flLifts[i] * STEVE_BLOCK_HU );
		UTIL_TraceLine( vecPoint + Vector( 0, 0, 1.0f ), vecFrom, MASK_NPCSOLID | CONTENTS_PLAYERCLIP, &filter, &up );
		if ( up.fraction < 1.0f )
		{
			pszBlocker = up.m_pEnt ? up.m_pEnt->GetClassname() : "world";
			continue; // a ceiling or ledge overhead: starting above it would land the mob on top of it
		}
		UTIL_TraceHull( vecFrom, vecPoint - Vector( 0, 0, flDrop ), mins, maxs, MASK_NPCSOLID | CONTENTS_PLAYERCLIP, &filter, &hull );
		if ( hull.startsolid || hull.allsolid )
		{
			pszBlocker = hull.m_pEnt ? hull.m_pEnt->GetClassname() : "world";
			continue; // no room up there: try lower
		}
		if ( hull.fraction >= 1.0f )
		{
			V_snprintf( szFail, nFail, "no ground under the aimed point (nothing within %.1f blocks)", flDrop / STEVE_BLOCK_HU );
			return false;
		}
		vecPos = hull.endpos;
		bPlaced = true;
	}
	if ( !bPlaced )
	{
		V_snprintf( szFail, nFail, "not enough room for a %s here: blocked by %s (aimed at %s)", steve::mobStats( type ).name, pszBlocker, tr.m_pEnt ? tr.m_pEnt->GetClassname() : "world" );
		return false;
	}
	vecPos.z += 1.0f;
	// A flier is shown at its full size and mustn't overlap a wall or the ceiling, but it floats: a bump in the ground lifts it
	// a little (up to a block) instead of refusing it. The ground was settled with the movement hull above, so this only has
	// to find the room around and overhead.
	if ( bFlies )
	{
		bool bClear = false;
		for ( float flLift = 0.0f; flLift <= 1.0f && !bClear; flLift += 0.25f )
		{
			trace_t box;
			const Vector vecAt = vecPos + Vector( 0, 0, flLift * STEVE_BLOCK_HU );
			UTIL_TraceHull( vecAt, vecAt, fullMins, fullMaxs, MASK_NPCSOLID | CONTENTS_PLAYERCLIP, &filter, &box );
			if ( !box.startsolid && !box.allsolid )
			{
				vecPos = vecAt;
				bClear = true;
			}
		}
		if ( !bClear )
		{
			V_snprintf( szFail, nFail, "not enough room for a %s here", steve::mobStats( type ).name );
			return false;
		}
	}
	return true;
}

//-----------------------------------------------------------------------------
// The mace's smash, which his client predicts when its own swing hits something as his fall is long enough.
//-----------------------------------------------------------------------------
// Whatever holds him up starts his fall over: the ground, a ladder, water, a cart. flPeak is the highest he has been
// since; both sides keep it per command.
inline void SteveTrackFallPeak( CBasePlayer *pPlayer, float &flPeak )
{
	if ( pPlayer->GetGroundEntity() != NULL || pPlayer->GetMoveType() == MOVETYPE_LADDER || pPlayer->GetWaterLevel() >= 2 || pPlayer->GetMoveParent() )
		flPeak = pPlayer->GetAbsOrigin().z;
	else
		flPeak = MAX( flPeak, pPlayer->GetAbsOrigin().z );
}

// How far he has fallen (blocks) since flPeak. The mace's smash needs 1.5.
inline float SteveFallDistanceFrom( CBasePlayer *pPlayer, float flPeak )
{
	if ( pPlayer->GetGroundEntity() != NULL )
		return 0.0f;
	return MAX( 0.0f, ( flPeak - pPlayer->GetAbsOrigin().z ) / STEVE_BLOCK_HU );
}

// The smash's sound: 0 a victim in the air, 1 on the ground, 2 on the ground after a long fall.
inline int SteveMaceSmashSound( CBaseEntity *pVictim, float flFall )
{
	return !( pVictim->GetFlags() & FL_ONGROUND ) ? 0 : flFall > steve::kMaceHeavyFallThreshold ? 2 : 1;
}

inline const char *SteveMaceSmashSoundName( int iSound )
{
	return iSound == 0 ? "Steve.item.mace.smash_air" : iSound == 2 ? "Steve.item.mace.smash_ground_heavy" : "Steve.item.mace.smash_ground";
}

#endif // STEVE_SHOTS_H
