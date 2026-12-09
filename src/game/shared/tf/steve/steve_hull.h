//========= Steve (TF2 Realms) ================================================
//
// Steve's player hull: Minecraft's size relative to a block (0.6 x 1.8 blocks, 1.5 when sneaking,
// eyes at 1.62 / 1.27), so he fits through a one-block gap.
//
//=============================================================================
#ifndef STEVE_HULL_H
#define STEVE_HULL_H
#ifdef _WIN32
#pragma once
#endif

// Steve's default taunt: he crouches and uncrouches this many times, each cycle taking this long
// (half crouched, half standing); a held taunt repeats until it ends. Purely a pose; his hull and view don't change.
#define STEVE_TAUNT_CYCLES		4
#define STEVE_TAUNT_CYCLE_TIME	0.3f
#define STEVE_TAUNT_DURATION	( STEVE_TAUNT_CYCLES * STEVE_TAUNT_CYCLE_TIME )

// True (and fills mins/maxs) when pEnt is a Steve player.
bool Steve_PlayerHull( const CBaseEntity *pEnt, bool bDucked, Vector &mins, Vector &maxs );
// The engine's default hull for everyone else; Steve's for Steve.
Vector Steve_HullMin( const CBaseEntity *pEnt, bool bDucked );
Vector Steve_HullMax( const CBaseEntity *pEnt, bool bDucked );
// Size for knockback formulas (they scale by 1/hull volume): the TF hull for Steve, so he's pushed like
// every other class instead of ~2.6x harder; WorldAlignSize() for everyone else.
Vector Steve_ForceSize( const CBaseEntity *pEnt );
// The crouched eye offset: Steve's, or vecDefault.
Vector Steve_DuckView( const CBaseEntity *pEnt, const Vector &vecDefault );

#endif // STEVE_HULL_H
