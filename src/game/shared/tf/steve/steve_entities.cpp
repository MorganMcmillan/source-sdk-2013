//========= Steve (TF2 Realms) ================================================
#include "cbase.h"
#include "steve_entities.h"
#ifdef CLIENT_DLL
#include "cdll_int.h"
#include "inetchannelinfo.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

IMPLEMENT_NETWORKCLASS_ALIASED( SteveTntEntity, DT_SteveTntEntity )
BEGIN_NETWORK_TABLE( CSteveTntEntity, DT_SteveTntEntity )
#ifdef CLIENT_DLL
	RecvPropInt( RECVINFO( m_iFuse ) ),
#else
	SendPropInt( SENDINFO( m_iFuse ), 9, SPROP_UNSIGNED ),
#endif
END_NETWORK_TABLE()
LINK_ENTITY_TO_CLASS( steve_tnt, CSteveTntEntity );

IMPLEMENT_NETWORKCLASS_ALIASED( SteveCartEntity, DT_SteveCartEntity )
BEGIN_NETWORK_TABLE( CSteveCartEntity, DT_SteveCartEntity )
#ifdef CLIENT_DLL
	RecvPropFloat( RECVINFO( m_flCartYaw ) ),
	RecvPropEHandle( RECVINFO( m_hRider ) ),
	RecvPropVector( RECVINFO( m_vecCartVelocity ) ),
#else
	SendPropFloat( SENDINFO( m_flCartYaw ), 0, SPROP_NOSCALE ),
	SendPropEHandle( SENDINFO( m_hRider ) ),
	SendPropVector( SENDINFO( m_vecCartVelocity ), 0, SPROP_NOSCALE ),
#endif
END_NETWORK_TABLE()
LINK_ENTITY_TO_CLASS( steve_minecart, CSteveCartEntity );

CSteveTntEntity::CSteveTntEntity()
{
	m_iFuse = 80;
	m_iWorldId = 0;
#ifdef CLIENT_DLL
	m_flFuseReceivedTime = 0.0f;
	m_iLastFuse = -1;
#endif
}

void CSteveTntEntity::Spawn()
{
	BaseClass::Spawn();
	SetMoveType( MOVETYPE_NONE );
	SetSolid( SOLID_NONE );
	// PrimedTnt is 0.98 blocks wide and tall, feet at the origin.
	const float h = 0.49f * STEVE_BLOCK_HU;
	SetCollisionBounds( Vector( -h, -h, 0 ), Vector( h, h, 2 * h ) );
}

#ifdef CLIENT_DLL
static CUtlVector< CSteveCartEntity * > s_Carts;
#endif

CSteveCartEntity::CSteveCartEntity()
{
	m_flCartYaw = 0.0f;
	m_iWorldId = 0;
#ifdef CLIENT_DLL
	s_Carts.AddToTail( this );
#endif
}

#ifdef CLIENT_DLL
CSteveCartEntity::~CSteveCartEntity()
{
	s_Carts.FindAndFastRemove( this );
}

CSteveCartEntity *CSteveCartEntity::RiddenBy( const C_BaseEntity *pPlayer )
{
	for ( int i = 0; i < s_Carts.Count(); ++i )
		if ( s_Carts[i]->m_hRider.Get() == pPlayer )
			return s_Carts[i];
	return NULL;
}

Vector CSteveCartEntity::DrawOrigin()
{
	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	if ( !pLocal || m_hRider.Get() != pLocal )
		return GetRenderOrigin();
	// The newest snapshot's position, advanced by how old it is and how long it took to arrive.
	INetChannelInfo *pNet = engine->GetNetChannelInfo();
	const float flAhead = ( gpGlobals->curtime - GetSimulationTime() ) + ( pNet ? pNet->GetLatency( FLOW_INCOMING ) : 0.0f );
	return GetNetworkOrigin() + m_vecCartVelocity.Get() * clamp( flAhead, 0.0f, 0.25f );
}
#endif

void CSteveCartEntity::Spawn()
{
	BaseClass::Spawn();
	SetMoveType( MOVETYPE_NONE );
	SetSolid( SOLID_NONE );
	const float h = 0.49f * STEVE_BLOCK_HU;
	SetCollisionBounds( Vector( -h, -h, 0 ), Vector( h, h, 0.7f * STEVE_BLOCK_HU ) );
}

IMPLEMENT_NETWORKCLASS_ALIASED( SteveArrowEntity, DT_SteveArrowEntity )
BEGIN_NETWORK_TABLE( CSteveArrowEntity, DT_SteveArrowEntity )
#ifdef CLIENT_DLL
	RecvPropFloat( RECVINFO( m_flArrowYaw ) ),
	RecvPropFloat( RECVINFO( m_flArrowPitch ) ),
#else
	SendPropFloat( SENDINFO( m_flArrowYaw ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flArrowPitch ), 0, SPROP_NOSCALE ),
#endif
END_NETWORK_TABLE()
LINK_ENTITY_TO_CLASS( steve_arrow, CSteveArrowEntity );

CSteveArrowEntity::CSteveArrowEntity()
{
	m_flArrowYaw = 0.0f;
	m_flArrowPitch = 0.0f;
#ifdef GAME_DLL
	m_pSim = NULL;
#endif
}

void CSteveArrowEntity::Spawn()
{
	BaseClass::Spawn();
	SetMoveType( MOVETYPE_NONE );
	SetSolid( SOLID_NONE );
	const float h = 0.5f * STEVE_BLOCK_HU;
	SetCollisionBounds( Vector( -h, -h, -h ), Vector( h, h, h ) );
}

// The ender pearl and fireball carry nothing but their origin (interpolated) and team (CBaseEntity's).
IMPLEMENT_NETWORKCLASS_ALIASED( SteveEnderPearlEntity, DT_SteveEnderPearlEntity )
BEGIN_NETWORK_TABLE( CSteveEnderPearlEntity, DT_SteveEnderPearlEntity )
END_NETWORK_TABLE()
LINK_ENTITY_TO_CLASS( steve_ender_pearl, CSteveEnderPearlEntity );

CSteveEnderPearlEntity::CSteveEnderPearlEntity()
{
#ifdef GAME_DLL
	m_pSim = NULL;
#endif
}

void CSteveEnderPearlEntity::Spawn()
{
	BaseClass::Spawn();
	SetMoveType( MOVETYPE_NONE );
	SetSolid( SOLID_NONE );
	const float h = 0.125f * STEVE_BLOCK_HU;	// ThrowableEntity is 0.25 blocks across
	SetCollisionBounds( Vector( -h, -h, -h ), Vector( h, h, h ) );
}

IMPLEMENT_NETWORKCLASS_ALIASED( SteveFireballEntity, DT_SteveFireballEntity )
BEGIN_NETWORK_TABLE( CSteveFireballEntity, DT_SteveFireballEntity )
#ifdef CLIENT_DLL
	RecvPropInt( RECVINFO( m_iKind ) ),
	RecvPropFloat( RECVINFO( m_flSkullYaw ) ),
	RecvPropFloat( RECVINFO( m_flSkullPitch ) ),
#else
	SendPropInt( SENDINFO( m_iKind ), 3, SPROP_UNSIGNED ),
	SendPropFloat( SENDINFO( m_flSkullYaw ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flSkullPitch ), 0, SPROP_NOSCALE ),
#endif
END_NETWORK_TABLE()
LINK_ENTITY_TO_CLASS( steve_fireball, CSteveFireballEntity );

CSteveFireballEntity::CSteveFireballEntity()
{
	m_iKind = STEVE_FIREBALL_STEVE;
	m_flSkullYaw = m_flSkullPitch = 0.0f;
#ifdef GAME_DLL
	m_pSim = NULL;
	m_bCrit = false;
#endif
}

void CSteveFireballEntity::Spawn()
{
	BaseClass::Spawn();
	SetMoveType( MOVETYPE_NONE );
	SetSolid( SOLID_NONE );
	const float h = 0.5f * STEVE_BLOCK_HU;	// FireballEntity is 1 block across
	SetCollisionBounds( Vector( -h, -h, -h ), Vector( h, h, h ) );
#ifdef GAME_DLL
	// Not solid (it traces its own way through the world), but still in the spatial partition with
	// FL_GRENADE so that airblast's UTIL_EntitiesInSphere finds it, as it does rockets.
	AddFlag( FL_GRENADE );
	AddEFlags( EFL_USE_PARTITION_WHEN_NOT_SOLID );
	AddSolidFlags( FSOLID_NOT_SOLID );	// a solid-flag change re-registers it in the partition with the eflag
	CollisionProp()->MarkPartitionHandleDirty();
#endif
}
