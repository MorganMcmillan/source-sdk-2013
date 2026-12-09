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
#include "tier0/valve_minmax_on.h"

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

#endif // STEVE_SHOTS_H
