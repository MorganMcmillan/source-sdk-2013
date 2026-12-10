//========= Steve (TF2 Realms) ================================================
//
// CSteveGrid: the single entity that holds every block Steve places
// (Steve Class Design Document, "Technical plan"). One edict for the whole
// map, so a server full of Steves never runs out of networked entities.
//
//  - Collision: SOLID_CUSTOM. Each 16^3 section's blocks are merged into
//    boxes (steve::buildSectionCollision) and turned into a CPhysCollide;
//    TestCollision traces rays and hulls against them, so players, bullets,
//    rockets and stickies all hit blocks, on the server and in client
//    prediction.
//  - Server: owns the steve::SteveWorld simulation (steve_grid_server.cpp).
//  - Client: mirrors the grid from STEVE_USERMSG messages and draws it
//    (c_steve_grid.cpp).
//
//=============================================================================
#ifndef STEVE_GRID_H
#define STEVE_GRID_H
#ifdef _WIN32
#pragma once
#endif

#include "steve_shared.h"

#ifdef CLIENT_DLL
#define CSteveGrid C_SteveGrid
#endif

namespace steve { class SteveWorld; }
class CPhysCollide;

class CSteveGrid : public CBaseEntity
{
public:
	DECLARE_CLASS( CSteveGrid, CBaseEntity );
	DECLARE_NETWORKCLASS();

	CSteveGrid();
	virtual ~CSteveGrid();

	static CSteveGrid *Get() { return s_pGrid; }

	steve::BlockGrid &Grid();
	const steve::BlockGrid &Grid() const { return const_cast< CSteveGrid * >( this )->Grid(); }

	virtual void Spawn() OVERRIDE;
	virtual bool TestCollision( const Ray_t &ray, unsigned int fContentsMask, trace_t &tr ) OVERRIDE;
	// SOLID_CUSTOM entities report their own bounds to the engine (USE_GAME_CODE); without this the
	// spatial partition sees an empty box at the origin and no trace ever reaches the grid.
	virtual void ComputeWorldSpaceSurroundingBox( Vector *pWorldMins, Vector *pWorldMaxs ) OVERRIDE;

	// Rebuild the collision of sections that changed, and the entity bounds.
	void RebuildSections( const steve::BlockPos *pSections, int nCount );
	// Prints what the collision does for a player-sized hull swept along dir (steve_trace / steve_sv_trace).
	void DebugCollision( const Vector &vecStart, const Vector &vecDir );

	// Trace a line against the grid only (outline shapes, like Minecraft's crosshair).
	steve::BlockHitResult TraceBlocks( const Vector &vecStart, const Vector &vecEnd ) const;

#ifdef CLIENT_DLL
	// c_steve_grid.cpp
	virtual void OnDataChanged( DataUpdateType_t updateType ) OVERRIDE;
	virtual bool ShouldDraw() OVERRIDE { return true; }
	virtual int DrawModel( int flags ) OVERRIDE;
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE;
	virtual RenderGroup_t GetRenderGroup() OVERRIDE { return RENDER_GROUP_OPAQUE_ENTITY; }
	virtual void ClientThink() OVERRIDE;
	virtual void UpdateOnRemove() OVERRIDE;

	void ReceiveFragment( bf_read &msg );
	bool HasFire( const steve::BlockPos &p ) const;
	// Steve's own placing and mining show at once: PredictBlock changes the mirror now, and the server's reply (or
	// nothing, after the round trip) settles it. See ReceiveFragment. Collision and meshes follow with ApplyDirty.
	void PredictBlock( const steve::BlockPos &pos, steve::BlockState state );
	// A fire he has just lit with flint and steel, shown at once; the server's message confirms it, and nobody's
	// answer within the round trip takes it away.
	void PredictFire( const steve::FireChange &fire );
	bool HasFireAt( const steve::BlockPos &pos ) const { return FindFire( pos ) != -1; }
	int PredictedMetalSpend() const;	// metal the predicted placements will cost, which the networked ammo doesn't show yet
	void ApplyDirty();
	// The client's blocks, in a SteveWorld so the local rider's minecart can run Minecart::tick on them.
	steve::SteveWorld &ClientWorld() { return *m_pClientWorld; }

private:
	void RebuildRenderSection( const steve::BlockPos &section );
	void RebuildFireQuads();

	steve::SteveWorld *m_pClientWorld;
	CUtlVector< uint8 > m_Pending;		// message fragments being reassembled
	struct RenderSection_t;
	CUtlVector< RenderSection_t * > m_RenderSections;
	CUtlVector< steve::FireChange > m_Fires;	// lit fires: pos, team (< 0 ordinary) and attached surface
	struct Predicted_t
	{
		steve::BlockPos pos;
		steve::BlockState before, predicted;
		double flExpire;	// Plat_FloatTime; no answer by then: the server refused it
	};
	std::vector< Predicted_t > m_Predicted;
	struct PredictedFire_t
	{
		steve::BlockPos pos;
		double flExpire;
	};
	std::vector< PredictedFire_t > m_PredictedFires;
	int FindFire( const steve::BlockPos &p ) const;
	CUtlVector< steve::Quad > m_FireQuads;
	bool m_bFireDirty;
public:
#else
	// steve_grid_server.cpp
	virtual int UpdateTransmitState() OVERRIDE;
	virtual void UpdateOnRemove() OVERRIDE;
	virtual void TraceAttack( const CTakeDamageInfo &info, const Vector &vecDir, trace_t *ptr, CDmgAccumulator *pAccumulator ) OVERRIDE;
	virtual int OnTakeDamage( const CTakeDamageInfo &info ) OVERRIDE;
	void GridThink();

	steve::SteveWorld &World() { return *m_pWorld; }
	class CSteveServerHooks &Hooks() { return *m_pHooks; }
	void SendFullSync( CBasePlayer *pPlayer );
	// TF explosions (CTFGameRules::RadiusDamage) damage blocks in their radius.
	void OnRadiusDamage( const CTakeDamageInfo &info, const Vector &vecSrc, float flRadius );

private:
	void InitServerWorld();
	void Flush();
	void SyncMirrorEntities();
	void UpdatePlayers();
	void UpdateRiders();

	steve::SteveWorld *m_pWorld;
	class CSteveServerHooks *m_pHooks;
	float m_flTickAccumulator;
	float m_flLastThink;
	CUtlVector< EHANDLE > m_MirrorTnt;
	CUtlVector< EHANDLE > m_MirrorCarts;
public:
#endif

private:
	struct SectionCollide_t
	{
		steve::BlockPos pos;
		std::vector< Vector > boxMins, boxMaxs;	// merged solid boxes, Source units (all axis-aligned), then rail boxes, then ladder cells
		int nSolid;								// boxes [nSolid, nShot) are rails: hit by bullets, walked through
		int nShot;								// boxes [nShot, end) are ladder cells: only a CONTENTS_LADDER trace (the climbing probe) hits them
		std::vector< Vector > ladderNormal;		// per ladder cell: the way it faces, in Source space
		Vector mins, maxs;
	};
	CUtlVector< SectionCollide_t > m_Collides;
	void RecomputeBounds();

	static CSteveGrid *s_pGrid;
};

//-----------------------------------------------------------------------------
// Placement, shared so the client's placement preview picks the same cell as
// the server (steve_grid.cpp). The client can't see no-build zones, so its
// preview may show a block the server then refuses there.
//-----------------------------------------------------------------------------
class CBasePlayer;	// C_BasePlayer on the client (shared_classnames.h)

// Metal per block (the replicated steve_cost_* convars).
int Steve_CostOf( steve::BlockState state );
// Where the player is pointing: Steve's blocks or the map, whichever is nearer
// (How Placement Works.md, step 1), within steve_reach.
bool Steve_PointedAt( CBasePlayer *pPlayer, steve::PlacementHit &hit );
// Minecraft's explosion particles at a blast; large (radius >= 2) is the 48-sprite burst, else one sprite.
void Steve_SendHit( CBaseEntity *pVictim, bool bCrit );	// his weapon hit it: everyone flashes it red, and a crit bursts particles
void Steve_AirblastBlocks( const Vector &vecOrigin, const Vector &vecDir, int iPlayer, int iTeam );	// a Pyro's airblast on Steve's blocks: puts out fire, knocks primed TNT along
void Steve_SendExplosion( const Vector &center, float flRadius, bool bGust = false, CBasePlayer *pExclude = NULL );	// pExclude: not sent to him
// The horizontal direction the player faces (for extending a rail).
steve::Direction Steve_FacingDirection( CBasePlayer *pPlayer );
// The block-type part of placement: every attempt from steve::placementAttempts, validated in order.
// Returns the first valid cell's result (Placed), or the first attempt's failure; *pbSilent is set when
// a failure should not be reported (a rail extension with no valid cell does nothing).
// slope: which rail item (up-rails and down-rails extend a run one block up or down).
// *pResolved, if given, is the state that goes in (a ladder's facing is picked by the placement).
steve::PlaceResult Steve_FindPlacement( const steve::PlacementWorld &world, CBasePlayer *pPlayer, steve::BlockState state,
										steve::PlacementHit &used, steve::BlockPos *pCell, bool *pbSilent,
										steve::RailSlope slope = steve::RailSlope::Flat, steve::BlockState *pResolved = NULL );

// PlacementWorld checks that both sides can run with traces.
bool Steve_IntersectsWorldGeometry( const steve::AABB &box );
bool Steve_WorldSupportsFloor( const steve::BlockPos &cell );
// A brush covers the face of wallCell that `face` points out of, so a ladder facing that way can hang on it.
bool Steve_WorldSupportsWall( const steve::BlockPos &wallCell, steve::Direction face );
bool Steve_PlayerInBox( const steve::AABB &box );

#endif // STEVE_GRID_H
