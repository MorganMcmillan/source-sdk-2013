//========= Steve (TF2 Realms) ================================================
#include "cbase.h"
#include "steve_entities.h"
#ifdef CLIENT_DLL
#include "cdll_int.h"
#include "inetchannelinfo.h"
#include "steve_grid.h"
#include "tier0/valve_minmax_off.h"
#include "steve/world.h"
#include "tier0/valve_minmax_on.h"
extern ConVar steve_cart_speed;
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
	RecvPropVector( RECVINFO( m_vecCartPos ) ),
	RecvPropVector( RECVINFO( m_vecCartDelta ) ),
	RecvPropFloat( RECVINFO( m_flCartTickTime ) ),
	RecvPropBool( RECVINFO( m_bCartFlipped ) ),
#else
	SendPropFloat( SENDINFO( m_flCartYaw ), 0, SPROP_NOSCALE ),
	SendPropEHandle( SENDINFO( m_hRider ) ),
	SendPropVector( SENDINFO( m_vecCartPos ), 0, SPROP_NOSCALE ),
	SendPropVector( SENDINFO( m_vecCartDelta ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flCartTickTime ), 0, SPROP_NOSCALE ),
	SendPropBool( SENDINFO( m_bCartFlipped ) ),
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
	m_flCartTickTime = 0.0f;
	m_bCartFlipped = false;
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


// The local rider's cart runs on this client with Minecraft's own minecart logic (Minecart::tick on the client's
// copy of the blocks), so it takes corners exactly as the server does instead of being extrapolated past them.
// Every snapshot restarts it from the server's exact state after its last sim tick and replays the ticks since
// (ticks are deterministic, so when the two agree the replay lands where the client already was), which means
// there is no drift to detect: knockback or a broken rail simply shows up in the next snapshot's state.
struct SteveCartPrediction_t
{
	EHANDLE hCart;
	steve::Minecart cart;
	steve::Vec3d prev, cur;	// the last two ticks, drawn in between as the server smooths its carts
	float flAccum;
	float flLastTime;
	float flSeedTickTime;	// m_flCartTickTime of the snapshot it was last restarted from
	int nLastFrame;
	bool bValid;
};
static SteveCartPrediction_t s_CartPrediction;

static void SteveTickPredictedCart( SteveCartPrediction_t &p, steve::SteveWorld &world )
{
	p.cart.setSpeedCapOnRail( steve_cart_speed.GetFloat() );
	p.cart.setRailSpeed( steve_cart_speed.GetFloat() );
	p.cart.tick( world );
	p.prev = p.cur;
	p.cur = p.cart.pos;
}

static bool StevePredictCart( C_SteveCartEntity *pCart )
{
	SteveCartPrediction_t &p = s_CartPrediction;
	C_SteveGrid *pGrid = C_SteveGrid::Get();
	if ( !pGrid )
		return false;
	if ( p.nLastFrame == gpGlobals->framecount && p.hCart.Get() == pCart )
		return p.bValid;
	p.nLastFrame = gpGlobals->framecount;

	if ( !p.bValid || p.hCart.Get() != pCart || pCart->m_flCartTickTime != p.flSeedTickTime )
	{
		p.hCart = pCart;
		p.flSeedTickTime = pCart->m_flCartTickTime;
		p.cart = steve::Minecart();
		const Vector &pos = pCart->m_vecCartPos.Get(), &delta = pCart->m_vecCartDelta.Get();
		p.cart.pos = steve::Vec3d{ pos.x, pos.y, pos.z };
		p.cart.delta = steve::Vec3d{ delta.x, delta.y, delta.z };
		p.cart.setYaw( pCart->m_flCartYaw, pCart->m_bCartFlipped );
		p.cart.hasRider = true;
		p.prev = p.cur = p.cart.pos;
		p.bValid = true;

		// Catch up to where the server is now: its clock reads about our time plus what the packet took.
		INetChannelInfo *pNet = engine->GetNetChannelInfo();
		const float flElapsed = clamp( gpGlobals->curtime + ( pNet ? pNet->GetLatency( FLOW_INCOMING ) : 0.0f ) - p.flSeedTickTime, 0.0f, 0.5f );
		const int nTicks = (int)( flElapsed / STEVE_TICK_INTERVAL );
		p.flAccum = flElapsed - nTicks * STEVE_TICK_INTERVAL;
		p.flLastTime = gpGlobals->curtime;
		for ( int i = 0; i < nTicks && !p.cart.removed; ++i )
			SteveTickPredictedCart( p, pGrid->ClientWorld() );
	}
	else
	{
		p.flAccum += clamp( gpGlobals->curtime - p.flLastTime, 0.0f, 0.25f );
		p.flLastTime = gpGlobals->curtime;
		while ( p.flAccum >= STEVE_TICK_INTERVAL && !p.cart.removed )
		{
			p.flAccum -= STEVE_TICK_INTERVAL;
			SteveTickPredictedCart( p, pGrid->ClientWorld() );
		}
	}
	if ( p.cart.removed )
		p.bValid = false;	// off the rails: the server despawns it, so fall back to its snapshots
	return p.bValid;
}

Vector CSteveCartEntity::DrawOrigin()
{
	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	if ( !pLocal || m_hRider.Get() != pLocal || !StevePredictCart( this ) )
		return GetRenderOrigin();
	const SteveCartPrediction_t &p = s_CartPrediction;
	const double f = p.flAccum / STEVE_TICK_INTERVAL;
	return SteveToSource( steve::Vec3d{ p.prev.x + ( p.cur.x - p.prev.x ) * f, p.prev.y + ( p.cur.y - p.prev.y ) * f, p.prev.z + ( p.cur.z - p.prev.z ) * f } );
}

float CSteveCartEntity::DrawYaw()
{
	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	if ( !pLocal || m_hRider.Get() != pLocal || !StevePredictCart( this ) )
		return m_flCartYaw;
	return s_CartPrediction.cart.yRot;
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
	RecvPropVector( RECVINFO( m_vecSimPos ) ),
	RecvPropVector( RECVINFO( m_vecSimDelta ) ),
	RecvPropFloat( RECVINFO( m_flSimTime ) ),
	RecvPropBool( RECVINFO( m_bSimStopped ) ),
#else
	SendPropFloat( SENDINFO( m_flArrowYaw ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flArrowPitch ), 0, SPROP_NOSCALE ),
	SendPropVector( SENDINFO( m_vecSimPos ), 0, SPROP_NOSCALE ),
	SendPropVector( SENDINFO( m_vecSimDelta ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flSimTime ), 0, SPROP_NOSCALE ),
	SendPropBool( SENDINFO( m_bSimStopped ) ),
#endif
END_NETWORK_TABLE()
LINK_ENTITY_TO_CLASS( steve_arrow, CSteveArrowEntity );

CSteveArrowEntity::CSteveArrowEntity()
{
	m_flArrowYaw = 0.0f;
	m_flArrowPitch = 0.0f;
	m_flSimTime = 0.0f;
	m_bSimStopped = false;
#ifdef GAME_DLL
	m_pSim = NULL;
#else
	m_pClientSim = NULL;
	m_bPredicted = m_bHiddenTwin = m_bHadTwin = false;
	m_flPredictedAt = 0.0;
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
#ifdef CLIENT_DLL
	RecvPropVector( RECVINFO( m_vecSimPos ) ),
	RecvPropVector( RECVINFO( m_vecSimDelta ) ),
	RecvPropFloat( RECVINFO( m_flSimTime ) ),
	RecvPropBool( RECVINFO( m_bSimStopped ) ),
#else
	SendPropVector( SENDINFO( m_vecSimPos ), 0, SPROP_NOSCALE ),
	SendPropVector( SENDINFO( m_vecSimDelta ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flSimTime ), 0, SPROP_NOSCALE ),
	SendPropBool( SENDINFO( m_bSimStopped ) ),
#endif
END_NETWORK_TABLE()
LINK_ENTITY_TO_CLASS( steve_ender_pearl, CSteveEnderPearlEntity );

CSteveEnderPearlEntity::CSteveEnderPearlEntity()
{
	m_flSimTime = 0.0f;
	m_bSimStopped = false;
#ifdef GAME_DLL
	m_pSim = NULL;
#else
	m_pClientSim = NULL;
	m_bPredicted = m_bHiddenTwin = m_bHadTwin = false;
	m_flPredictedAt = 0.0;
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
	RecvPropVector( RECVINFO( m_vecSimPos ) ),
	RecvPropVector( RECVINFO( m_vecSimDelta ) ),
	RecvPropFloat( RECVINFO( m_flSimTime ) ),
	RecvPropBool( RECVINFO( m_bSimStopped ) ),
	RecvPropVector( RECVINFO( m_vecSimPower ) ),
	RecvPropFloat( RECVINFO( m_flSimInertia ) ),
#else
	SendPropInt( SENDINFO( m_iKind ), 3, SPROP_UNSIGNED ),
	SendPropFloat( SENDINFO( m_flSkullYaw ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flSkullPitch ), 0, SPROP_NOSCALE ),
	SendPropVector( SENDINFO( m_vecSimPos ), 0, SPROP_NOSCALE ),
	SendPropVector( SENDINFO( m_vecSimDelta ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flSimTime ), 0, SPROP_NOSCALE ),
	SendPropBool( SENDINFO( m_bSimStopped ) ),
	SendPropVector( SENDINFO( m_vecSimPower ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_flSimInertia ), 0, SPROP_NOSCALE ),
#endif
END_NETWORK_TABLE()
LINK_ENTITY_TO_CLASS( steve_fireball, CSteveFireballEntity );

CSteveFireballEntity::CSteveFireballEntity()
{
	m_iKind = STEVE_FIREBALL_STEVE;
	m_flSkullYaw = m_flSkullPitch = 0.0f;
	m_flSimTime = 0.0f;
	m_bSimStopped = false;
	m_flSimInertia = 0.95f;
#ifdef GAME_DLL
	m_pSim = NULL;
	m_bCrit = false;
#else
	m_pClientSim = NULL;
	m_bPredicted = m_bHiddenTwin = m_bHadTwin = false;
	m_flPredictedAt = 0.0;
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
