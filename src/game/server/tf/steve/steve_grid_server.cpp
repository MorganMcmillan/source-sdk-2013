//========= Steve (TF2 Realms) ================================================
//
// CSteveGrid, server half: runs steve::SteveWorld, implements its engine
// hooks with Source traces, sends block changes to clients, and turns TF
// damage, flames and airblast into block damage, fire and extinguishing.
//
// Player commands (bind them to keys):
//   steve_place <wool|tnt|rail|rail_up|rail_down>  place a block where you're looking
//   steve_cart                         put a minecart on the rail you're looking at
//   steve_ride                         get in / out of the nearest minecart (jump also exits)
//
//=============================================================================
#include "cbase.h"
#include <map>
#include "steve/steve_grid.h"
#include "steve/steve_entities.h"
#include "steve/steve_mob.h"
#include "steve/tf_weapon_steve.h"
#include "tf_player.h"
#include "tf_gamerules.h"
#include "tf_weapon_flamethrower.h"
#include "func_no_build.h"
#include "team_train_watcher.h"
#include "func_respawnroom.h"
#include "recipientfilter.h"
#include "collisionutils.h"
#include "igamesystem.h"
#include "filesystem.h"
#include "particle_parse.h"
#include "SoundEmitterSystem/isoundemittersystembase.h"

extern ISoundEmitterSystemBase *soundemitterbase;	// gameinterface.cpp
#include "in_buttons.h"

#include "tier0/valve_minmax_off.h"
#include "steve/world.h"
#include "steve/placement.h"
#include "tier0/valve_minmax_on.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// Tuning. Values marked TBD in the design doc are convars so playtests can
// change them without a rebuild.
//-----------------------------------------------------------------------------
ConVar steve_enabled( "steve_enabled", "1", FCVAR_NOTIFY, "Allow Steve's block building." );
ConVar steve_allowed_class( "steve_allowed_class", "0", FCVAR_NOTIFY, "TF class index allowed to use Steve's console commands (0 = any class for steve_cart and steve_ride, only Steve for steve_place)." );
// Costs are replicated so the HUD can show counts (steve_grid.cpp).
extern ConVar steve_cost_wool, steve_cost_rail, steve_cost_tnt, steve_cost_ladder, steve_cart_speed;
ConVar steve_tnt_damage_scale( "steve_tnt_damage_scale", "3", FCVAR_NOTIFY, "TF damage per Minecraft explosion half-heart." );
ConVar steve_tnt_knockback_scale( "steve_tnt_knockback_scale", "0.5", FCVAR_NOTIFY, "Scale on Minecraft explosion knockback." );
ConVar steve_block_damage_scale( "steve_block_damage_scale", "1", FCVAR_NOTIFY, "Scale on TF damage dealt to blocks." );
ConVar steve_fire_burn_time( "steve_fire_burn_time", "3", FCVAR_NOTIFY, "Afterburn seconds from standing in Steve's fire (shorter than a Pyro's)." );
ConVar steve_flame_range( "steve_flame_range", "5.5", FCVAR_NOTIFY, "Blocks a flamethrower reaches to light wool and TNT." );
extern ConVar steve_ignore_nobuild;	// steve_grid.cpp: shared
ConVar steve_enemy_ignites_tnt( "steve_enemy_ignites_tnt", "0", FCVAR_NOTIFY, "1: enemy damage lights TNT. 0: enemies break it quietly, like stickies." );

// The attacking team (BLUE in attack/defend and payload, the same convention the TF bots use) can't
// build or break anything during setup, otherwise a rail laid just outside the spawn lets everyone
// out before the gates open. (TF2 has no such rule for its own buildings; maps rely on func_nobuild.)
static bool SteveSetupLocked( const CBasePlayer *pPlayer )
{
	return !steve_ignore_nobuild.GetBool() && pPlayer && TFGameRules() && TFGameRules()->InSetup() &&
		   TFGameRules()->IsAttackDefenseMode() && pPlayer->GetTeamNumber() == TF_TEAM_BLUE;
}

static float s_flNextFlameIgnite[ MAX_PLAYERS + 1 ];
static float s_flNextTeamFireBurn[ MAX_PLAYERS + 1 ];
static float s_flLastAirblastTime[ MAX_PLAYERS + 1 ];
static float s_flNextSyncRequest[ MAX_PLAYERS + 1 ];
// Sections still to send to each joining player, and when the next one may go out.
static std::vector< steve::BlockPos > s_SyncQueue[ MAX_PLAYERS + 1 ];
static float s_flNextSyncSend;
// Positions one tick apart for each cart and primed TNT, so the mirror entities and riders can be moved smoothly
// between Minecraft's 20 ticks a second.
struct SteveTickPos_t { steve::Vec3d prev, cur; };
static std::map< int, SteveTickPos_t > s_CartTickPos, s_TntTickPos;

static void SteveRecordTickPos( std::map< int, SteveTickPos_t > &map, int id, const steve::Vec3d &pos )
{
	std::map< int, SteveTickPos_t >::iterator it = map.find( id );
	if ( it == map.end() )
	{
		SteveTickPos_t t = { pos, pos };
		map[id] = t;
	}
	else
	{
		it->second.prev = it->second.cur;
		it->second.cur = pos;
	}
}

static steve::Vec3d SteveSmoothPos( const std::map< int, SteveTickPos_t > &map, int id, const steve::Vec3d &pos, float f )
{
	std::map< int, SteveTickPos_t >::const_iterator it = map.find( id );
	if ( it == map.end() )
		return pos;
	const steve::Vec3d &a = it->second.prev, &b = it->second.cur;
	return steve::Vec3d{ a.x + ( b.x - a.x ) * f, a.y + ( b.y - a.y ) * f, a.z + ( b.z - a.z ) * f };
}

static int s_iRideCart[ MAX_PLAYERS + 1 ];	// steve::Minecart::id, 0 = not riding

static inline Vector SteveVecToSource( const steve::Vec3d &v )
{
	return Vector( (float)v.x, -(float)v.z, (float)v.y );
}

// The player whose mining is breaking s_MinedCell right now (set around the damage call in steve_weapons_server.cpp).
// Their client breaks the block in its own prediction and plays the sound, so the server leaves them out of it.
static CBasePlayer *s_pMiner = NULL;
static steve::BlockPos s_MinedCell;
void SteveServer_SetMiner( CBasePlayer *pPlayer, const steve::BlockPos &cell )
{
	s_pMiner = pPlayer;
	s_MinedCell = cell;
}

// bPredicted: the sound is the result of the owner's own click, which their client plays itself (c_steve_grid.cpp
// SteveClient_RunCommand), so the owner is left out. Only in effect while their usercmd runs.
// pExclude: a player left out of it, when their client plays it itself (a block they mined, see SteveServer_SetMiner).
static void PlaySteveSound( const char *pszSound, const Vector &vecPos, int iPitch = PITCH_NORM, bool bPredicted = false, CBasePlayer *pExclude = NULL )
{
	if ( soundemitterbase->GetSoundIndex( pszSound ) == -1 )
	{
		Msg( "steve: no soundscript entry for %s (assets not extracted, or not in game_sounds_steve.txt)\n", pszSound );
		return;
	}
	CPASAttenuationFilter filter( vecPos, pszSound );
	if ( bPredicted )
		filter.UsePredictionRules();
	if ( pExclude && pExclude->IsPredictingWeapons() )
		filter.RemoveRecipient( pExclude );
	EmitSound_t ep;
	ep.m_pSoundName = pszSound;
	ep.m_pOrigin = &vecPos;
	if ( iPitch != PITCH_NORM )
	{
		ep.m_nPitch = iPitch;
		ep.m_nFlags |= SND_CHANGE_PITCH;
	}
	CBaseEntity::EmitSound( filter, 0, ep );	// entity 0 places it at ep.m_pOrigin; the grid entity sits at the world origin, so its index put every sound there
}

static const char *BreakSound( steve::BlockState s ) { return SteveBlockBreakSound( s ); }

static void PlayerBox( CBasePlayer *pPlayer, Vector &mins, Vector &maxs )
{
	mins = pPlayer->GetAbsOrigin() + pPlayer->WorldAlignMins();
	maxs = pPlayer->GetAbsOrigin() + pPlayer->WorldAlignMaxs();
}

//-----------------------------------------------------------------------------
// Arrows trace like bullets against entities, except: players are tested
// separately (by their boxes), the grid is Steve's blocks (clipped by
// steve_core), other arrows and the shooter are ignored, and arrows pass
// through the shooter's team's buildings and payload cart.
//-----------------------------------------------------------------------------
// pEntity is team's payload cart: the train a team_train_watcher of that team
// tracks, or anything attached to it (the cart model, its dispenser trigger).
static bool SteveIsTeamCart( CBaseEntity *pEntity, int team )
{
	for ( int i = 0; i < ITFTeamTrainWatcher::AutoList().Count(); ++i )
	{
		CTeamTrainWatcher *pWatcher = static_cast< CTeamTrainWatcher * >( ITFTeamTrainWatcher::AutoList()[ i ] );
		CBaseEntity *pTrain = pWatcher ? pWatcher->GetTrainEntity() : NULL;
		if ( !pTrain || pWatcher->GetTeamNumber() != team )
			continue;
		for ( CBaseEntity *p = pEntity; p; p = p->GetMoveParent() )
			if ( p == pTrain )
				return true;
	}
	return false;
}

class CSteveArrowTraceFilter : public CTraceFilterSimple
{
public:
	CSteveArrowTraceFilter( CBaseEntity *pShooter )
		: CTraceFilterSimple( pShooter, COLLISION_GROUP_NONE ), m_iTeam( pShooter ? pShooter->GetTeamNumber() : TEAM_UNASSIGNED ) {}

	virtual bool ShouldHitEntity( IHandleEntity *pHandleEntity, int contentsMask ) OVERRIDE
	{
		CBaseEntity *pEntity = EntityFromEntityHandle( pHandleEntity );
		if ( !pEntity || pEntity->IsPlayer() || FClassnameIs( pEntity, "steve_grid" ) || FClassnameIs( pEntity, "steve_arrow" ) ||
			 FClassnameIs( pEntity, "steve_ender_pearl" ) || FClassnameIs( pEntity, "steve_fireball" ) )
			return false;
		if ( m_iTeam >= FIRST_GAME_TEAM )
		{
			if ( pEntity->IsBaseObject() && pEntity->GetTeamNumber() == m_iTeam )
				return false;
			if ( SteveIsTeamCart( pEntity, m_iTeam ) )
				return false;
		}
		return CTraceFilterSimple::ShouldHitEntity( pHandleEntity, contentsMask );
	}

private:
	int m_iTeam;
};

//-----------------------------------------------------------------------------
// steve::WorldHooks + steve::PlacementWorld on Source.
//-----------------------------------------------------------------------------
class CSteveServerHooks : public steve::WorldHooks, public steve::PlacementWorld
{
public:
	CSteveServerHooks( CSteveGrid *pGrid ) : m_pGrid( pGrid ), m_pPlacer( NULL ) {}

	CSteveGrid *m_pGrid;
	CTFPlayer *m_pPlacer;	// set while a placement is validated

	// --- WorldHooks ---
	virtual bool worldSupportsFloor( const steve::BlockPos &cell ) const OVERRIDE
	{
		return Steve_WorldSupportsFloor( cell );
	}

	virtual bool worldSupportsWall( const steve::BlockPos &wallCell, steve::Direction face ) const OVERRIDE
	{
		return Steve_WorldSupportsWall( wallCell, face );
	}

	virtual bool cellInsideWorldGeometry( const steve::BlockPos &cell ) const OVERRIDE
	{
		const Vector c = SteveCellCenter( cell );
		const float e = STEVE_BLOCK_HU * 0.5f - 0.5f;
		CTraceFilterWorldAndPropsOnly filter;
		trace_t tr;
		UTIL_TraceHull( c, c, Vector( -e, -e, -e ), Vector( e, e, e ), MASK_PLAYERSOLID_BRUSHONLY, &filter, &tr );
		return tr.startsolid;
	}

	virtual double worldCollide( steve::Axis axis, const steve::AABB &box, double distance ) const OVERRIDE
	{
		if ( distance == 0.0 )
			return 0.0;
		Vector mins, maxs;
		SteveBoxToSource( box, mins, maxs );
		const Vector c = ( mins + maxs ) * 0.5f;
		const Vector ext = ( maxs - mins ) * 0.5f - Vector( 0.1f, 0.1f, 0.1f );
		Vector dir = axis == steve::Axis::X ? Vector( 1, 0, 0 ) : axis == steve::Axis::Y ? Vector( 0, 0, 1 ) : Vector( 0, -1, 0 );
		CTraceFilterWorldAndPropsOnly filter;
		trace_t tr;
		UTIL_TraceHull( c, c + dir * (float)( distance * STEVE_BLOCK_HU ), -ext, ext, MASK_PLAYERSOLID_BRUSHONLY, &filter, &tr );
		// VoxelShapes.collide ignores shapes the box already overlaps, so an
		// entity can always move out of a solid. A brush the hull starts in but
		// leaves doesn't change tr.fraction; one it stays inside is allsolid.
		if ( tr.allsolid )
			return 0.0;
		return distance * tr.fraction;
	}

	virtual steve::Vec3d worldPushOut( const steve::AABB &box, double maxDistance ) const OVERRIDE
	{
		Vector mins, maxs;
		SteveBoxToSource( box, mins, maxs );
		const Vector c = ( mins + maxs ) * 0.5f;
		const Vector ext = ( maxs - mins ) * 0.5f - Vector( 0.1f, 0.1f, 0.1f );
		CTraceFilterWorldAndPropsOnly filter;
		trace_t tr;
		UTIL_TraceHull( c, c, -ext, ext, MASK_PLAYERSOLID_BRUSHONLY, &filter, &tr );
		if ( !tr.startsolid )
			return steve::Vec3d{ 0, 0, 0 };
		// Sweep the box back in from each side and keep the shortest way out (up first on ties).
		static const Vector s_Dirs[6] = { Vector( 0, 0, 1 ), Vector( 1, 0, 0 ), Vector( -1, 0, 0 ),
										  Vector( 0, 1, 0 ), Vector( 0, -1, 0 ), Vector( 0, 0, -1 ) };
		const float reach = (float)maxDistance * STEVE_BLOCK_HU;
		float best = FLT_MAX;
		Vector bestOffset( 0, 0, 0 );
		for ( int i = 0; i < 6; ++i )
		{
			UTIL_TraceHull( c + s_Dirs[i] * reach, c, -ext, ext, MASK_PLAYERSOLID_BRUSHONLY, &filter, &tr );
			if ( tr.startsolid || tr.fraction >= 1.0f )
				continue;
			const float d = reach * ( 1.0f - tr.fraction );
			if ( d < best )
			{
				best = d;
				bestOffset = tr.endpos - c;
			}
		}
		return SourceToSteve( bestOffset );
	}

	virtual steve::Optional< steve::WorldTraceHit > worldClip( const steve::Vec3d &from, const steve::Vec3d &to ) const OVERRIDE
	{
		CTraceFilterWorldAndPropsOnly filter;
		trace_t tr;
		const Vector start = SteveToSource( from ), end = SteveToSource( to );
		UTIL_TraceLine( start, end, MASK_SOLID_BRUSHONLY, &filter, &tr );
		// VoxelShape.clip: a ray that starts on a surface (or within the
		// hull-collision skin, as entities resting on brushes do) and leaves
		// it doesn't hit that surface. Rays that start deeper still do.
		if ( tr.startsolid && ( tr.allsolid || tr.fractionleftsolid * ( end - start ).Length() > 0.5f ) )
			return steve::WorldTraceHit{ from, steve::Direction::Up };
		if ( tr.fraction >= 1.0f )
			return steve::none;
		return steve::WorldTraceHit{ SourceToSteve( tr.endpos ), SourceNormalToSteve( tr.plane.normal ) };
	}

	virtual steve::Optional< steve::PlayerTraceHit > playerClip( const steve::Vec3d &from, const steve::Vec3d &to, int ignorePlayerId ) const OVERRIDE
	{
		const Vector start = SteveToSource( from ), delta = SteveToSource( to ) - start;
		float best = 1.0f;
		steve::Optional< steve::PlayerTraceHit > hit;
		for ( int i = 1; i <= gpGlobals->maxClients; ++i )
		{
			CBasePlayer *pPlayer = UTIL_PlayerByIndex( i );
			if ( !pPlayer || !pPlayer->IsAlive() || i == ignorePlayerId )
				continue;
			Vector pMins, pMaxs;
			PlayerBox( pPlayer, pMins, pMaxs );
			CBaseTrace tr;
			if ( IntersectRayWithBox( start, delta, pMins, pMaxs, 0.0f, &tr ) && tr.fraction < best )
			{
				best = tr.fraction;
				hit = steve::PlayerTraceHit{ i, SourceToSteve( start + delta * tr.fraction ) };
			}
		}
		// Steve's mobs: tested by their boxes like players (the trace below can miss them). The hit's
		// playerId is the mob's entity index; the shooter itself (a skeleton) is skipped.
		CUtlVector< CBaseCombatCharacter * > mobs;
		SteveServer_CollectMobs( &mobs );
		FOR_EACH_VEC( mobs, m )
		{
			CBaseCombatCharacter *pMob = mobs[m];
			if ( !pMob->IsAlive() || pMob->entindex() == ignorePlayerId )
				continue;
			CBaseTrace tr;
			if ( IntersectRayWithBox( start, delta, pMob->GetAbsOrigin() + pMob->WorldAlignMins(), pMob->GetAbsOrigin() + pMob->WorldAlignMaxs(), 0.0f, &tr ) && tr.fraction < best )
			{
				best = tr.fraction;
				hit = steve::PlayerTraceHit{ pMob->entindex(), SourceToSteve( start + delta * tr.fraction ) };
			}
		}
		// Everything else a bullet would hit: Engineer buildings, doors and setup gates, the
		// payload cart, props. The hit's playerId is then that entity's index, above maxClients.
		// The shooter: a player, or a mob (a skeleton's arrow starts inside its own box).
		CSteveArrowTraceFilter filter( ignorePlayerId > 0 ? UTIL_EntityByIndex( ignorePlayerId ) : NULL );
		trace_t tr;
		UTIL_TraceLine( start, start + delta, MASK_SHOT, &filter, &tr );
		if ( tr.m_pEnt && !tr.DidHitWorld() && tr.fraction < best )
		{
			best = tr.fraction;
			hit = steve::PlayerTraceHit{ tr.m_pEnt->entindex(), SourceToSteve( tr.endpos ) };
		}
		return hit;
	}

	virtual void onExplosion( const steve::SteveWorld &world, const steve::Explosion &e ) OVERRIDE
	{
		const Vector center = SteveToSource( e.center );
		CBaseEntity *pAttacker = e.owner.playerId > 0 ? UTIL_PlayerByIndex( e.owner.playerId ) : NULL;
		if ( !pAttacker )
			pAttacker = m_pGrid;
		// What blew up is the inflictor, so the kill feed names it (a creeper); otherwise the grid (TNT).
		CBaseEntity *pInflictor = e.sourceId > 0 ? UTIL_EntityByIndex( e.sourceId ) : NULL;
		if ( !pInflictor )
			pInflictor = m_pGrid;
		// TNT's scale, unless the blast brings its own (a creeper's hits like a mob).
		const float flDamageScale = e.damageScale > 0.0f ? e.damageScale : steve_tnt_damage_scale.GetFloat();
		for ( int i = 1; i <= gpGlobals->maxClients; ++i )
		{
			CTFPlayer *pPlayer = ToTFPlayer( UTIL_PlayerByIndex( i ) );
			if ( !pPlayer || !pPlayer->IsAlive() )
				continue;
			// Teammates are protected from a player's explosion (the owner still gets thrown).
			if ( pAttacker != m_pGrid && pPlayer != pAttacker && pPlayer->GetTeamNumber() == pAttacker->GetTeamNumber() )
				continue;
			Vector pMins, pMaxs;
			PlayerBox( pPlayer, pMins, pMaxs );
			const double eye = ( pPlayer->EyePosition().z - pPlayer->GetAbsOrigin().z ) / STEVE_BLOCK_HU;
			const steve::ExplosionImpact impact = world.explosionImpactOn( e, SourceBoxToSteve( pMins, pMaxs ), eye );
			if ( !impact.affected )
				continue;
			const Vector push = SteveVecToSource( impact.knockback ) * ( STEVE_BLOCK_HU / STEVE_TICK_INTERVAL ) * steve_tnt_knockback_scale.GetFloat();
			CTakeDamageInfo info( pInflictor, pAttacker, impact.damage * flDamageScale, DMG_BLAST );
			info.SetDamagePosition( center );
			info.SetReportedPosition( center );
			info.SetDamageForce( push * 10.0f );
			pPlayer->TakeDamage( info );
			pPlayer->ApplyAbsVelocityImpulse( push );
		}
		// Steve's mobs: the same exposure and damage, against their own box and eye height. Mobs on the
		// attacker's team are spared like his teammates. (No knockback: NextBots steer their own velocity.)
		CUtlVector< CBaseCombatCharacter * > mobs;
		SteveServer_CollectMobs( &mobs );
		FOR_EACH_VEC( mobs, i )
		{
			CBaseCombatCharacter *pMob = mobs[i];
			if ( pAttacker != m_pGrid && pMob->GetTeamNumber() == pAttacker->GetTeamNumber() )
				continue;
			const Vector vMins = pMob->GetAbsOrigin() + pMob->WorldAlignMins(), vMaxs = pMob->GetAbsOrigin() + pMob->WorldAlignMaxs();
			const double eye = ( pMob->EyePosition().z - pMob->GetAbsOrigin().z ) / STEVE_BLOCK_HU;
			const steve::ExplosionImpact impact = world.explosionImpactOn( e, SourceBoxToSteve( vMins, vMaxs ), eye );
			if ( !impact.affected )
				continue;
			CTakeDamageInfo info( pInflictor, pAttacker, impact.damage * flDamageScale, DMG_BLAST );
			info.SetDamagePosition( center );
			info.SetReportedPosition( center );
			pMob->TakeDamage( info );
		}
		Steve_SendExplosion( center, e.radius );
	}

	virtual void onEvent( const steve::WorldEvent &e ) OVERRIDE
	{
		const Vector pos = SteveToSource( e.position );
		switch ( e.type )
		{
		case steve::WorldEventType::TntPrimed: PlaySteveSound( "Steve.entity.tnt.primed", pos, PITCH_NORM, false, e.block == s_MinedCell ? s_pMiner : NULL ); break;
		case steve::WorldEventType::Explosion: PlaySteveSound( "Steve.entity.generic.explode", pos ); break;
		case steve::WorldEventType::BlockDestroyed:
			PlaySteveSound( BreakSound( e.state ), pos, PITCH_NORM, false, e.block == s_MinedCell ? s_pMiner : NULL );
			break;
		default: break;
		}
	}

	// --- PlacementWorld ---
	virtual bool isPlayerInside( const steve::AABB &box ) const OVERRIDE
	{
		return Steve_PlayerInBox( box );
	}

	virtual bool isNoBuildZone( const steve::BlockPos &cell ) const OVERRIDE
	{
		const Vector c = SteveCellCenter( cell );
		if ( steve_ignore_nobuild.GetBool() )
			return false;	// cheat convar, for testing in spawn rooms
		if ( SteveSetupLocked( m_pPlacer ) )
			return true;
		// Any active no-build zone, and any respawn room of either team
		// (a NULL target makes PointInRespawnRoom ignore the team).
		return PointInNoBuildForSteve( c, m_pPlacer ? m_pPlacer->GetTeamNumber() : TEAM_UNASSIGNED ) ||
			   PointInRespawnRoom( NULL, c, false );
	}

	virtual bool intersectsWorldGeometry( const steve::AABB &box ) const OVERRIDE
	{
		return Steve_IntersectsWorldGeometry( box );
	}

	virtual bool canAfford( steve::BlockState state ) const OVERRIDE
	{
		return m_pPlacer && m_pPlacer->GetAmmoCount( TF_AMMO_METAL ) >= Steve_CostOf( state );
	}
};

//-----------------------------------------------------------------------------
// Grid entity, server side
//-----------------------------------------------------------------------------
steve::BlockGrid &CSteveGrid::Grid()
{
	return m_pWorld->grid();
}

void CSteveGrid::InitServerWorld()
{
	if ( m_pWorld )
		return;
	m_pHooks = new CSteveServerHooks( this );
	m_pWorld = new steve::SteveWorld( *m_pHooks, (int64_t)RandomInt( 0, 0x7FFFFFFF ) );
	m_takedamage = DAMAGE_YES;
	m_flLastThink = gpGlobals->curtime;
	SetThink( &CSteveGrid::GridThink );
	SetNextThink( gpGlobals->curtime + 0.1f );
	memset( s_iRideCart, 0, sizeof( s_iRideCart ) );
	s_CartTickPos.clear();
	s_TntTickPos.clear();
}

int CSteveGrid::UpdateTransmitState()
{
	return SetTransmitState( FL_EDICT_ALWAYS );
}

void CSteveGrid::UpdateOnRemove()
{
	for ( int i = 0; i < m_MirrorTnt.Count(); ++i )
		if ( m_MirrorTnt[i] ) UTIL_Remove( m_MirrorTnt[i] );
	for ( int i = 0; i < m_MirrorCarts.Count(); ++i )
		if ( m_MirrorCarts[i] ) UTIL_Remove( m_MirrorCarts[i] );
	for ( int i = 1; i <= gpGlobals->maxClients; ++i )
	{
		CBasePlayer *pPlayer = UTIL_PlayerByIndex( i );
		if ( pPlayer && s_iRideCart[i] )
			pPlayer->SetMoveType( MOVETYPE_WALK );
		s_iRideCart[i] = 0;
	}
	for ( int i = 0; i <= MAX_PLAYERS; ++i )
		s_SyncQueue[i].clear();
	delete m_pWorld;
	m_pWorld = NULL;
	delete m_pHooks;
	m_pHooks = NULL;
	BaseClass::UpdateOnRemove();
}

static void SteveSend( IRecipientFilter &filter, const std::vector< uint8_t > &bytes )
{
	size_t off = 0;
	do
	{
		const size_t n = MIN( bytes.size() - off, (size_t)STEVE_USERMSG_CHUNK );
		UserMessageBegin( filter, STEVE_USERMSG );
			WRITE_BYTE( off + n == bytes.size() ? 1 : 0 );
			WRITE_BYTE( (int)n );
			for ( size_t i = 0; i < n; ++i )
				WRITE_BYTE( bytes[ off + i ] );
		MessageEnd();
		off += n;
	} while ( off < bytes.size() );
}

void Steve_SendHit( CBaseEntity *pVictim, bool bCrit )
{
	CReliableBroadcastRecipientFilter filter;
	UserMessageBegin( filter, "SteveHit" );
		WRITE_SHORT( pVictim->entindex() );
		WRITE_BYTE( bCrit );
	MessageEnd();
}

void Steve_SendExplosion( const Vector &center, float flRadius, bool bGust, CBasePlayer *pExclude )
{
	CReliableBroadcastRecipientFilter filter;
	if ( pExclude )
		filter.RemoveRecipient( pExclude );	// his client has made it itself (a shot he predicted)
	UserMessageBegin( filter, "SteveExplosion" );
		WRITE_FLOAT( center.x );
		WRITE_FLOAT( center.y );
		WRITE_FLOAT( center.z );
		WRITE_BYTE( ( bGust ? 2 : 0 ) + ( flRadius >= 2.0f ) );	// +2: gust emitters instead of the explosion; ServerExplosion.isSmall picks small or large
	MessageEnd();
}

// Damage dealt to blocks, as the percentage of their health (0 clears the cracks).
static void SteveSendDamage( IRecipientFilter &filter, const std::vector< std::pair< steve::BlockPos, float > > &damage )
{
	const size_t kPerMessage = 15;
	for ( size_t off = 0; off < damage.size(); off += kPerMessage )
	{
		const size_t n = MIN( damage.size() - off, kPerMessage );
		UserMessageBegin( filter, "SteveDamage" );
			WRITE_BYTE( (int)n );
			for ( size_t i = 0; i < n; ++i )
			{
				const std::pair< steve::BlockPos, float > &d = damage[ off + i ];
				WRITE_LONG( d.first.x );
				WRITE_LONG( d.first.y );
				WRITE_LONG( d.first.z );
				WRITE_BYTE( clamp( (int)ceilf( d.second * 100.0f ), d.second > 0.0f ? 1 : 0, 100 ) );
			}
		MessageEnd();
	}
}

// One section per joining player every 50 ms: a whole grid at once would overflow the reliable stream.
static void SteveSyncPump( const steve::BlockGrid &grid )
{
	if ( gpGlobals->curtime < s_flNextSyncSend )
		return;
	s_flNextSyncSend = gpGlobals->curtime + 0.05f;
	for ( int i = 1; i <= gpGlobals->maxClients; ++i )
	{
		std::vector< steve::BlockPos > &queue = s_SyncQueue[i];
		if ( queue.empty() )
			continue;
		CBasePlayer *pPlayer = UTIL_PlayerByIndex( i );
		if ( !pPlayer || !pPlayer->IsConnected() )
		{
			queue.clear();
			continue;
		}
		const std::vector< uint8_t > bytes = steve::net::encodeSection( grid, queue.back() );
		queue.pop_back();
		if ( bytes.empty() )	// emptied since it was queued
			continue;
		CSingleUserRecipientFilter filter( pPlayer );
		filter.MakeReliable();
		SteveSend( filter, bytes );
	}
}

// The no-build zones and respawn rooms that are active now, sent to every Crafter's client when they change, and to a
// joining one with the blocks (the "SteveNoBuild" message, c_steve_grid.cpp).
static CUtlVector< SteveZone_t > s_SentZones;
static float s_flNextZoneCheck;

static void SteveSendZones( IRecipientFilter &filter )
{
	const int kPerMessage = 8;
	for ( int off = 0; off == 0 || off < s_SentZones.Count(); off += kPerMessage )
	{
		const int n = MIN( s_SentZones.Count() - off, kPerMessage );
		UserMessageBegin( filter, "SteveNoBuild" );
			WRITE_BYTE( off == 0 );	// the first message starts a new list
			WRITE_BYTE( MAX( n, 0 ) );
			for ( int i = 0; i < n; ++i )
			{
				const SteveZone_t &z = s_SentZones[off + i];
				WRITE_FLOAT( z.mins.x );
				WRITE_FLOAT( z.mins.y );
				WRITE_FLOAT( z.mins.z );
				WRITE_FLOAT( z.maxs.x );
				WRITE_FLOAT( z.maxs.y );
				WRITE_FLOAT( z.maxs.z );
				WRITE_BYTE( z.iTeam );
				WRITE_BYTE( z.bRespawn );
			}
		MessageEnd();
	}
}

static void SteveCheckZones()
{
	if ( gpGlobals->curtime < s_flNextZoneCheck )
		return;
	s_flNextZoneCheck = gpGlobals->curtime + 0.5f;
	CUtlVector< SteveZone_t > zones;
	Steve_CollectNoBuildZones( zones );
	bool bSame = zones.Count() == s_SentZones.Count();
	for ( int i = 0; i < zones.Count() && bSame; ++i )
		bSame = zones[i] == s_SentZones[i];
	if ( bSame )
		return;
	s_SentZones = zones;
	CReliableBroadcastRecipientFilter filter;
	SteveSendZones( filter );
}

void CSteveGrid::SendFullSync( CBasePlayer *pPlayer )
{
	{
		Steve_CollectNoBuildZones( s_SentZones );
		CSingleUserRecipientFilter filter( pPlayer );
		filter.MakeReliable();
		SteveSendZones( filter );
	}
	CSingleUserRecipientFilter filter( pPlayer );
	filter.MakeReliable();
	SteveSend( filter, steve::net::encodeClear() );
	s_SyncQueue[ pPlayer->entindex() ] = Grid().nonEmptySections();	// SteveSyncPump drips them out
	SteveSendDamage( filter, m_pWorld->damagedBlocks() );
	const std::vector< steve::FireChange > fires = m_pWorld->allFires();
	if ( !fires.empty() )
		SteveSend( filter, steve::net::encodeFireChanges( fires ) );
}

void CSteveGrid::Flush()
{
	SteveCheckZones();
	CReliableBroadcastRecipientFilter filter;
	const std::vector< steve::BlockChange > changes = Grid().takeChanges();
	if ( !changes.empty() )
	{
		const std::vector< std::vector< uint8_t > > messages = steve::net::encodeBlockChanges( changes );
		for ( size_t i = 0; i < messages.size(); ++i )
			SteveSend( filter, messages[i] );
	}
	const std::vector< std::pair< steve::BlockPos, float > > damage = m_pWorld->takeDamageChanges();
	if ( !damage.empty() )
		SteveSendDamage( filter, damage );
	const std::vector< steve::FireChange > fires = m_pWorld->takeFireChanges();
	if ( !fires.empty() )
		SteveSend( filter, steve::net::encodeFireChanges( fires ) );

	const std::vector< steve::BlockPos > dirty = Grid().takeDirtySections();
	if ( !dirty.empty() )
		RebuildSections( dirty.data(), (int)dirty.size() );
}

void CSteveGrid::GridThink()
{
	const float now = gpGlobals->curtime;
	const float dt = clamp( now - m_flLastThink, 0.0f, 0.25f );
	m_flLastThink = now;

	m_pWorld->healthConfig().enemyDamageIgnitesTnt = steve_enemy_ignites_tnt.GetBool();
	UpdatePlayers();

	m_flTickAccumulator += dt;
	while ( m_flTickAccumulator >= STEVE_TICK_INTERVAL )
	{
		m_flTickAccumulator -= STEVE_TICK_INTERVAL;
		std::vector< std::unique_ptr< steve::Minecart > > &carts = m_pWorld->minecarts();
		for ( size_t i = 0; i < carts.size(); ++i )
		{
			carts[i]->setSpeedCapOnRail( steve_cart_speed.GetFloat() );
			carts[i]->setRailSpeed( steve_cart_speed.GetFloat() );
		}
		m_pWorld->tick();
		for ( size_t i = 0; i < carts.size(); ++i )
			SteveRecordTickPos( s_CartTickPos, carts[i]->id, carts[i]->pos );
		const std::vector< steve::PrimedTnt > &tntNow = m_pWorld->primedTnt();
		for ( size_t i = 0; i < tntNow.size(); ++i )
			SteveRecordTickPos( s_TntTickPos, tntNow[i].id, tntNow[i].pos );
	}

	UpdateRiders();
	Flush();
	SteveSyncPump( Grid() );
	SyncMirrorEntities();
	SetNextThink( now + gpGlobals->interval_per_tick );
}

void CSteveGrid::SyncMirrorEntities()
{
	// Primed TNT
	const std::vector< steve::PrimedTnt > &tnt = m_pWorld->primedTnt();
	for ( int i = m_MirrorTnt.Count() - 1; i >= 0; --i )
	{
		CSteveTntEntity *pEnt = static_cast< CSteveTntEntity * >( m_MirrorTnt[i].Get() );
		bool bAlive = false;
		for ( size_t t = 0; pEnt && t < tnt.size(); ++t )
			bAlive |= tnt[t].id == pEnt->m_iWorldId && !tnt[t].removed;
		if ( !bAlive )
		{
			if ( pEnt )
				UTIL_Remove( pEnt );
			m_MirrorTnt.FastRemove( i );
		}
	}
	for ( size_t t = 0; t < tnt.size(); ++t )
	{
		if ( tnt[t].removed )
			continue;
		CSteveTntEntity *pEnt = NULL;
		for ( int i = 0; i < m_MirrorTnt.Count() && !pEnt; ++i )
		{
			CSteveTntEntity *p = static_cast< CSteveTntEntity * >( m_MirrorTnt[i].Get() );
			if ( p && p->m_iWorldId == tnt[t].id )
				pEnt = p;
		}
		if ( !pEnt )
		{
			pEnt = static_cast< CSteveTntEntity * >( CreateEntityByName( "steve_tnt" ) );
			if ( !pEnt )
				continue;
			pEnt->m_iWorldId = tnt[t].id;
			DispatchSpawn( pEnt );
			m_MirrorTnt.AddToTail( pEnt );
		}
		const float f = clamp( m_flTickAccumulator / STEVE_TICK_INTERVAL, 0.0f, 1.0f );
		pEnt->SetAbsOrigin( SteveToSource( SteveSmoothPos( s_TntTickPos, tnt[t].id, tnt[t].pos, f ) ) );
		pEnt->SetSimulationTime( gpGlobals->curtime );
		pEnt->m_iFuse = MAX( tnt[t].fuse, 0 );
		const int iTntTeam = tnt[t].visualTeam > 0 ? tnt[t].visualTeam : tnt[t].owner.team;
		if ( iTntTeam > 0 && pEnt->GetTeamNumber() != iTntTeam )
			pEnt->ChangeTeam( iTntTeam );	// BLU's primed TNT is drawn blue
	}

	// Minecarts
	std::vector< std::unique_ptr< steve::Minecart > > &carts = m_pWorld->minecarts();
	for ( int i = m_MirrorCarts.Count() - 1; i >= 0; --i )
	{
		CSteveCartEntity *pEnt = static_cast< CSteveCartEntity * >( m_MirrorCarts[i].Get() );
		if ( !pEnt || !m_pWorld->minecartById( pEnt->m_iWorldId ) )
		{
			if ( pEnt )
				UTIL_Remove( pEnt );
			m_MirrorCarts.FastRemove( i );
		}
	}
	for ( size_t c = 0; c < carts.size(); ++c )
	{
		CSteveCartEntity *pEnt = NULL;
		for ( int i = 0; i < m_MirrorCarts.Count() && !pEnt; ++i )
		{
			CSteveCartEntity *p = static_cast< CSteveCartEntity * >( m_MirrorCarts[i].Get() );
			if ( p && p->m_iWorldId == carts[c]->id )
				pEnt = p;
		}
		if ( !pEnt )
		{
			pEnt = static_cast< CSteveCartEntity * >( CreateEntityByName( "steve_minecart" ) );
			if ( !pEnt )
				continue;
			pEnt->m_iWorldId = carts[c]->id;
			DispatchSpawn( pEnt );
			m_MirrorCarts.AddToTail( pEnt );
		}
		const float f = clamp( m_flTickAccumulator / STEVE_TICK_INTERVAL, 0.0f, 1.0f );
		pEnt->SetAbsOrigin( SteveToSource( SteveSmoothPos( s_CartTickPos, carts[c]->id, carts[c]->pos, f ) ) );
		pEnt->SetSimulationTime( gpGlobals->curtime );
		pEnt->m_flCartYaw = carts[c]->yRot;
		// The exact sim state, for the rider's client to replay from (it can't be derived from the smoothed origin).
		pEnt->m_vecCartPos = Vector( (float)carts[c]->pos.x, (float)carts[c]->pos.y, (float)carts[c]->pos.z );
		pEnt->m_vecCartDelta = Vector( (float)carts[c]->delta.x, (float)carts[c]->delta.y, (float)carts[c]->delta.z );
		pEnt->m_bCartFlipped = carts[c]->flipped();
		pEnt->m_flCartTickTime = gpGlobals->curtime - m_flTickAccumulator;	// when the last sim tick ran
		CBasePlayer *pRider = NULL;
		for ( int p = 1; p <= gpGlobals->maxClients && !pRider; ++p )
			if ( s_iRideCart[p] == carts[c]->id )
				pRider = UTIL_PlayerByIndex( p );
		pEnt->m_hRider = pRider;
	}
}

//-----------------------------------------------------------------------------
// Per-player effects: standing in fire, flamethrowers lighting wool and TNT,
// airblast putting fires out.
//-----------------------------------------------------------------------------
void Steve_AirblastBlocks( const Vector &vecOrigin, const Vector &vecDir, int iPlayer, int iTeam )
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if ( !pGrid )
		return;
	steve::SteveWorld &world = pGrid->World();
	const steve::Vec3d center = SourceToSteve( vecOrigin + vecDir * 2.0f * STEVE_BLOCK_HU );
	if ( world.extinguishInRadius( center, 2.5 ) > 0 )
		PlaySteveSound( "Steve.block.fire.extinguish", SteveToSource( center ) );
	// Primed TNT in the blast is knocked ahead and becomes the Pyro's.
	world.airblastTnt( center, 3.0, SourceToSteve( vecOrigin + vecDir ) - SourceToSteve( vecOrigin ), steve::BlockOwner{ iPlayer, iTeam } );
}

void CSteveGrid::UpdatePlayers()
{
	for ( int i = 1; i <= gpGlobals->maxClients; ++i )
	{
		CTFPlayer *pPlayer = ToTFPlayer( UTIL_PlayerByIndex( i ) );
		if ( !pPlayer || !pPlayer->IsAlive() )
			continue;

		// Standing in fire sets you alight, for less time than a Pyro would.
		Vector mins, maxs;
		PlayerBox( pPlayer, mins, maxs );
		const steve::AABB box = SourceBoxToSteve( mins, maxs );
		bool bInFire = false, bInEnemyTeamFire = false;
		int iFirePlayer = -1;
		for ( int x = (int)floor( box.minX ); x <= (int)floor( box.maxX ); ++x )
			for ( int y = (int)floor( box.minY ); y <= (int)floor( box.maxY ); ++y )
				for ( int z = (int)floor( box.minZ ); z <= (int)floor( box.maxZ ); ++z )
				{
					const steve::BlockPos cell{ x, y, z };
					if ( !m_pWorld->hasFire( cell ) )
						continue;
					const steve::BlockOwner fireOwner = m_pWorld->fireOwner( cell );
					if ( fireOwner.team < 0 )
						bInFire = true;
					else if ( fireOwner.team != pPlayer->GetTeamNumber() && !bInEnemyTeamFire )
					{
						bInEnemyTeamFire = true;
						iFirePlayer = fireOwner.playerId;
					}
				}
		if ( bInFire && !pPlayer->m_Shared.InCond( TF_COND_BURNING ) )
			pPlayer->m_Shared.Burn( NULL, NULL, steve_fire_burn_time.GetFloat() );
		// Flint and steel's team fire: the Pyro's afterburn (CTFFlameThrower: 3 s to start, 0.4 s per hit
		// after; Burn caps the total), credited to whoever lit it. Teammates walk through it.
		if ( bInEnemyTeamFire && gpGlobals->curtime >= s_flNextTeamFireBurn[i] )
		{
			s_flNextTeamFireBurn[i] = gpGlobals->curtime + 0.1f;
			CTFPlayer *pIgniter = ToTFPlayer( UTIL_PlayerByIndex( iFirePlayer ) );
			if ( pIgniter && pIgniter->GetTeamNumber() == pPlayer->GetTeamNumber() )
				pIgniter = NULL;	// switched sides since
			pPlayer->m_Shared.Burn( pIgniter, NULL, pPlayer->m_Shared.InCond( TF_COND_BURNING ) ? 0.4f : 3.0f );
		}

		CTFWeaponBase *pWeapon = pPlayer->GetActiveTFWeapon();
		if ( !pWeapon || pWeapon->GetWeaponID() != TF_WEAPON_FLAMETHROWER )
			continue;
		CTFFlameThrower *pFlamer = static_cast< CTFFlameThrower * >( pWeapon );
		Vector vecForward;
		AngleVectors( pPlayer->EyeAngles(), &vecForward );
		const Vector eye = pPlayer->EyePosition();

		// Flames: enemy Pyros light Steve's wool and TNT where they aim.
		if ( pFlamer->IsFiring() && gpGlobals->curtime >= s_flNextFlameIgnite[i] )
		{
			s_flNextFlameIgnite[i] = gpGlobals->curtime + 0.25f;
			const steve::BlockHitResult hit = TraceBlocks( eye, eye + vecForward * steve_flame_range.GetFloat() * STEVE_BLOCK_HU );
			if ( !hit.miss && m_pWorld->getBlockState( hit.blockPos ).isFlammable() &&
				 m_pWorld->ownerOf( hit.blockPos ).team != pPlayer->GetTeamNumber() )
			{
				m_pWorld->igniteFace( hit.blockPos, hit.direction );
			}
		}

		// Airblast: the weapon's next secondary attack time jumps forward.
		const float flNext = pFlamer->m_flNextSecondaryAttack;
		if ( flNext > s_flLastAirblastTime[i] + 0.05f && flNext > gpGlobals->curtime )
		{
			Steve_AirblastBlocks( eye, vecForward, i, pPlayer->GetTeamNumber() );
		}
		s_flLastAirblastTime[i] = flNext;
	}
}

//-----------------------------------------------------------------------------
// Minecart riders: the rider steers a stopped cart and rides along with it;
// they keep their weapons (the design doc: riders can still fire).
//-----------------------------------------------------------------------------
// Does the player's hull fit at this spot, clear of the map and of Steve's blocks?
bool SteveHullFits( CBasePlayer *pPlayer, const Vector &pos )
{
	trace_t tr;
	UTIL_TraceHull( pos, pos, pPlayer->CollisionProp()->OBBMins(), pPlayer->CollisionProp()->OBBMaxs(), MASK_PLAYERSOLID, pPlayer,
					COLLISION_GROUP_PLAYER_MOVEMENT, &tr );
	return !tr.startsolid && !tr.allsolid && tr.fraction >= 1.0f;
}

static Vector s_vecRideSafe[ MAX_PLAYERS + 1 ];	// the last spot a rider's hull was known to fit

// Where a player who leaves a minecart can stand without being inside the roof, a block or a wall:
// the nearest spot to the cart (low and close first) that their hull fits in. Under a low roof there may be
// none close by; then the last clear spot of the ride (the place they got in) is used.
static Vector SteveDismountSpot( CBasePlayer *pPlayer, const Vector &vecCart )
{
	static const float s_Heights[] = { 4.0f, 16.0f, 32.0f, 48.0f, 72.0f };
	static const float s_Radii[] = { 0.0f, 24.0f, 48.0f, 72.0f };
	for ( int h = 0; h < ARRAYSIZE( s_Heights ); ++h )
	{
		for ( int r = 0; r < ARRAYSIZE( s_Radii ); ++r )
		{
			const int nAngles = s_Radii[r] > 0.0f ? 12 : 1;
			for ( int a = 0; a < nAngles; ++a )
			{
				const float ang = DEG2RAD( a * 360.0f / nAngles );
				const Vector pos = vecCart + Vector( cosf( ang ) * s_Radii[r], sinf( ang ) * s_Radii[r], s_Heights[h] );
				if ( SteveHullFits( pPlayer, pos ) )
					return pos;
			}
		}
	}
	const Vector &safe = s_vecRideSafe[ pPlayer->entindex() ];
	if ( safe != vec3_origin )
		return safe;
	return vecCart + Vector( 0, 0, 48.0f );
}

void CSteveGrid::UpdateRiders()
{
	for ( int i = 1; i <= gpGlobals->maxClients; ++i )
	{
		if ( !s_iRideCart[i] )
			continue;
		CTFPlayer *pPlayer = ToTFPlayer( UTIL_PlayerByIndex( i ) );
		steve::Minecart *pCart = m_pWorld->minecartById( s_iRideCart[i] );
		if ( !pPlayer || !pPlayer->IsAlive() || !pCart || ( pPlayer->m_nButtons & IN_JUMP ) )
		{
			// The cart vanishes the moment its rider gets out.
			if ( pCart )
				pCart->removed = true;
			if ( pPlayer )
			{
				pPlayer->SetMoveType( MOVETYPE_WALK );
				if ( pCart )
					pPlayer->SetAbsOrigin( SteveDismountSpot( pPlayer, SteveToSource( pCart->pos ) ) );
				else if ( pPlayer->IsAlive() )	// the cart left the rails and despawned; the rider was where it last was
					pPlayer->SetAbsOrigin( SteveDismountSpot( pPlayer, pPlayer->GetAbsOrigin() ) );
				pPlayer->SetAbsVelocity( vec3_origin );
			}
			s_iRideCart[i] = 0;
			continue;
		}
		pCart->hasRider = true;

		if ( SteveHullFits( pPlayer, SteveToSource( pCart->pos ) ) )
			s_vecRideSafe[i] = SteveToSource( pCart->pos );
		pPlayer->SetMoveType( MOVETYPE_NONE );
		pPlayer->SetAbsOrigin( SteveToSource( SteveSmoothPos( s_CartTickPos, pCart->id, pCart->pos, clamp( m_flTickAccumulator / STEVE_TICK_INTERVAL, 0.0f, 1.0f ) ) ) );
		pPlayer->SetAbsVelocity( SteveVecToSource( pCart->delta ) * ( STEVE_BLOCK_HU / STEVE_TICK_INTERVAL ) );
	}
}

//-----------------------------------------------------------------------------
// Damage: bullets and melee hit one block; explosions hit a radius.
//-----------------------------------------------------------------------------
void CSteveGrid::TraceAttack( const CTakeDamageInfo &info, const Vector &vecDir, trace_t *ptr, CDmgAccumulator *pAccumulator )
{
	if ( !ptr || !m_pWorld )
		return;
	// The cell just inside the surface that was hit.
	const steve::BlockPos cell = steve::BlockPos::containing( SourceToSteve( ptr->endpos - ptr->plane.normal * 1.0f ) );
	const int team = info.GetAttacker() ? info.GetAttacker()->GetTeamNumber() : TEAM_UNASSIGNED;
	m_pWorld->damageBlock( cell, info.GetDamage() * steve_block_damage_scale.GetFloat(), team );
}

int CSteveGrid::OnTakeDamage( const CTakeDamageInfo &info )
{
	// Blasts arrive through OnRadiusDamage with their real radius; bullets
	// and melee through TraceAttack. Anything else (arrows, flares) hits
	// the block at the damage position.
	if ( !m_pWorld || ( info.GetDamageType() & DMG_BLAST ) )
		return 0;
	Vector vecForce = info.GetDamageForce();
	vecForce.NormalizeInPlace();
	const steve::BlockPos cell = steve::BlockPos::containing( SourceToSteve( info.GetDamagePosition() + vecForce * 2.0f ) );
	const int team = info.GetAttacker() ? info.GetAttacker()->GetTeamNumber() : TEAM_UNASSIGNED;
	m_pWorld->damageBlock( cell, info.GetDamage() * steve_block_damage_scale.GetFloat(), team );
	return 0;
}

void CSteveGrid::OnRadiusDamage( const CTakeDamageInfo &info, const Vector &vecSrc, float flRadius )
{
	if ( !m_pWorld || flRadius <= 0 )
		return;
	const steve::Vec3d c = SourceToSteve( vecSrc );
	const double r = flRadius / STEVE_BLOCK_HU;
	const int team = info.GetAttacker() ? info.GetAttacker()->GetTeamNumber() : TEAM_UNASSIGNED;
	for ( int x = (int)floor( c.x - r ); x <= (int)floor( c.x + r ); ++x )
		for ( int y = (int)floor( c.y - r ); y <= (int)floor( c.y + r ); ++y )
			for ( int z = (int)floor( c.z - r ); z <= (int)floor( c.z + r ); ++z )
			{
				const steve::BlockPos p{ x, y, z };
				if ( m_pWorld->getBlockState( p ).isAir() )
					continue;
				const double d = std::sqrt( p.center().distanceToSqr( c ) );
				if ( d > r )
					continue;
				// Any TF2 explosion reaching TNT sets it off, whoever's it is and however healthy it is.
				if ( m_pWorld->blastTnt( p, team ) )
					continue;
				// Linear falloff to half damage at the edge, like TF splash.
				const float dmg = info.GetDamage() * (float)( 1.0 - 0.5 * d / r ) * steve_block_damage_scale.GetFloat();
				m_pWorld->damageBlock( p, dmg, team );
			}
}

// A flame reached the grid: hurt the block at its tip (or under it).
void SteveGrid_FlameDamage( const Vector &vecPos, const Vector &vecVel, const CTakeDamageInfo &info )
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if ( !pGrid )
		return;
	Vector dir = vecVel;
	if ( dir.NormalizeInPlace() <= 0.0f )
		dir = vec3_origin;
	const Vector probes[2] = { vecPos + dir * 12.0f, vecPos };
	for ( int i = 0; i < 2; ++i )
	{
		const steve::BlockPos cell = steve::BlockPos::containing( SourceToSteve( probes[i] ) );
		if ( pGrid->World().getBlockState( cell ).isAir() )
			continue;
		const int team = info.GetAttacker() ? info.GetAttacker()->GetTeamNumber() : TEAM_UNASSIGNED;
		pGrid->World().damageBlock( cell, info.GetDamage() * steve_block_damage_scale.GetFloat(), team );
		return;
	}
}

void SteveGrid_OnRadiusDamage( const CTakeDamageInfo &info, const Vector &vecSrc, float flRadius )
{
	if ( CSteveGrid::Get() )
		CSteveGrid::Get()->OnRadiusDamage( info, vecSrc, flRadius );
}

//-----------------------------------------------------------------------------
// Commands
//-----------------------------------------------------------------------------
static CTFPlayer *SteveCommandPlayer()
{
	CTFPlayer *pPlayer = ToTFPlayer( UTIL_GetCommandClient() );
	if ( !pPlayer || !pPlayer->IsAlive() || !CSteveGrid::Get() || !steve_enabled.GetBool() )
		return NULL;
	const int iClass = steve_allowed_class.GetInt();
	if ( iClass > 0 && !pPlayer->IsPlayerClass( iClass ) )
		return NULL;
	return pPlayer;
}

// Used by the console command and by Steve's right click (steve_weapons_server.cpp).
bool SteveServer_Place( CTFPlayer *pPlayer, const char *pszType )
{
	if ( !pPlayer || !pPlayer->IsAlive() || !CSteveGrid::Get() || !steve_enabled.GetBool() )
		return false;
	steve::BlockType type;
	steve::RailSlope slope = steve::RailSlope::Flat;
	// "block" is the one picked in the loadout screen's building slot; a client can't ask for any other.
	if ( !Q_stricmp( pszType, "block" ) ) type = (steve::BlockType)SteveSlotBlock( pPlayer );
	else if ( !Q_stricmp( pszType, "tnt" ) ) type = steve::BlockType::Tnt;
	else if ( !Q_stricmp( pszType, "rail" ) ) type = steve::BlockType::Rail;
	else if ( !Q_stricmp( pszType, "ladder" ) ) type = steve::BlockType::Ladder;
	else if ( !Q_stricmp( pszType, "rail_up" ) ) { type = steve::BlockType::Rail; slope = steve::RailSlope::Up; }
	else if ( !Q_stricmp( pszType, "rail_down" ) ) { type = steve::BlockType::Rail; slope = steve::RailSlope::Down; }
	else return false;

	CSteveGrid *pGrid = CSteveGrid::Get();
	const steve::BlockState state = steve::stateForPlacement( type, SteveTeamColor( pPlayer->GetTeamNumber() ) );
	const steve::BlockOwner owner{ pPlayer->entindex(), pPlayer->GetTeamNumber() };
	steve::BlockPos placed;
	steve::PlacementHit hit;
	bool bSilent = false;
	pGrid->Hooks().m_pPlacer = pPlayer;
	steve::BlockState placedState = state;
	steve::PlaceResult result = Steve_FindPlacement( pGrid->Hooks(), pPlayer, state, hit, &placed, &bSilent, slope, &placedState );
	if ( result == steve::PlaceResult::Placed )
		result = pGrid->World().tryPlace( pGrid->Hooks(), hit, placedState, owner, &placed );
	pGrid->Hooks().m_pPlacer = NULL;
	if ( result != steve::PlaceResult::Placed )
	{
		if ( bSilent )
			return false;
		static const char *s_Reasons[] = { "placed", "that cell is occupied", "a player is in the way", "this is a no-build zone",
										   "that rail would be inside the map", "nothing solid to hang it on", "not enough metal" };
		// His client plays the refusal itself when it sees it coming (c_steve_grid.cpp SteveClientPlace), so it leaves him
		// out of it, except for metal, which his client can't be sure of.
		{
			CSingleUserRecipientFilter filter( pPlayer );
			if ( result != steve::PlaceResult::CannotAfford )
				filter.UsePredictionRules();
			CBaseEntity::EmitSound( filter, pPlayer->entindex(), "Player.DenyWeaponSelection" );
		}
		DevMsg( "steve_place %s: %s\n", pszType, s_Reasons[ (int)result ] );
		return false;
	}
	{
		const steve::BlockPos feet = steve::BlockPos::containing( SourceToSteve( pPlayer->GetAbsOrigin() + Vector( 0, 0, 1 ) ) );
		const steve::BlockPos eye = steve::BlockPos::containing( SourceToSteve( pPlayer->EyePosition() ) );
		Msg( "steve_place %s: placed at %d %d %d (feet cell %d %d %d, eye cell %d %d %d)\n", pszType, placed.x, placed.y, placed.z,
			 feet.x, feet.y, feet.z, eye.x, eye.y, eye.z );
	}

	pPlayer->RemoveAmmo( Steve_CostOf( state ), TF_AMMO_METAL );
	PlaySteveSound( SteveBlockPlaceSound( state ), SteveCellCenter( placed ), PITCH_NORM, true );
	return true;
}

// Flint and steel (Steve's right click on hotbar slot 4): light the TNT you aim at, or fire on the aimed face.
// Free to use; the only limit is the click repeat in steve_weapons_server.cpp.
bool SteveServer_Ignite( CTFPlayer *pPlayer )
{
	if ( !pPlayer || !pPlayer->IsAlive() || !CSteveGrid::Get() || !steve_enabled.GetBool() )
		return false;
	// Like placing blocks: the attackers can't build (or burn) anything during setup.
	if ( SteveSetupLocked( pPlayer ) )
		return false;
	steve::PlacementHit hit;
	if ( !Steve_PointedAt( pPlayer, hit ) )
		return false;
	steve::SteveWorld &world = CSteveGrid::Get()->World();
	const steve::BlockOwner owner{ pPlayer->entindex(), pPlayer->GetTeamNumber() };
	bool bLit;
	Vector vecSound;
	if ( hit.layer == steve::PlacementHit::Layer::Grid )
	{
		SteveServer_SetMiner( pPlayer, hit.gridPos );	// his client plays the TNT's priming itself
		bLit = world.igniteTnt( hit.gridPos, owner );
		SteveServer_SetMiner( NULL, hit.gridPos );
		bLit = bLit || world.igniteTeam( hit.gridPos.relative( hit.face ), steve::opposite( hit.face ), owner );
		vecSound = SteveCellCenter( hit.gridPos );
	}
	else
	{
		const steve::BlockPos cell = steve::targetCell( world.grid(), hit );
		bLit = world.igniteTeam( cell, steve::opposite( hit.face ), owner );
		vecSound = SteveCellCenter( cell );
	}
	if ( bLit )
		PlaySteveSound( "Steve.item.flintandsteel.use", vecSound, PITCH_NORM, true );	// his client plays it itself
	return bLit;
}

CON_COMMAND( steve_place, "Place an item where you're looking: steve_place <block|tnt|rail|ladder|rail_up|rail_down>  (block is the one chosen in your loadout)" )
{
	CTFPlayer *pPlayer = SteveCommandPlayer();
	if ( pPlayer && steve_allowed_class.GetInt() == 0 && !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
		return;	// other classes don't get Steve's blocks
	if ( pPlayer && args.ArgC() >= 2 )
		SteveServer_Place( pPlayer, args.Arg( 1 ) );
}

// Right click on a rail, with any held item and from any class: get into the cart waiting on it, or into a new
// one (free). Crouching skips this so Steve can still place on rails.
// Returns true when the click was used (even if the player is already riding).
bool SteveServer_RideRail( CTFPlayer *pPlayer )
{
	if ( !pPlayer || !pPlayer->IsAlive() || !CSteveGrid::Get() || !steve_enabled.GetBool() )
		return false;
	if ( pPlayer->m_nButtons & IN_DUCK )
		return false;
	steve::PlacementHit hit;
	if ( !Steve_PointedAt( pPlayer, hit ) || hit.layer != steve::PlacementHit::Layer::Grid )
		return false;
	CSteveGrid *pGrid = CSteveGrid::Get();
	if ( !pGrid->World().getBlockState( hit.gridPos ).isRail() )
		return false;
	const int idx = pPlayer->entindex();
	if ( s_iRideCart[idx] )
		return true;

	const steve::Vec3d railCenter{ hit.gridPos.x + 0.5, (double)hit.gridPos.y, hit.gridPos.z + 0.5 };
	steve::Minecart *pCart = NULL;
	std::vector< std::unique_ptr< steve::Minecart > > &carts = pGrid->World().minecarts();
	for ( size_t i = 0; i < carts.size() && !pCart; ++i )
	{
		bool bTaken = false;
		for ( int p = 1; p <= gpGlobals->maxClients; ++p )
			bTaken |= s_iRideCart[p] == carts[i]->id;
		if ( !bTaken && carts[i]->pos.distanceToSqr( railCenter ) < 1.5 * 1.5 )
			pCart = carts[i].get();
	}
	if ( !pCart )
	{
		pCart = &pGrid->World().spawnMinecart( railCenter );
		PlaySteveSound( "Steve.block.metal.place", SteveCellCenter( hit.gridPos ) );
	}
	s_vecRideSafe[idx] = pPlayer->GetAbsOrigin();
	s_iRideCart[idx] = pCart->id;
	pCart->hasRider = true;
	// A cart that is only just put down sets off the way the player is looking.
	Vector vecLook;
	AngleVectors( QAngle( 0, pPlayer->EyeAngles().y, 0 ), &vecLook );
	pCart->delta = steve::Vec3d{ vecLook.x * 0.05, 0.0, -vecLook.y * 0.05 };
	return true;
}

// The Steve block the player is aiming at, within reach (for breaking).
bool SteveServer_AimedBlock( CTFPlayer *pPlayer, steve::BlockPos &cell, steve::BlockState &state )
{
	if ( !pPlayer || !pPlayer->IsAlive() || !CSteveGrid::Get() || SteveSetupLocked( pPlayer ) )
		return false;
	steve::PlacementHit hit;
	if ( !Steve_PointedAt( pPlayer, hit ) || hit.layer != steve::PlacementHit::Layer::Grid )
		return false;
	cell = hit.gridPos;
	state = CSteveGrid::Get()->World().getBlockState( cell );
	return !state.isAir();
}

// Breaks a block outright (mining finished). TNT is removed without being set off.
void SteveServer_BreakBlock( CTFPlayer *pPlayer, const steve::BlockPos &cell )
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if ( !pGrid )
		return;
	const steve::BlockState state = pGrid->World().getBlockState( cell );
	if ( state.isAir() )
		return;
	pGrid->World().removeBlock( cell );
	PlaySteveSound( BreakSound( state ), SteveCellCenter( cell ) );
}

CON_COMMAND( steve_cart, "Look at a rail: get into a minecart there." )
{
	SteveServer_RideRail( SteveCommandPlayer() );
}

CON_COMMAND( steve_ride, "Get in or out of the nearest minecart." )
{
	CTFPlayer *pPlayer = SteveCommandPlayer();
	if ( !pPlayer )
		return;
	CSteveGrid *pGrid = CSteveGrid::Get();
	const int idx = pPlayer->entindex();
	if ( s_iRideCart[idx] )
	{
		steve::Minecart *pCart = pGrid->World().minecartById( s_iRideCart[idx] );
		if ( pCart )
			pCart->removed = true;
		s_iRideCart[idx] = 0;
		pPlayer->SetMoveType( MOVETYPE_WALK );
		pPlayer->SetAbsOrigin( SteveDismountSpot( pPlayer, pPlayer->GetAbsOrigin() ) );
		pPlayer->SetAbsVelocity( vec3_origin );
		return;
	}
	const steve::Vec3d me = SourceToSteve( pPlayer->GetAbsOrigin() );
	steve::Minecart *pBest = NULL;
	double best = 2.0 * 2.0;
	std::vector< std::unique_ptr< steve::Minecart > > &carts = pGrid->World().minecarts();
	for ( size_t i = 0; i < carts.size(); ++i )
	{
		bool bTaken = false;
		for ( int p = 1; p <= gpGlobals->maxClients; ++p )
			bTaken |= s_iRideCart[p] == carts[i]->id;
		const double d = carts[i]->pos.distanceToSqr( me );
		if ( !bTaken && d < best )
		{
			best = d;
			pBest = carts[i].get();
		}
	}
	if ( pBest )
	{
		s_vecRideSafe[idx] = pPlayer->GetAbsOrigin();
		s_iRideCart[idx] = pBest->id;
	}
}

CON_COMMAND( steve_request_sync, "Client asks for the full block grid (sent automatically on join)." )
{
	CBasePlayer *pPlayer = UTIL_GetCommandClient();
	if ( !pPlayer || !CSteveGrid::Get() )
		return;
	const int idx = pPlayer->entindex();
	if ( gpGlobals->curtime < s_flNextSyncRequest[idx] )
		return;
	s_flNextSyncRequest[idx] = gpGlobals->curtime + 2.0f;
	CSteveGrid::Get()->SendFullSync( pPlayer );
}

//-----------------------------------------------------------------------------
// Creates the grid on every map (and again after a round restart removes it),
// and loads Steve's soundscript if the assets have been extracted.
//-----------------------------------------------------------------------------
void SteveMob_PrecacheSounds( void );	// steve_mob_server.cpp

static const char *s_SteveSounds[] = {
	"Steve.entity.arrow.hit", "Steve.entity.tnt.primed", "Steve.entity.generic.explode", "Steve.block.fire.extinguish",
	"Steve.block.wool.break", "Steve.block.wool.place", "Steve.block.wood.break", "Steve.block.wood.place",
	"Steve.block.glass.break", "Steve.block.glass.place", "Steve.block.stone.break", "Steve.block.stone.place",
	"Steve.block.metal.break", "Steve.block.metal.place", "Steve.block.ladder.break", "Steve.block.ladder.place", "Steve.entity.player.hurt", "Steve.entity.player.death",
	"Steve.entity.ender_pearl.throw", "Steve.entity.wind_charge.throw", "Steve.entity.wind_charge.wind_burst", "Steve.item.mace.smash_air", "Steve.item.mace.smash_ground", "Steve.item.mace.smash_ground_heavy", "Steve.entity.enderman.teleport", "Steve.entity.ghast.shoot",
	"Steve.item.flintandsteel.use", "Steve.entity.arrow.shoot", "Steve.entity.player.attack.strong",
	"Steve.block.grass.break", "Steve.block.grass.place", "Steve.item.crossbow.shoot", "Steve.item.crossbow.loading_start",
	"Steve.item.crossbow.loading_middle", "Steve.item.crossbow.loading_end",
	"Steve.item.goat_horn.sound.0", "Steve.item.goat_horn.sound.2", "Steve.item.goat_horn.sound.4", "Steve.item.goat_horn.sound.6",
};

class CSteveGridSystem : public CAutoGameSystemPerFrame
{
public:
	CSteveGridSystem() : CAutoGameSystemPerFrame( "CSteveGridSystem" ) {}

	virtual void LevelInitPreEntity() OVERRIDE
	{
		if ( filesystem->FileExists( "scripts/game_sounds_steve.txt", "GAME" ) )
			soundemitterbase->AddSoundOverrides( "scripts/game_sounds_steve.txt", true );
	}

	virtual void LevelInitPostEntity() OVERRIDE
	{
		// gpGlobals->curtime restarts each map; reset the per-player timers.
		memset( s_flNextFlameIgnite, 0, sizeof( s_flNextFlameIgnite ) );
		memset( s_flNextTeamFireBurn, 0, sizeof( s_flNextTeamFireBurn ) );
		memset( s_flLastAirblastTime, 0, sizeof( s_flLastAirblastTime ) );
		memset( s_flNextSyncRequest, 0, sizeof( s_flNextSyncRequest ) );
		s_flNextSyncSend = 0.0f;
		s_SentZones.RemoveAll();
		s_flNextZoneCheck = 0.0f;
		for ( int i = 0; i < ARRAYSIZE( s_SteveSounds ); ++i )
			if ( soundemitterbase->GetSoundIndex( s_SteveSounds[i] ) != -1 )
				CBaseEntity::PrecacheScriptSound( s_SteveSounds[i] );
		SteveMob_PrecacheSounds();
		EnsureGrid();
	}

	virtual void FrameUpdatePostEntityThink() OVERRIDE
	{
		EnsureGrid();
	}

private:
	void EnsureGrid()
	{
		if ( CSteveGrid::Get() || !steve_enabled.GetBool() )
			return;
		CBaseEntity *pGrid = CreateEntityByName( "steve_grid" );
		if ( pGrid )
			DispatchSpawn( pGrid );
	}
};
static CSteveGridSystem s_SteveGridSystem;

CON_COMMAND( steve_status, "Print Steve's server-side grid state." )
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if ( !pGrid )
	{
		Msg( "steve_status: no grid\n" );
		return;
	}
	steve::SteveWorld &world = pGrid->World();
	int blocks = 0;
	const std::vector< steve::BlockPos > sections = world.grid().nonEmptySections();
	for ( size_t i = 0; i < sections.size(); ++i )
		blocks += world.grid().section( sections[i] )->nonEmptyBlockCount();
	Msg( "steve_status: server sections=%d blocks=%d fires=%d primed_tnt=%d carts=%d tick=%lld\n", (int)sections.size(), blocks,
		 (int)world.fireCells().size(), (int)world.primedTnt().size(), (int)world.minecarts().size(), (long long)world.gameTime() );
	for ( size_t i = 0; i < world.minecarts().size(); ++i )
	{
		const steve::Minecart &c = *world.minecarts()[i];
		Msg( "steve_status: cart %d at %.2f %.2f %.2f speed %.3f rider=%d\n", c.id, c.pos.x, c.pos.y, c.pos.z,
			 std::sqrt( c.delta.x * c.delta.x + c.delta.z * c.delta.z ), (int)c.hasRider );
	}
	for ( int i = 1; i <= gpGlobals->maxClients; ++i )
	{
		CTFPlayer *pPlayer = ToTFPlayer( UTIL_PlayerByIndex( i ) );
		if ( pPlayer )
			Msg( "steve_status: player %d team %d class %d alive %d metal %d health %d/%d origin %.0f %.0f %.0f\n", i, pPlayer->GetTeamNumber(),
				 pPlayer->GetPlayerClass()->GetClassIndex(), (int)pPlayer->IsAlive(), pPlayer->GetAmmoCount( TF_AMMO_METAL ),
				 pPlayer->GetHealth(), pPlayer->GetMaxHealth(), pPlayer->GetAbsOrigin().x, pPlayer->GetAbsOrigin().y, pPlayer->GetAbsOrigin().z );
	}
}


//-----------------------------------------------------------------------------
// Cheat commands for testing
//-----------------------------------------------------------------------------
static bool SteveParseBlock( const char *pszType, steve::BlockType &type )
{
	if ( !Q_stricmp( pszType, "wool" ) ) type = steve::BlockType::Wool;
	else if ( !Q_stricmp( pszType, "tnt" ) ) type = steve::BlockType::Tnt;
	else if ( !Q_stricmp( pszType, "rail" ) ) type = steve::BlockType::Rail;
	else if ( !Q_stricmp( pszType, "ladder" ) ) type = steve::BlockType::Ladder;
	else if ( !Q_stricmp( pszType, "ice" ) ) type = steve::BlockType::Ice;
	else if ( !Q_stricmp( pszType, "planks" ) ) type = steve::BlockType::Planks;
	else if ( !Q_stricmp( pszType, "end_stone" ) ) type = steve::BlockType::EndStone;
	else if ( !Q_stricmp( pszType, "obsidian" ) ) type = steve::BlockType::Obsidian;
	else if ( !Q_stricmp( pszType, "air" ) ) type = steve::BlockType::Air;
	else return false;
	return true;
}

// The cell the player's feet are in (a hair above the floor so a floor exactly on a cell boundary counts as above it).
static steve::BlockPos SteveFeetCell( CBasePlayer *pPlayer )
{
	return steve::BlockPos::containing( SourceToSteve( pPlayer->GetAbsOrigin() + Vector( 0, 0, 1 ) ) );
}

CON_COMMAND_F( steve_setblock, "Cheat: steve_setblock <wool|tnt|rail|ladder|ice|planks|end_stone|obsidian|air> <dx> <dy> <dz> [count east]  (offsets in blocks from your feet cell; dy is up)", FCVAR_CHEAT )
{
	CBasePlayer *pPlayer = UTIL_GetCommandClient();
	steve::BlockType type;
	if ( !pPlayer || !CSteveGrid::Get() || args.ArgC() < 5 || !SteveParseBlock( args.Arg( 1 ), type ) )
		return;
	const int count = args.ArgC() > 5 ? MAX( 1, atoi( args.Arg( 5 ) ) ) : 1;
	const steve::BlockPos base = SteveFeetCell( pPlayer );
	for ( int i = 0; i < count; ++i )
	{
		const steve::BlockPos cell{ base.x + atoi( args.Arg( 2 ) ) + i, base.y + atoi( args.Arg( 3 ) ), base.z + atoi( args.Arg( 4 ) ) };
		const steve::BlockState state = type == steve::BlockType::Air ? steve::BlockState::air()
			: steve::stateForPlacement( type, SteveTeamColor( pPlayer->GetTeamNumber() ) );
		CSteveGrid::Get()->World().setBlock( cell, state );
	}
}

CON_COMMAND_F( steve_ignite, "Cheat: light the cell in front of the block you're looking at.", FCVAR_CHEAT )
{
	CTFPlayer *pPlayer = ToTFPlayer( UTIL_GetCommandClient() );
	steve::PlacementHit hit;
	if ( !pPlayer || !CSteveGrid::Get() || !Steve_PointedAt( pPlayer, hit ) )
		return;
	const bool bLit = CSteveGrid::Get()->World().ignite( steve::BlockPos( hit.layer == steve::PlacementHit::Layer::Grid ? hit.gridPos.relative( hit.face ) : steve::BlockPos::containing( hit.location ) ) );
	Msg( "steve_ignite: %s\n", bLit ? "lit" : "could not light" );
}

CON_COMMAND_F( steve_prime, "Cheat: light the TNT block you're looking at.", FCVAR_CHEAT )
{
	CTFPlayer *pPlayer = ToTFPlayer( UTIL_GetCommandClient() );
	steve::PlacementHit hit;
	if ( !pPlayer || !CSteveGrid::Get() || !Steve_PointedAt( pPlayer, hit ) || hit.layer != steve::PlacementHit::Layer::Grid )
		return;
	steve::SteveWorld &world = CSteveGrid::Get()->World();
	if ( !world.getBlockState( hit.gridPos ).is( steve::BlockType::Tnt ) )
		return;
	world.removeBlock( hit.gridPos );
	world.primeTnt( hit.gridPos, steve::BlockOwner{ pPlayer->entindex(), pPlayer->GetTeamNumber() } );
	Msg( "steve_prime: primed TNT at %d %d %d\n", hit.gridPos.x, hit.gridPos.y, hit.gridPos.z );
}

CON_COMMAND_F( steve_tp, "Cheat: steve_tp <dx> <dz>  move horizontally by whole blocks from the middle of your feet cell (dz is south).", FCVAR_CHEAT )
{
	CBasePlayer *pPlayer = UTIL_GetCommandClient();
	if ( !pPlayer || args.ArgC() < 3 )
		return;
	const steve::BlockPos cell = SteveFeetCell( pPlayer );
	Vector target = SteveToSource( cell.x + atoi( args.Arg( 1 ) ) + 0.5f, 0, cell.z + atoi( args.Arg( 2 ) ) + 0.5f );
	target.z = pPlayer->GetAbsOrigin().z;
	pPlayer->SetAbsOrigin( target );
	pPlayer->SetAbsVelocity( vec3_origin );
}

CON_COMMAND_F( steve_spawncart, "Cheat: steve_spawncart <dx> <dy> <dz>  put a minecart on the rail at that offset from your feet cell.", FCVAR_CHEAT )
{
	CBasePlayer *pPlayer = UTIL_GetCommandClient();
	if ( !pPlayer || !CSteveGrid::Get() || args.ArgC() < 4 )
		return;
	const steve::BlockPos base = SteveFeetCell( pPlayer );
	const steve::BlockPos cell{ base.x + atoi( args.Arg( 1 ) ), base.y + atoi( args.Arg( 2 ) ), base.z + atoi( args.Arg( 3 ) ) };
	if ( !CSteveGrid::Get()->World().getBlockState( cell ).isRail() )
	{
		Msg( "steve_spawncart: no rail at %d %d %d\n", cell.x, cell.y, cell.z );
		return;
	}
	CSteveGrid::Get()->World().spawnMinecart( steve::Vec3d{ cell.x + 0.5, (double)cell.y, cell.z + 0.5 } );
}

// Testing: a TNT about to go off at the first of Steve's mobs. "own" makes it yours (your team's mobs
// are spared); otherwise it's the world's and hurts every mob.
CON_COMMAND_F( steve_mob_test_tnt, "steve_mob_test_tnt [own]: prime a 1-tick TNT at the first mob.", FCVAR_CHEAT )
{
	CTFPlayer *pPlayer = ToTFPlayer( UTIL_GetCommandClient() );
	CSteveGrid *pGrid = CSteveGrid::Get();
	CUtlVector< CBaseCombatCharacter * > mobs;
	SteveServer_CollectMobs( &mobs );
	if ( !pPlayer || !pGrid || mobs.Count() == 0 )
		return;
	steve::BlockOwner owner;
	if ( args.ArgC() > 1 && FStrEq( args.Arg( 1 ), "own" ) )
	{
		owner.playerId = pPlayer->entindex();
		owner.team = pPlayer->GetTeamNumber();
	}
	const steve::Vec3d feet = SourceToSteve( mobs[0]->GetAbsOrigin() );
	steve::PrimedTnt &tnt = pGrid->World().primeTnt( steve::BlockPos::containing( feet ), owner, 1 );
	tnt.pos = feet + steve::Vec3d{ 1.0, 0.0, 0.0 };	// a block to its side
	Msg( "steve_mob_test_tnt: primed beside #%d (%d hp)\n", mobs[0]->entindex(), mobs[0]->GetHealth() );
}
