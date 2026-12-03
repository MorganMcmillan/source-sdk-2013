//========= Steve (TF2 Realms) ================================================
//
// Steve's mobs on the server (steve/steve_mob.h). Modelled on TF2's Halloween
// skeletons (halloween/zombie): a NextBotCombatCharacter on its owner's team
// that paths on the nav mesh to the nearest enemy and hits it with the mob's
// Minecraft attack. steve_core's mobs.h runs the AI goals' timers at 20 Hz.
//
// Minecraft's side of each mob:
//   targeting   NearestAttackableTargetGoal: the nearest enemy it can see within
//               its follow range, kept while in range and seen in the last 3 s
//   moving      PathNavigator becomes TF2's nav mesh; speed is LivingEntity.travel's
//   attacking   MeleeAttackGoal / ZombieAttackGoal (mobs.h MeleeBrain)
//   idling      WaterAvoidingRandomWalkingGoal: a short walk now and then
//   dying       LivingEntity.tickDeath: 20 ticks of toppling, then removed
//
//=============================================================================
#include "cbase.h"
#include "steve/steve_mob.h"
#include "steve/steve_grid.h"
#include "tf_player.h"
#include "tf_gamerules.h"
#include "nav_mesh/tf_nav_area.h"
#include "nav_pathfind.h"
#include "func_respawnroom.h"
#include "func_no_build.h"
#include "world.h"
#include "NextBot.h"
#include "NextBotBehavior.h"
#include "NextBotGroundLocomotion.h"
#include "NextBotBodyInterface.h"
#include "Path/NextBotPathFollow.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

ConVar steve_mob_speed_scale( "steve_mob_speed_scale", "1", FCVAR_NOTIFY, "Scale on mobs' Minecraft walking speed (a zombie walks about 112 Hammer units a second)." );
ConVar steve_mob_max( "steve_mob_max", "24", FCVAR_NOTIFY, "Most of Steve's mobs alive on the server at once; spawning past it removes the oldest." );
ConVar steve_mob_knockback_scale( "steve_mob_knockback_scale", "0.5", FCVAR_NOTIFY, "Scale on the knockback a mob's hit gives (Minecraft's LivingEntity.knockback, strength 0.4)." );
ConVar steve_mob_zombie_damage_scale( "steve_mob_zombie_damage_scale", "1", FCVAR_NOTIFY, "Scale on a zombie's hit (Minecraft's 3 half-hearts, scaled like Steve's hearts: 24)." );
extern ConVar steve_ignore_nobuild;
ConVar steve_mob_debug( "steve_mob_debug", "0", FCVAR_CHEAT, "Log mob hits, damage taken and deaths." );
ConVar steve_mob_spawn_reach( "steve_mob_spawn_reach", "5", FCVAR_NOTIFY, "How far away (in blocks) Steve can place a mob with a spawn egg." );

class CSteveMob;

//-----------------------------------------------------------------------------
// Steve's blocks aren't in the nav mesh. A nav area that his blocks fill at body
// height is avoided; one they partly fill costs more, so a single block in a
// corridor doesn't close it. Cached for a second per area.
//-----------------------------------------------------------------------------
static float SteveAreaBlockage( const CNavArea *area )
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if ( !pGrid || !area )
		return 0.0f;

	struct Cache_t
	{
		float flTime;
		float flBlocked;
	};
	static CUtlMap< unsigned int, Cache_t > s_Cache( DefLessFunc( unsigned int ) );
	const unsigned short iCached = s_Cache.Find( area->GetID() );
	if ( s_Cache.IsValidIndex( iCached ) )
	{
		const Cache_t &c = s_Cache[ iCached ];
		if ( c.flTime <= gpGlobals->curtime && gpGlobals->curtime - c.flTime < 1.0f )
			return c.flBlocked;
	}

	Extent ext;
	area->GetExtent( &ext );
	const int x0 = (int)floorf( ext.lo.x / STEVE_BLOCK_HU ), x1 = (int)floorf( ext.hi.x / STEVE_BLOCK_HU );
	const int z0 = (int)floorf( -ext.hi.y / STEVE_BLOCK_HU ), z1 = (int)floorf( -ext.lo.y / STEVE_BLOCK_HU );
	// Very large areas are sampled rather than checked cell by cell.
	const int nStep = MAX( 1, MAX( x1 - x0 + 1, z1 - z0 + 1 ) / 16 );
	int nColumns = 0, nBlocked = 0;
	for ( int x = x0; x <= x1; x += nStep )
	{
		for ( int z = z0; z <= z1; z += nStep )
		{
			const Vector vecColumn( ( x + 0.5f ) * STEVE_BLOCK_HU, -( z + 0.5f ) * STEVE_BLOCK_HU, 0.0f );
			const int yFeet = (int)floorf( area->GetZ( vecColumn ) / STEVE_BLOCK_HU + 0.01f );
			++nColumns;
			// A mob two blocks tall needs both cells above the floor free.
			for ( int y = yFeet; y <= yFeet + 1; ++y )
			{
				if ( pGrid->Grid().getBlockState( steve::BlockPos{ x, y, z } ).isFullBlock() )
				{
					++nBlocked;
					break;
				}
			}
		}
	}
	Cache_t c;
	c.flTime = gpGlobals->curtime;
	c.flBlocked = nColumns > 0 ? (float)nBlocked / nColumns : 0.0f;
	s_Cache.InsertOrReplace( area->GetID(), c );
	return c.flBlocked;
}

//-----------------------------------------------------------------------------
// Locomotion: TF2's ground locomotion at the mob's Minecraft speed.
//-----------------------------------------------------------------------------
class CSteveMobLocomotion : public NextBotGroundLocomotion
{
public:
	CSteveMobLocomotion( INextBot *bot ) : NextBotGroundLocomotion( bot ) {}

	virtual float GetRunSpeed( void ) const OVERRIDE;
	virtual float GetWalkSpeed( void ) const OVERRIDE { return GetRunSpeed(); }
	virtual float GetStepHeight( void ) const OVERRIDE { return 0.6f * STEVE_BLOCK_HU; }			// Entity.maxUpStep
	virtual float GetMaxJumpHeight( void ) const OVERRIDE { return 1.25f * STEVE_BLOCK_HU; }		// a mob's jump clears a block
	virtual float GetDeathDropHeight( void ) const OVERRIDE { return 3.0f * STEVE_BLOCK_HU; }	// PathNavigator's getMaxFallDistance
	virtual bool ShouldCollideWith( const CBaseEntity *object ) const OVERRIDE { return false; }
	virtual bool IsAreaTraversable( const CNavArea *baseArea ) const OVERRIDE;

private:
	virtual float GetMaxYawRate( void ) const OVERRIDE { return 720.0f; }
};

//-----------------------------------------------------------------------------
// Body: the hull is the mob's Minecraft bounding box. No studio model.
//-----------------------------------------------------------------------------
class CSteveMobBody : public IBody
{
public:
	CSteveMobBody( INextBot *bot ) : IBody( bot ) {}
	virtual float GetHullWidth( void ) const OVERRIDE;
	virtual float GetStandHullHeight( void ) const OVERRIDE;
	virtual float GetCrouchHullHeight( void ) const OVERRIDE { return GetStandHullHeight(); }
	virtual unsigned int GetSolidMask( void ) const OVERRIDE { return MASK_NPCSOLID | CONTENTS_PLAYERCLIP; }
};

//-----------------------------------------------------------------------------
class CSteveMobIntention : public IIntention
{
public:
	CSteveMobIntention( CSteveMob *me );
	virtual ~CSteveMobIntention();
	virtual void Reset( void ) OVERRIDE;
	virtual void Update( void ) OVERRIDE;
	virtual INextBotEventResponder *FirstContainedResponder( void ) const OVERRIDE { return m_behavior; }
	virtual INextBotEventResponder *NextContainedResponder( INextBotEventResponder *current ) const OVERRIDE { return NULL; }
private:
	Behavior< CSteveMob > *m_behavior;
};

//-----------------------------------------------------------------------------
DECLARE_AUTO_LIST( ISteveMobAutoList );

class CSteveMob : public NextBotCombatCharacter, public ISteveMobAutoList
{
public:
	DECLARE_CLASS( CSteveMob, NextBotCombatCharacter );
	DECLARE_SERVERCLASS();

	CSteveMob();
	virtual ~CSteveMob();

	static CSteveMob *Create( steve::MobType type, const Vector &vecPos, float flYaw, CTFPlayer *pOwner );

	virtual void Precache( void ) OVERRIDE;
	virtual void Spawn( void ) OVERRIDE;
	virtual int UpdateTransmitState( void ) OVERRIDE { return SetTransmitState( FL_EDICT_PVSCHECK ); }
	virtual int OnTakeDamage_Alive( const CTakeDamageInfo &info ) OVERRIDE;
	virtual void Event_Killed( const CTakeDamageInfo &info ) OVERRIDE;
	virtual Vector EyePosition( void ) OVERRIDE { return GetAbsOrigin() + Vector( 0, 0, Stats().eyeHeight * STEVE_BLOCK_HU ); }

	virtual CSteveMobIntention *GetIntentionInterface( void ) const OVERRIDE { return m_pIntention; }
	virtual CSteveMobLocomotion *GetLocomotionInterface( void ) const OVERRIDE { return m_pLocomotor; }
	virtual CSteveMobBody *GetBodyInterface( void ) const OVERRIDE { return m_pBody; }

	int m_nDebugUpdates;	// testing (steve_mobs): behavior updates so far
	steve::MobType GetMobType( void ) const { return (steve::MobType)m_nMobType.Get(); }
	const steve::MobStats &Stats( void ) const { return steve::mobStats( GetMobType() ); }
	CTFPlayer *GetOwnerPlayer( void ) const { return ToTFPlayer( GetOwnerEntity() ); }
	// Minecraft half-hearts to TF2 health, like Steve's hearts (mobs.h mobTf2Scale).
	static float TfScale( void );
	float GetSpawnTime( void ) const { return m_flSpawnTime; }

	bool IsDying( void ) const { return m_flDeathTime > 0.0f; }
	float GetDeathTime( void ) const { return m_flDeathTime; }
	bool ShouldRemove( void ) const;
	bool IsValidTarget( CBaseCombatCharacter *pTarget ) const;

	// One 20 Hz tick of the Minecraft AI against the current target (NULL when idle).
	void AITick( CBaseCombatCharacter *pTarget );
	void SetTarget( CBaseCombatCharacter *pTarget ) { m_hTarget = pTarget; }
	CBaseCombatCharacter *GetTarget( void ) const { return m_hTarget.Get(); }

private:
	void Swing( void ) { m_flSwingTime = gpGlobals->curtime; }
	void HitTarget( CBaseCombatCharacter *pTarget );
	void TickSounds( void );
	const char *SoundName( const char *pszEvent ) const;

	CSteveMobIntention *m_pIntention;
	CSteveMobLocomotion *m_pLocomotor;
	CSteveMobBody *m_pBody;

	steve::MeleeBrain m_Brain;
	int m_iAmbientSoundTime;
	float m_flWalkDist, m_flNextStep;
	Vector m_vecLastPos;
	float m_flSpawnTime;

	CNetworkVar( int, m_nMobType );
	CNetworkVar( bool, m_bAggressive );
	CNetworkVar( float, m_flSwingTime );	// when the current arm swing began, or 0
	CNetworkVar( float, m_flHurtTime );		// when it was last hurt (the red flash), or 0
	CNetworkVar( float, m_flDeathTime );	// when it died, or 0 while alive
	CNetworkHandle( CBaseCombatCharacter, m_hTarget );	// what it's after; the client turns its head to it
};

IMPLEMENT_AUTO_LIST( ISteveMobAutoList );

// One network class for every mob type; each type has its own entity name so kills name the mob.
LINK_ENTITY_TO_CLASS( steve_zombie, CSteveMob );

IMPLEMENT_SERVERCLASS_ST( CSteveMob, DT_SteveMob )
	SendPropInt( SENDINFO( m_nMobType ), 4, SPROP_UNSIGNED ),
	SendPropBool( SENDINFO( m_bAggressive ) ),
	SendPropFloat( SENDINFO( m_flSwingTime ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flHurtTime ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flDeathTime ), 0, SPROP_NOSCALE ),
	SendPropEHandle( SENDINFO( m_hTarget ) ),
END_SEND_TABLE()

//-----------------------------------------------------------------------------
float CSteveMobLocomotion::GetRunSpeed( void ) const
{
	const CSteveMob *me = static_cast< const CSteveMob * >( GetBot()->GetEntity() );
	const steve::MobStats &stats = me->Stats();
	// blocks per tick -> Hammer units per second
	return steve::mobGroundSpeed( stats.movementSpeed, 1.0f ) * 20.0f * STEVE_BLOCK_HU * steve_mob_speed_scale.GetFloat();
}

bool CSteveMobLocomotion::IsAreaTraversable( const CNavArea *baseArea ) const
{
	const CTFNavArea *area = static_cast< const CTFNavArea * >( baseArea );
	const int iTeam = GetBot()->GetEntity()->GetTeamNumber();
	if ( area->IsBlocked( iTeam ) )
		return false;
	// Like TF2's bots, never into the enemy's spawn room (unless the round is over and we won).
	if ( !TFGameRules() || !TFGameRules()->RoundHasBeenWon() || TFGameRules()->GetWinningTeam() != iTeam )
	{
		if ( area->HasAttributeTF( TF_NAV_SPAWN_ROOM_RED ) && iTeam == TF_TEAM_BLUE )
			return false;
		if ( area->HasAttributeTF( TF_NAV_SPAWN_ROOM_BLUE ) && iTeam == TF_TEAM_RED )
			return false;
	}
	return SteveAreaBlockage( baseArea ) < 0.5f;
}

float CSteveMobBody::GetHullWidth( void ) const
{
	const CSteveMob *me = static_cast< const CSteveMob * >( GetBot()->GetEntity() );
	return me->Stats().width * STEVE_BLOCK_HU;
}

float CSteveMobBody::GetStandHullHeight( void ) const
{
	const CSteveMob *me = static_cast< const CSteveMob * >( GetBot()->GetEntity() );
	return me->Stats().height * STEVE_BLOCK_HU;
}

//-----------------------------------------------------------------------------
// Path cost: CZombiePathCost's, plus a penalty for areas Steve's blocks partly fill.
//-----------------------------------------------------------------------------
class CSteveMobPathCost : public IPathCost
{
public:
	CSteveMobPathCost( CSteveMob *me ) : m_me( me ) {}

	virtual float operator()( CNavArea *area, CNavArea *fromArea, const CNavLadder *ladder, const CFuncElevator *elevator, float length ) const OVERRIDE
	{
		if ( fromArea == NULL )
			return 0.0f;
		ILocomotion *mover = m_me->GetLocomotionInterface();
		if ( !mover->IsAreaTraversable( area ) || ladder )
			return -1.0f;	// Minecraft mobs don't climb ladders

		float dist = length > 0.0f ? length : ( area->GetCenter() - fromArea->GetCenter() ).Length();
		const float deltaZ = fromArea->ComputeAdjacentConnectionHeightChange( area );
		if ( deltaZ >= mover->GetStepHeight() )
		{
			if ( deltaZ >= mover->GetMaxJumpHeight() )
				return -1.0f;
			dist *= 2.0f;	// jumping up is slower than walking
		}
		else if ( deltaZ < -mover->GetDeathDropHeight() )
		{
			return -1.0f;
		}
		dist *= 1.0f + 4.0f * SteveAreaBlockage( area );
		return dist + fromArea->GetCostSoFar();
	}

private:
	CSteveMob *m_me;
};

//-----------------------------------------------------------------------------
// Behavior: chase and hit the target, wander when there's none, and die.
//-----------------------------------------------------------------------------
class CSteveMobBehavior : public Action< CSteveMob >
{
public:
	virtual ActionResult< CSteveMob > OnStart( CSteveMob *me, Action< CSteveMob > *priorAction ) OVERRIDE
	{
		m_path.SetMinLookAheadDistance( 0.5f * STEVE_BLOCK_HU );
		m_flNextAITick = gpGlobals->curtime;
		m_flLastSeen = 0.0f;
		return Continue();
	}

	virtual ActionResult< CSteveMob > Update( CSteveMob *me, float interval ) OVERRIDE
	{
		if ( me->IsDying() )
		{
			// LivingEntity.tickDeath: removed when deathTime reaches 20.
			if ( gpGlobals->curtime - me->GetDeathTime() >= steve::kMobDeathTicks * STEVE_TICK_INTERVAL )
			{
				UTIL_Remove( me );
				return Done();
			}
			return Continue();
		}
		if ( me->ShouldRemove() )
		{
			UTIL_Remove( me );
			return Done();
		}

		++me->m_nDebugUpdates;
		SelectTarget( me );
		CBaseCombatCharacter *pTarget = me->GetTarget();
		if ( pTarget )
		{
			// MeleeAttackGoal: keep walking at the target until well inside the reach the attack checks
			// (feet to feet, in blocks), as Minecraft's mobs walk right up to you.
			const float flDistSq = ( pTarget->GetAbsOrigin() - me->GetAbsOrigin() ).LengthSqr() / ( STEVE_BLOCK_HU * STEVE_BLOCK_HU );
			const float flReachSq = (float)steve::meleeReachSqr( me->Stats().width, 0.6f );
			if ( flDistSq > flReachSq * 0.64f || !me->IsLineOfSightClear( pTarget ) )
			{
				if ( m_path.GetAge() > 0.5f || !m_path.IsValid() )
				{
					CSteveMobPathCost cost( me );
					m_path.Compute( me, pTarget, cost );
				}
				m_path.Update( me );
			}
			me->GetLocomotionInterface()->FaceTowards( pTarget->GetAbsOrigin() );
			m_wanderPath.Invalidate();
		}
		else
		{
			Wander( me );
		}

		// The Minecraft side runs at 20 Hz.
		while ( m_flNextAITick <= gpGlobals->curtime )
		{
			m_flNextAITick += STEVE_TICK_INTERVAL;
			me->AITick( me->GetTarget() );
		}
		return Continue();
	}

	virtual EventDesiredResult< CSteveMob > OnStuck( CSteveMob *me ) OVERRIDE
	{
		// Try another route rather than giving up (TF2's skeletons kill themselves here).
		m_path.Invalidate();
		m_wanderPath.Invalidate();
		me->GetLocomotionInterface()->Jump();
		me->GetLocomotionInterface()->ClearStuckStatus( "repath" );
		return TryContinue();
	}

	virtual EventDesiredResult< CSteveMob > OnKilled( CSteveMob *me, const CTakeDamageInfo &info ) OVERRIDE
	{
		return TryContinue();	// the body stays for the death animation (Update removes it)
	}

	virtual const char *GetName( void ) const OVERRIDE { return "SteveMob"; }

private:
	// NearestAttackableTargetGoal: the nearest enemy it can see within its follow range. A target is
	// kept while it stays in range and has been seen in the last 3 seconds (TargetGoal's memory).
	void SelectTarget( CSteveMob *me )
	{
		const float flRange = me->Stats().followRange * STEVE_BLOCK_HU;
		CBaseCombatCharacter *pCurrent = me->GetTarget();
		if ( pCurrent && me->IsValidTarget( pCurrent ) && !me->IsRangeGreaterThan( pCurrent, flRange ) )
		{
			if ( me->IsLineOfSightClear( pCurrent ) )
				m_flLastSeen = gpGlobals->curtime;
			if ( gpGlobals->curtime - m_flLastSeen < 3.0f )
			{
				if ( !m_retargetTimer.IsElapsed() )
					return;
			}
		}

		// NearestAttackableTargetGoal looks again every 10 ticks or so.
		if ( !m_retargetTimer.IsElapsed() && pCurrent )
			return;
		m_retargetTimer.Start( 0.5f );

		CBaseCombatCharacter *pBest = NULL;
		float flBestSq = flRange * flRange;
		CUtlVector< CTFPlayer * > players;
		CollectPlayers( &players, me->GetTeamNumber() == TF_TEAM_RED ? TF_TEAM_BLUE : TF_TEAM_RED, COLLECT_ONLY_LIVING_PLAYERS );
		for ( int i = 0; i < players.Count(); ++i )
		{
			const float flSq = me->GetRangeSquaredTo( players[i] );
			if ( flSq < flBestSq && me->IsValidTarget( players[i] ) && me->IsLineOfSightClear( players[i] ) )
			{
				pBest = players[i];
				flBestSq = flSq;
			}
		}
		for ( int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i )
		{
			CSteveMob *pOther = static_cast< CSteveMob * >( ISteveMobAutoList::AutoList()[i] );
			const float flSq = me->GetRangeSquaredTo( pOther );
			if ( pOther != me && flSq < flBestSq && me->IsValidTarget( pOther ) && me->IsLineOfSightClear( pOther ) )
			{
				pBest = pOther;
				flBestSq = flSq;
			}
		}
		if ( pBest )
		{
			if ( pBest != pCurrent )
				m_path.Invalidate();
			m_flLastSeen = gpGlobals->curtime;
			me->SetTarget( pBest );
		}
		else if ( !pCurrent || !me->IsValidTarget( pCurrent ) || gpGlobals->curtime - m_flLastSeen >= 3.0f ||
				  me->IsRangeGreaterThan( pCurrent, flRange ) )
		{
			me->SetTarget( NULL );
		}
	}

	// WaterAvoidingRandomWalkingGoal: about once every 6 seconds, a walk to a random spot
	// within 10 blocks.
	void Wander( CSteveMob *me )
	{
		if ( m_wanderPath.IsValid() )
		{
			m_wanderPath.Update( me );
			if ( ( m_wanderPath.GetEndPosition() - me->GetAbsOrigin() ).AsVector2D().IsLengthLessThan( 0.5f * STEVE_BLOCK_HU ) )
				m_wanderPath.Invalidate();
			return;
		}
		if ( RandomInt( 0, 120 * 3 ) != 0 )	// 1 in 120 per Minecraft tick; Update runs about 3 times a tick
			return;
		CNavArea *pStart = me->GetLastKnownArea();
		if ( !pStart )
			return;
		CUtlVector< CNavArea * > areas;
		CollectSurroundingAreas( &areas, pStart, 10.0f * STEVE_BLOCK_HU, me->GetLocomotionInterface()->GetStepHeight(), me->GetLocomotionInterface()->GetDeathDropHeight() );
		if ( areas.Count() == 0 )
			return;
		CNavArea *pGoal = areas[ RandomInt( 0, areas.Count() - 1 ) ];
		if ( !me->GetLocomotionInterface()->IsAreaTraversable( pGoal ) )
			return;
		CSteveMobPathCost cost( me );
		m_wanderPath.Compute( me, pGoal->GetRandomPoint(), cost );
	}

	PathFollower m_path;
	PathFollower m_wanderPath;
	CountdownTimer m_retargetTimer;
	float m_flNextAITick;
	float m_flLastSeen;
};

CSteveMobIntention::CSteveMobIntention( CSteveMob *me ) : IIntention( me )
{
	m_behavior = new Behavior< CSteveMob >( new CSteveMobBehavior );
}

CSteveMobIntention::~CSteveMobIntention()
{
	delete m_behavior;
}

void CSteveMobIntention::Reset( void )
{
	delete m_behavior;
	m_behavior = new Behavior< CSteveMob >( new CSteveMobBehavior );
}

void CSteveMobIntention::Update( void )
{
	m_behavior->Update( static_cast< CSteveMob * >( GetBot() ), GetUpdateInterval() );
}

//-----------------------------------------------------------------------------
// CSteveMob
//-----------------------------------------------------------------------------
CSteveMob::CSteveMob()
{
	m_pIntention = new CSteveMobIntention( this );
	m_pLocomotor = new CSteveMobLocomotion( this );
	m_pBody = new CSteveMobBody( this );
	m_nMobType = (int)steve::MobType::Zombie;
	m_bAggressive = false;
	m_flSwingTime = 0.0f;
	m_flHurtTime = 0.0f;
	m_flDeathTime = 0.0f;
	m_iAmbientSoundTime = 0;
	m_flWalkDist = m_flNextStep = 0.0f;
	m_vecLastPos = vec3_origin;
	m_flSpawnTime = 0.0f;
	m_nDebugUpdates = 0;
}

CSteveMob::~CSteveMob()
{
	delete m_pIntention;
	delete m_pLocomotor;
	delete m_pBody;
}

float CSteveMob::TfScale( void )
{
	return steve::mobTf2Scale( GetPlayerClassData( TF_CLASS_STEVE )->m_nMaxHealth );
}

const char *CSteveMob::SoundName( const char *pszEvent ) const
{
	// Used straight away by EmitSound / PrecacheScriptSound (the server is single-threaded).
	static char s_szName[128];
	V_sprintf_safe( s_szName, "Steve.entity.%s.%s", Stats().name, pszEvent );
	return s_szName;
}

void CSteveMob::Precache( void )
{
	BaseClass::Precache();
	for ( int i = 0; i < (int)steve::MobType::Count; ++i )
	{
		const char *pszName = steve::mobStats( (steve::MobType)i ).name;
		const char *pszEvents[] = { "ambient", "hurt", "death", "step" };
		for ( int e = 0; e < ARRAYSIZE( pszEvents ); ++e )
		{
			PrecacheScriptSound( CFmtStr( "Steve.entity.%s.%s", pszName, pszEvents[e] ) );
		}
	}
}

void CSteveMob::Spawn( void )
{
	Precache();
	BaseClass::Spawn();

	Vector mins, maxs;
	SteveMobBounds( GetMobType(), mins, maxs );
	SetSize( mins, maxs );
	CollisionProp()->SetSurroundingBoundsType( USE_OBB_COLLISION_BOUNDS );

	const int iHealth = MAX( 1, (int)( Stats().maxHealth * TfScale() + 0.5f ) );
	SetMaxHealth( iHealth );
	SetHealth( iHealth );
	AddFlag( FL_NPC );
	m_flSpawnTime = gpGlobals->curtime;
	m_vecLastPos = GetAbsOrigin();
	m_iAmbientSoundTime = -80;	// Mob.getAmbientSoundInterval
}

CSteveMob *CSteveMob::Create( steve::MobType type, const Vector &vecPos, float flYaw, CTFPlayer *pOwner )
{
	// Over the server's limit: the oldest mob goes.
	const int nOver = ISteveMobAutoList::AutoList().Count() + 1 - MAX( 1, steve_mob_max.GetInt() );
	for ( int n = 0; n < nOver; ++n )
	{
		CSteveMob *pOldest = NULL;
		for ( int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i )
		{
			CSteveMob *pMob = static_cast< CSteveMob * >( ISteveMobAutoList::AutoList()[i] );
			if ( !pMob->IsMarkedForDeletion() && ( !pOldest || pMob->GetSpawnTime() < pOldest->GetSpawnTime() ) )
				pOldest = pMob;
		}
		if ( pOldest )
			UTIL_Remove( pOldest );
	}

	CSteveMob *pMob = (CSteveMob *)CreateEntityByName( SteveMobClassname( type ) );
	if ( !pMob )
		return NULL;
	pMob->m_nMobType = (int)type;
	pMob->ChangeTeam( pOwner ? pOwner->GetTeamNumber() : TEAM_UNASSIGNED );
	pMob->SetOwnerEntity( pOwner );
	pMob->SetAbsOrigin( vecPos );
	pMob->SetAbsAngles( QAngle( 0, flYaw, 0 ) );
	DispatchSpawn( pMob );
	pMob->SetAbsOrigin( vecPos );
	return pMob;
}

bool CSteveMob::ShouldRemove( void ) const
{
	// The owner left, changed team or stopped being Steve.
	CTFPlayer *pOwner = GetOwnerPlayer();
	return !pOwner || pOwner->GetTeamNumber() != GetTeamNumber() || !pOwner->IsPlayerClass( TF_CLASS_STEVE );
}

bool CSteveMob::IsValidTarget( CBaseCombatCharacter *pTarget ) const
{
	if ( !pTarget || !pTarget->IsAlive() || pTarget->GetTeamNumber() == GetTeamNumber() )
		return false;
	if ( pTarget->GetTeamNumber() != TF_TEAM_RED && pTarget->GetTeamNumber() != TF_TEAM_BLUE )
		return false;

	CSteveMob *pMob = dynamic_cast< CSteveMob * >( pTarget );
	if ( pMob && pMob->IsDying() )
		return false;

	// Out of reach: in a spawn room, or off the nav mesh (CZombieAttack::IsPotentiallyChaseable).
	CTFNavArea *pArea = (CTFNavArea *)pTarget->GetLastKnownArea();
	if ( !pArea || pArea->HasAttributeTF( TF_NAV_SPAWN_ROOM_BLUE | TF_NAV_SPAWN_ROOM_RED ) )
		return false;

	CTFPlayer *pPlayer = ToTFPlayer( pTarget );
	if ( pPlayer )
	{
		// As TF2's skeletons: cloaked spies are invisible unless something gives them away, and a
		// spy disguised as our team is left alone.
		if ( pPlayer->m_Shared.IsStealthed() && !pPlayer->m_Shared.InCond( TF_COND_BURNING ) && !pPlayer->m_Shared.InCond( TF_COND_URINE ) &&
			 !pPlayer->m_Shared.InCond( TF_COND_STEALTHED_BLINK ) && !pPlayer->m_Shared.InCond( TF_COND_BLEEDING ) )
			return false;
		if ( pPlayer->m_Shared.InCond( TF_COND_DISGUISED ) && pPlayer->m_Shared.GetDisguiseTeam() == GetTeamNumber() )
			return false;
		if ( pPlayer->m_Shared.InCond( TF_COND_HALLOWEEN_GHOST_MODE ) )
			return false;
	}
	return true;
}

void CSteveMob::AITick( CBaseCombatCharacter *pTarget )
{
	TickSounds();
	if ( pTarget )
	{
		// MeleeAttackGoal measures from the mob to the target's feet, in blocks.
		const double flDistSq = ( pTarget->GetAbsOrigin() - GetAbsOrigin() ).LengthSqr() / ( STEVE_BLOCK_HU * STEVE_BLOCK_HU );
		const double flReachSq = steve::meleeReachSqr( Stats().width, 0.6f );
		const bool bZombieArms = GetMobType() == steve::MobType::Zombie;
		if ( m_Brain.tick( flDistSq, flReachSq, bZombieArms ) && IsLineOfSightClear( pTarget ) )
		{
			Swing();
			HitTarget( pTarget );
		}
		m_bAggressive = m_Brain.aggressive;
	}
	else if ( m_Brain.active )
	{
		m_Brain.stop();
		m_bAggressive = false;
	}
}

void CSteveMob::HitTarget( CBaseCombatCharacter *pTarget )
{
	// MobEntity.doHurtTarget: the mob's attack damage, scaled like Steve's hearts. The owner gets the
	// credit (and the kill); the mob is the inflictor, so the kill feed names it.
	float flScale = 1.0f;
	if ( GetMobType() == steve::MobType::Zombie )
		flScale = steve_mob_zombie_damage_scale.GetFloat();
	const float flDamage = Stats().attackDamage * TfScale() * flScale;
	CBaseEntity *pAttacker = GetOwnerPlayer() ? (CBaseEntity *)GetOwnerPlayer() : (CBaseEntity *)this;

	Vector vecDir = pTarget->WorldSpaceCenter() - WorldSpaceCenter();
	vecDir.z = 0.0f;
	vecDir.NormalizeInPlace();
	CTakeDamageInfo info( this, pAttacker, flDamage, DMG_CLUB );
	info.SetDamagePosition( pTarget->WorldSpaceCenter() );
	CalculateMeleeDamageForce( &info, vecDir, WorldSpaceCenter(), 1.0f );
	pTarget->TakeDamage( info );
	if ( steve_mob_debug.GetBool() )
		Msg( "steve_mob: %s #%d hit %s for %.0f (now %d hp)\n", Stats().name, entindex(), pTarget->IsPlayer() ? ToBasePlayer( pTarget )->GetPlayerName() : pTarget->GetClassname(), flDamage, pTarget->GetHealth() );

	// LivingEntity.knockback(0.4): pushed away, and up off the ground.
	CTFPlayer *pVictim = ToTFPlayer( pTarget );
	if ( pVictim && pVictim->IsAlive() )
	{
		const float flSpeed = 0.4f * 20.0f * STEVE_BLOCK_HU * steve_mob_knockback_scale.GetFloat();	// blocks/tick -> HU/s
		Vector vecImpulse = vecDir * flSpeed;
		if ( pVictim->GetGroundEntity() )
		{
			vecImpulse.z = flSpeed;
			pVictim->SetGroundEntity( NULL );
		}
		pVictim->ApplyAbsVelocityImpulse( vecImpulse );
	}
}

void CSteveMob::TickSounds( void )
{
	// Mob.baseTick: an ambient sound now and then (getAmbientSoundInterval 80 ticks).
	if ( RandomInt( 0, 999 ) < m_iAmbientSoundTime++ )
	{
		m_iAmbientSoundTime = -80;
		EmitSound( SoundName( "ambient" ) );
	}
	// Entity.move: a step sound every block walked on the ground.
	const Vector vecPos = GetAbsOrigin();
	if ( GetLocomotionInterface()->IsOnGround() )
		m_flWalkDist += ( vecPos - m_vecLastPos ).Length2D() / STEVE_BLOCK_HU;
	m_vecLastPos = vecPos;
	if ( m_flWalkDist > m_flNextStep )
	{
		m_flNextStep = m_flWalkDist + 1.0f;
		EmitSound( SoundName( "step" ) );
	}
}

int CSteveMob::OnTakeDamage_Alive( const CTakeDamageInfo &info )
{
	// Teammates can't hurt it.
	if ( info.GetAttacker() && info.GetAttacker() != this && info.GetAttacker()->GetTeamNumber() == GetTeamNumber() )
		return 0;
	if ( IsDying() )
		return 0;

	// CombatRules.getDamageAfterAbsorb: its Minecraft armor, in half-hearts.
	CTakeDamageInfo adjusted = info;
	const float flScale = TfScale();
	adjusted.SetDamage( steve::damageAfterArmor( info.GetDamage() / flScale, Stats().armor ) * flScale );
	if ( adjusted.GetDamage() > 0.0f )
	{
		m_flHurtTime = gpGlobals->curtime;
		if ( GetHealth() > adjusted.GetDamage() )
			EmitSound( SoundName( "hurt" ) );
	}
	return BaseClass::OnTakeDamage_Alive( adjusted );
}

void CSteveMob::Event_Killed( const CTakeDamageInfo &info )
{
	EmitSound( SoundName( "death" ) );
	m_flDeathTime = gpGlobals->curtime;
	m_bAggressive = false;
	m_hTarget = NULL;
	AddSolidFlags( FSOLID_NOT_SOLID );
	m_takedamage = DAMAGE_NO;
	BaseClass::Event_Killed( info );
	// LivingEntity.tickDeath: removed when deathTime reaches 20. NextBot stops updating the dead,
	// so this can't wait for the behavior.
	SetContextThink( &CBaseEntity::SUB_Remove, gpGlobals->curtime + steve::kMobDeathTicks * STEVE_TICK_INTERVAL, "SteveMobRemove" );
}

//-----------------------------------------------------------------------------
// The spawn egg (SpawnEggItem.useOn): right-click the floor, or a wall to put the mob
// at its foot. Returns true when a mob was spawned; says why not otherwise.
//-----------------------------------------------------------------------------
bool SteveServer_UseSpawnEgg( CTFPlayer *pPlayer, steve::MobType type )
{
	if ( !pPlayer )
		return false;
	if ( TheNavMesh->GetNavAreaCount() == 0 )
	{
		ClientPrint( pPlayer, HUD_PRINTCENTER, "Mobs need a navigation mesh, and this map has none" );
		return false;
	}

	Vector vecFwd;
	AngleVectors( pPlayer->EyeAngles(), &vecFwd );
	const Vector vecStart = pPlayer->EyePosition();
	trace_t tr;
	CTraceFilterSimple filter( pPlayer, COLLISION_GROUP_NONE );
	UTIL_TraceLine( vecStart, vecStart + vecFwd * steve_mob_spawn_reach.GetFloat() * STEVE_BLOCK_HU, MASK_PLAYERSOLID, &filter, &tr );
	if ( tr.fraction >= 1.0f || tr.startsolid )
		return false;	// like Minecraft, the egg needs a surface to be used on

	Vector mins, maxs;
	SteveMobBounds( type, mins, maxs );
	Vector vecPos = tr.endpos;
	if ( tr.plane.normal.z < 0.7f )
	{
		// A wall or ceiling: out from it by half the mob's width, then down to the floor.
		trace_t down;
		const Vector vecOut = tr.endpos + tr.plane.normal * ( maxs.x + 2.0f );
		UTIL_TraceLine( vecOut, vecOut - Vector( 0, 0, 2.0f * STEVE_BLOCK_HU ), MASK_PLAYERSOLID, &filter, &down );
		if ( down.fraction >= 1.0f || down.startsolid || down.plane.normal.z < 0.7f )
		{
			ClientPrint( pPlayer, HUD_PRINTCENTER, "Aim at the ground to place a mob" );
			return false;
		}
		vecPos = down.endpos;
	}
	vecPos.z += 1.0f;

	trace_t hull;
	UTIL_TraceHull( vecPos, vecPos, mins, maxs, MASK_NPCSOLID | CONTENTS_PLAYERCLIP, &filter, &hull );
	if ( hull.startsolid || hull.allsolid )
	{
		ClientPrint( pPlayer, HUD_PRINTCENTER, "Not enough room for that mob here" );
		return false;
	}
	if ( !steve_ignore_nobuild.GetBool() && ( PointInRespawnRoom( NULL, vecPos + Vector( 0, 0, 8 ), false ) || PointInNoBuildForSteve( vecPos + Vector( 0, 0, 8 ), pPlayer->GetTeamNumber() ) ) )
	{
		ClientPrint( pPlayer, HUD_PRINTCENTER, "Mobs can't be spawned here" );
		return false;
	}
	if ( !TheNavMesh->GetNearestNavArea( vecPos, true, 2.0f * STEVE_BLOCK_HU, false, false ) )
	{
		ClientPrint( pPlayer, HUD_PRINTCENTER, "Mobs can't walk from here" );
		return false;
	}

	// Mobs spawned from an egg face away from the player, as they do in Minecraft.
	return CSteveMob::Create( type, vecPos, pPlayer->EyeAngles().y, pPlayer ) != NULL;
}

// Testing: spawn a mob where the player is looking, ignoring cooldowns.
CON_COMMAND_F( steve_spawn_mob, "steve_spawn_mob <zombie|skeleton|...>: spawn one of Steve's mobs where you're looking.", FCVAR_CHEAT )
{
	CTFPlayer *pPlayer = ToTFPlayer( UTIL_GetCommandClient() );
	if ( !pPlayer )
		return;
	const char *pszName = args.ArgC() > 1 ? args.Arg( 1 ) : "zombie";
	for ( int i = 0; i < (int)steve::MobType::Count; ++i )
	{
		if ( FStrEq( pszName, steve::mobStats( (steve::MobType)i ).name ) )
		{
			Msg( "steve_spawn_mob: %s\n", SteveServer_UseSpawnEgg( pPlayer, (steve::MobType)i ) ? "spawned" : "failed" );
			return;
		}
	}
	Msg( "steve_spawn_mob: unknown mob %s\n", pszName );
}

// Testing: list the live mobs.
CON_COMMAND_F( steve_mobs, "List Steve's mobs: type, team, health, position, target.", FCVAR_CHEAT )
{
	Msg( "steve_mobs: %d\n", ISteveMobAutoList::AutoList().Count() );
	for ( int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i )
	{
		CSteveMob *pMob = static_cast< CSteveMob * >( ISteveMobAutoList::AutoList()[ i ] );
		CBaseCombatCharacter *pTarget = pMob->GetTarget();
		const Vector &v = pMob->GetAbsOrigin();
		CTFNavArea *pArea = (CTFNavArea *)pMob->GetLastKnownArea();
		Msg( "  #%d %s team %d hp %d/%d at (%.0f %.0f %.0f) speed %.0f target %s%s owner %s updates %d area %d%s\n", pMob->entindex(), pMob->Stats().name,
			pMob->GetTeamNumber(), pMob->GetHealth(), pMob->GetMaxHealth(), v.x, v.y, v.z, pMob->GetAbsVelocity().Length2D(),
			pTarget ? ( pTarget->IsPlayer() ? ToBasePlayer( pTarget )->GetPlayerName() : pTarget->GetClassname() ) : "none",
			pMob->IsDying() ? " DYING" : "", pMob->GetOwnerPlayer() ? pMob->GetOwnerPlayer()->GetPlayerName() : "none",
			pMob->m_nDebugUpdates, pArea ? (int)pArea->GetID() : -1,
			pArea && pArea->HasAttributeTF( TF_NAV_SPAWN_ROOM_BLUE | TF_NAV_SPAWN_ROOM_RED ) ? " (spawn room)" : "" );
	}
}

// Testing: put a player <blocks> in front of you, on the floor (to give mobs a target).
CON_COMMAND_F( steve_mob_test_bring, "steve_mob_test_bring <player name> <blocks>: move a player in front of you.", FCVAR_CHEAT )
{
	CTFPlayer *pPlayer = ToTFPlayer( UTIL_GetCommandClient() );
	if ( !pPlayer || args.ArgC() < 3 )
		return;
	CBasePlayer *pTarget = UTIL_PlayerByName( args.Arg( 1 ) );
	if ( !pTarget )
	{
		Msg( "steve_mob_test_bring: no player %s\n", args.Arg( 1 ) );
		return;
	}
	Vector vecFwd;
	AngleVectors( QAngle( 0, pPlayer->EyeAngles().y, 0 ), &vecFwd );
	const Vector vecAbove = pPlayer->GetAbsOrigin() + vecFwd * atof( args.Arg( 2 ) ) * STEVE_BLOCK_HU + Vector( 0, 0, 32 );
	trace_t tr;
	UTIL_TraceHull( vecAbove, vecAbove - Vector( 0, 0, 256 ), VEC_HULL_MIN, VEC_HULL_MAX, MASK_PLAYERSOLID, pTarget, COLLISION_GROUP_PLAYER_MOVEMENT, &tr );
	pTarget->Teleport( &tr.endpos, NULL, &vec3_origin );
	Msg( "steve_mob_test_bring: %s to (%.0f %.0f %.0f)\n", pTarget->GetPlayerName(), tr.endpos.x, tr.endpos.y, tr.endpos.z );
}

// Testing: hurt every mob, from you, as a melee hit would.
CON_COMMAND_F( steve_mob_test_hurt, "steve_mob_test_hurt <damage>: damage every one of Steve's mobs.", FCVAR_CHEAT )
{
	const float flDamage = args.ArgC() > 1 ? atof( args.Arg( 1 ) ) : 40.0f;
	for ( int i = ISteveMobAutoList::AutoList().Count() - 1; i >= 0; --i )
	{
		CSteveMob *pMob = static_cast< CSteveMob * >( ISteveMobAutoList::AutoList()[ i ] );
		// From the world: a teammate (the player) can't hurt it.
		CTakeDamageInfo info( GetWorldEntity(), GetWorldEntity(), flDamage, DMG_CLUB );
		info.SetDamagePosition( pMob->WorldSpaceCenter() );
		pMob->TakeDamage( info );
		Msg( "steve_mob_test_hurt: #%d now %d hp%s\n", pMob->entindex(), pMob->GetHealth(), pMob->IsDying() ? " (dying)" : "" );
	}
}

// Testing: move to the biggest dry nav area near you that isn't a spawn room, facing along it.
CON_COMMAND_F( steve_mob_test_arena, "Move to a big open nav area near you (outside spawn rooms), to test mobs.", FCVAR_CHEAT )
{
	CTFPlayer *pPlayer = ToTFPlayer( UTIL_GetCommandClient() );
	if ( !pPlayer )
		return;
	CNavArea *pBest = NULL;
	float flBestSize = 0.0f;
	FOR_EACH_VEC( TheNavAreas, i )
	{
		CTFNavArea *pArea = (CTFNavArea *)TheNavAreas[i];
		if ( pArea->HasAttributeTF( TF_NAV_SPAWN_ROOM_BLUE | TF_NAV_SPAWN_ROOM_RED ) || pArea->IsUnderwater() )
			continue;
		if ( ( pArea->GetCenter() - pPlayer->GetAbsOrigin() ).IsLengthGreaterThan( 2000.0f ) )
			continue;
		const float flSize = MAX( pArea->GetSizeX(), pArea->GetSizeY() );
		if ( flSize > flBestSize )
		{
			pBest = pArea;
			flBestSize = flSize;
		}
	}
	if ( !pBest )
	{
		Msg( "steve_mob_test_arena: no area found\n" );
		return;
	}
	// Stand at one end, looking along its long side.
	const bool bAlongX = pBest->GetSizeX() >= pBest->GetSizeY();
	Vector vecPos = pBest->GetCenter();
	if ( bAlongX )
		vecPos.x = pBest->GetCorner( NORTH_WEST ).x + 48.0f;
	else
		vecPos.y = pBest->GetCorner( NORTH_WEST ).y + 48.0f;
	vecPos.z = pBest->GetZ( vecPos ) + 2.0f;
	const QAngle ang( 60.0f, bAlongX ? 0.0f : 90.0f, 0.0f );
	pPlayer->Teleport( &vecPos, &ang, &vec3_origin );
	pPlayer->SnapEyeAngles( ang );
	Msg( "steve_mob_test_arena: area %d (%.0f x %.0f) at (%.0f %.0f %.0f)\n", pBest->GetID(), pBest->GetSizeX(), pBest->GetSizeY(), vecPos.x, vecPos.y, vecPos.z );
}

// Testing: look up or down without turning.
CON_COMMAND_F( steve_mob_test_pitch, "steve_mob_test_pitch <pitch>: look up or down, keeping your yaw.", FCVAR_CHEAT )
{
	CTFPlayer *pPlayer = ToTFPlayer( UTIL_GetCommandClient() );
	if ( !pPlayer || args.ArgC() < 2 )
		return;
	QAngle ang = pPlayer->EyeAngles();
	ang.x = atof( args.Arg( 1 ) );
	pPlayer->SnapEyeAngles( ang );
}

// Testing: stand <blocks> to the side of the first mob, looking at it.
CON_COMMAND_F( steve_mob_test_view, "steve_mob_test_view <blocks>: look at the first mob from the side.", FCVAR_CHEAT )
{
	CTFPlayer *pPlayer = ToTFPlayer( UTIL_GetCommandClient() );
	if ( !pPlayer || ISteveMobAutoList::AutoList().Count() == 0 )
		return;
	CSteveMob *pMob = static_cast< CSteveMob * >( ISteveMobAutoList::AutoList()[ 0 ] );
	Vector vecFwd, vecRight;
	AngleVectors( pMob->GetAbsAngles(), &vecFwd, &vecRight, NULL );
	const float flDist = ( args.ArgC() > 1 ? atof( args.Arg( 1 ) ) : 3.0f ) * STEVE_BLOCK_HU;
	// In front and to the right, so its face and raised arms show.
	Vector vecPos = pMob->GetAbsOrigin() + ( vecFwd + vecRight ).Normalized() * flDist + Vector( 0, 0, 4 );
	const Vector vecLook = pMob->WorldSpaceCenter() - ( vecPos + pPlayer->GetViewOffset() );
	QAngle ang;
	VectorAngles( vecLook, ang );
	pPlayer->Teleport( &vecPos, &ang, &vec3_origin );
	pPlayer->SnapEyeAngles( ang );
}

void SteveServer_CollectMobs( CUtlVector< CBaseCombatCharacter * > *pMobs )
{
	for ( int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i )
	{
		CSteveMob *pMob = static_cast< CSteveMob * >( ISteveMobAutoList::AutoList()[ i ] );
		if ( pMob->IsAlive() && !pMob->IsDying() && !pMob->IsMarkedForDeletion() )
			pMobs->AddToTail( pMob );
	}
}
