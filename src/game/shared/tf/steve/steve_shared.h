//========= Steve (TF2 Realms) ================================================
//
// Glue between steve_core (the Minecraft port, plain C++14) and Source.
//
// Coordinates: steve_core uses Minecraft's axes (X east, Y up, Z south) in
// blocks. Source is X forward, Y left, Z up in hammer units. One block is
// STEVE_BLOCK_HU units and grid cell (0,0,0) sits at the world origin:
//   source = (grid.x, -grid.z, grid.y) * STEVE_BLOCK_HU
// This is a proper rotation (no mirroring), so quad winding is preserved.
//
//=============================================================================
#ifndef STEVE_SHARED_H
#define STEVE_SHARED_H
#ifdef _WIN32
#pragma once
#endif

// steve_core pulls in STL headers, which break under Valve's min/max macros.
#include "tier0/valve_minmax_off.h"
#include "steve/block_grid.h"
#include "steve/entity_models.h"
#include "steve/meshing.h"
#include "steve/raycast.h"
#include "steve/network.h"
#include "steve/placement.h"
#include "tier0/valve_minmax_on.h"

// Minecraft's block is ~1 m and a TF2 player is 83 units (~1.8 blocks).
#define STEVE_BLOCK_HU 48.0f

// One SteveWorld tick is one Minecraft game tick.
#define STEVE_TICK_INTERVAL 0.05f

// Name of the user message that carries steve::net messages, fragmented.
#define STEVE_USERMSG "SteveGrid"
#define STEVE_USERMSG_CHUNK 240

inline Vector SteveToSource( const steve::Vec3d &g )
{
	return Vector( (float)g.x * STEVE_BLOCK_HU, -(float)g.z * STEVE_BLOCK_HU, (float)g.y * STEVE_BLOCK_HU );
}

inline Vector SteveToSource( float x, float y, float z )
{
	return Vector( x * STEVE_BLOCK_HU, -z * STEVE_BLOCK_HU, y * STEVE_BLOCK_HU );
}

inline steve::Vec3d SourceToSteve( const Vector &s )
{
	steve::Vec3d g;
	g.x = s.x / STEVE_BLOCK_HU;
	g.y = s.z / STEVE_BLOCK_HU;
	g.z = -s.y / STEVE_BLOCK_HU;
	return g;
}

inline void SteveBoxToSource( const steve::AABB &b, Vector &mins, Vector &maxs )
{
	mins.Init( (float)b.minX * STEVE_BLOCK_HU, -(float)b.maxZ * STEVE_BLOCK_HU, (float)b.minY * STEVE_BLOCK_HU );
	maxs.Init( (float)b.maxX * STEVE_BLOCK_HU, -(float)b.minZ * STEVE_BLOCK_HU, (float)b.maxY * STEVE_BLOCK_HU );
}

inline steve::AABB SourceBoxToSteve( const Vector &mins, const Vector &maxs )
{
	steve::AABB b;
	b.minX = mins.x / STEVE_BLOCK_HU;
	b.maxX = maxs.x / STEVE_BLOCK_HU;
	b.minY = mins.z / STEVE_BLOCK_HU;
	b.maxY = maxs.z / STEVE_BLOCK_HU;
	b.minZ = -maxs.y / STEVE_BLOCK_HU;
	b.maxZ = -mins.y / STEVE_BLOCK_HU;
	return b;
}

inline Vector SteveDirToSource( steve::Direction d )
{
	return Vector( (float)steve::stepX( d ), -(float)steve::stepZ( d ), (float)steve::stepY( d ) );
}

inline steve::Direction SourceNormalToSteve( const Vector &n )
{
	return steve::getNearest( n.x, n.z, -n.y );
}

// Centre of a grid cell in Source space.
inline Vector SteveCellCenter( const steve::BlockPos &p )
{
	return SteveToSource( p.x + 0.5f, p.y + 0.5f, p.z + 0.5f );
}

// Material for a steve::Texture, as extracted by tools/extract_minecraft_assets.py.
const char *SteveMaterialName( steve::Texture texture, steve::DyeColor color );

// Wool colour for a TF team.
steve::DyeColor SteveTeamColor( int iTeam );

// The sound a block makes when it's broken.
inline const char *SteveBlockBreakSound( steve::BlockState s )
{
	switch ( s.type() )
	{
	case steve::BlockType::Rail: return "Steve.block.metal.break";
	case steve::BlockType::Ladder: return "Steve.block.ladder.break";
	case steve::BlockType::Tnt: return "Steve.block.grass.break";
	case steve::BlockType::Ice: return "Steve.block.glass.break";
	case steve::BlockType::Planks: return "Steve.block.wood.break";
	case steve::BlockType::EndStone:
	case steve::BlockType::Obsidian: return "Steve.block.stone.break";
	default: return "Steve.block.wool.break";
	}
}

// The sound a block makes when it's placed. Shared: the server plays it, and the owner's client plays it
// itself when it predicts the placement.
inline const char *SteveBlockPlaceSound( steve::BlockState s )
{
	switch ( s.type() )
	{
	case steve::BlockType::Rail: return "Steve.block.metal.place";
	case steve::BlockType::Ladder: return "Steve.block.ladder.place";
	case steve::BlockType::Tnt: return "Steve.block.grass.place";
	case steve::BlockType::Ice: return "Steve.block.glass.place";
	case steve::BlockType::Planks: return "Steve.block.wood.place";
	case steve::BlockType::EndStone:
	case steve::BlockType::Obsidian: return "Steve.block.stone.place";
	default: return "Steve.block.wool.place";
	}
}

#endif // STEVE_SHARED_H
