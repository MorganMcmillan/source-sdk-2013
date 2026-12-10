//========= Steve (TF2 Realms) ================================================
//
// Networked stand-ins for steve::SteveWorld's moving things. The server
// simulation (steve::PrimedTnt, steve::Minecart) is authoritative; these
// entities only carry position and a little state to clients, which draw
// them with the ported Minecraft models (steve/entity_models.h).
//
//=============================================================================
#ifndef STEVE_ENTITIES_H
#define STEVE_ENTITIES_H
#ifdef _WIN32
#pragma once
#endif

#include "steve_shared.h"

namespace steve { struct ArrowTickResult; }

#ifdef CLIENT_DLL
#define CSteveTntEntity C_SteveTntEntity
#define CSteveCartEntity C_SteveCartEntity
#define CSteveArrowEntity C_SteveArrowEntity
#define CSteveEnderPearlEntity C_SteveEnderPearlEntity
#define CSteveFireballEntity C_SteveFireballEntity
#endif

// TNTEntity
class CSteveTntEntity : public CBaseEntity
{
public:
	DECLARE_CLASS( CSteveTntEntity, CBaseEntity );
	DECLARE_NETWORKCLASS();

	CSteveTntEntity();
	virtual void Spawn() OVERRIDE;

	CNetworkVar( int, m_iFuse );
	int m_iWorldId;	// steve::PrimedTnt::id (server only)

#ifdef CLIENT_DLL
	virtual bool ShouldDraw() OVERRIDE { return true; }
	// No model, so Source would not interpolate these; they move at the snapshot rate otherwise.
	virtual bool ShouldInterpolate() OVERRIDE { return true; }
	virtual int DrawModel( int flags ) OVERRIDE;
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE;
	virtual RenderGroup_t GetRenderGroup() OVERRIDE { return RENDER_GROUP_TRANSLUCENT_ENTITY; }
	virtual void OnDataChanged( DataUpdateType_t updateType ) OVERRIDE;
	float m_flFuseReceivedTime;
	int m_iLastFuse;
#else
	virtual int UpdateTransmitState() OVERRIDE { return SetTransmitState( FL_EDICT_PVSCHECK ); }
#endif
};

// AbstractMinecartEntity (rideable cart)
class CSteveCartEntity : public CBaseEntity
{
public:
	DECLARE_CLASS( CSteveCartEntity, CBaseEntity );
	DECLARE_NETWORKCLASS();

	CSteveCartEntity();
	virtual void Spawn() OVERRIDE;
#ifdef CLIENT_DLL
	virtual ~CSteveCartEntity();
	// The cart this player is riding, if any (the client's view follows its smooth interpolated position).
	static CSteveCartEntity *RiddenBy( const C_BaseEntity *pPlayer );
	// Where the cart is drawn: interpolated, except under the local rider, whose cart is extrapolated along its
	// velocity to where the server has it now (the rail path is nearly a straight run, so this is accurate).
	Vector DrawOrigin();
	float DrawYaw();	// m_flCartYaw, or the predicted cart's
#endif

	CNetworkVar( float, m_flCartYaw );	// steve::Minecart::yRot (Minecraft degrees)
	CNetworkHandle( CBaseEntity, m_hRider );
	// The server cart's exact state after its last sim tick (Steve units, blocks/tick), so the rider's client can
	// replay Minecart::tick from it. m_flCartTickTime is when that tick ran, in server time.
	CNetworkVector( m_vecCartPos );
	CNetworkVector( m_vecCartDelta );
	CNetworkVar( float, m_flCartTickTime );
	CNetworkVar( bool, m_bCartFlipped );
	int m_iWorldId;	// steve::Minecart::id (server only)

#ifdef CLIENT_DLL
	virtual bool ShouldDraw() OVERRIDE { return true; }
	// No model, so Source would not interpolate these; they move at the snapshot rate otherwise.
	virtual bool ShouldInterpolate() OVERRIDE { return true; }
	virtual int DrawModel( int flags ) OVERRIDE;
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE;
	virtual RenderGroup_t GetRenderGroup() OVERRIDE { return RENDER_GROUP_OPAQUE_ENTITY; }
#else
	virtual int UpdateTransmitState() OVERRIDE { return SetTransmitState( FL_EDICT_PVSCHECK ); }
#endif
};

// What every flying projectile replicates so each client can fly it smoothly by itself, whatever the snapshot rate
// (the minecart does the same for its rider): its exact state after the server's last sim tick, in grid units
// (blocks, blocks per tick), and the server time of that tick (0 before the first). The client replays the
// ticks since with the same steve_core code on its own copy of the blocks (c_steve_grid.cpp SteveProjOrigin).
#define STEVE_PROJECTILE_NETVARS \
	CNetworkVector( m_vecSimPos ); \
	CNetworkVector( m_vecSimDelta ); \
	CNetworkVar( float, m_flSimTime ); \
	CNetworkVar( bool, m_bSimStopped );	/* it hit something and stays put until the server removes it */


// The shooter's client flies its own copy of a shot at once (c_steve_grid.cpp SteveClient_RunCommand), so there is
// no wait for the server's. The server's copy, when it arrives, is hidden (the twin) and the predicted one ends
// when it does.
#ifdef CLIENT_DLL
#define STEVE_PROJECTILE_CLIENT_VARS \
	bool m_bPredicted;		/* this client's own copy of its shot */ \
	bool m_bHiddenTwin;		/* the server's copy of a shot this client predicted: not drawn */ \
	bool m_bHadTwin;		/* a predicted shot whose server copy has arrived */ \
	double m_flPredictedAt;	/* Plat_FloatTime() when it was predicted */ \
	EHANDLE m_hTwin; \
	int m_nShotCmd = 0;		/* the command that fired a predicted shot */ \
	Vector m_vecShotStart = vec3_origin;	/* and where it started, in Source units */ \
	bool m_bBurstRegistered = false;	/* its burst on its shooter has been worked out */ \
	float m_flBurstAt = -1.0f;	/* seconds after it was fired that its burst is seen, or -1 */ \
	int m_iBurstKind = 0;		/* SteveEffectKind_t */ \
	Vector m_vecBurstA = vec3_origin;	/* where it bursts (the effect's vecA) */
#endif

// AbstractArrowEntity: the server steps it with steve::SteveWorld::tickArrow (steve_weapons_server.cpp);
// clients draw ArrowRenderer's model at the position and direction it carries.
class CSteveArrowEntity : public CBaseEntity
{
public:
	DECLARE_CLASS( CSteveArrowEntity, CBaseEntity );
	DECLARE_NETWORKCLASS();

	CSteveArrowEntity();
	virtual void Spawn() OVERRIDE;

	CNetworkVar( float, m_flArrowYaw );		// Minecraft degrees: atan2(motion.x, motion.z)
	CNetworkVar( float, m_flArrowPitch );	// degrees, positive = rising
	STEVE_PROJECTILE_NETVARS

#ifdef CLIENT_DLL
	virtual ~CSteveArrowEntity();
	virtual bool ShouldDraw() OVERRIDE { return !m_bHiddenTwin; }
	virtual bool ShouldInterpolate() OVERRIDE { return false; }	// flown by its own sim: ClientThink places it
	virtual void ClientThink() OVERRIDE;
	virtual void OnDataChanged( DataUpdateType_t updateType ) OVERRIDE;
	struct SteveClientSim_t *m_pClientSim;
	STEVE_PROJECTILE_CLIENT_VARS
	virtual int DrawModel( int flags ) OVERRIDE;
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE;
	virtual RenderGroup_t GetRenderGroup() OVERRIDE { return RENDER_GROUP_OPAQUE_ENTITY; }
#else
	virtual int UpdateTransmitState() OVERRIDE { return SetTransmitState( FL_EDICT_ALWAYS ); }
	// Server simulation lives in steve_weapons_server.cpp.
	virtual ~CSteveArrowEntity();
	static CSteveArrowEntity *Launch( CBasePlayer *pOwner, double x, double y, double z, double dx, double dy, double dz, bool bCrit, double flBaseDamage );
	// Shot by something other than a player (a skeleton): it never hits pShooter, pCredit gets the damage
	// and kills, and flDamageScale is TF2 damage per half-heart (0: steve_arrow_damage_scale).
	static CSteveArrowEntity *Launch( CBaseEntity *pShooter, CBasePlayer *pCredit, double x, double y, double z, double dx, double dy, double dz,
									  bool bCrit, double flBaseDamage, float flDamageScale );
	void ArrowThink();
	void ArrowFrame();
	struct SteveArrowSim_t *m_pSim;
#endif
};

// EnderPearlEntity: the server steps it with steve::SteveWorld::tickPearl (steve_weapons_server.cpp) and
// teleports the thrower where it lands; clients draw the ender pearl sprite facing the camera.
class CSteveEnderPearlEntity : public CBaseEntity
{
public:
	DECLARE_CLASS( CSteveEnderPearlEntity, CBaseEntity );
	DECLARE_NETWORKCLASS();

	CSteveEnderPearlEntity();
	virtual void Spawn() OVERRIDE;
	STEVE_PROJECTILE_NETVARS

#ifdef CLIENT_DLL
	virtual ~CSteveEnderPearlEntity();
	virtual bool ShouldDraw() OVERRIDE { return !m_bHiddenTwin; }
	virtual bool ShouldInterpolate() OVERRIDE { return false; }
	virtual void ClientThink() OVERRIDE;
	virtual void OnDataChanged( DataUpdateType_t updateType ) OVERRIDE;
	struct SteveClientSim_t *m_pClientSim;
	STEVE_PROJECTILE_CLIENT_VARS
	virtual int DrawModel( int flags ) OVERRIDE;
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE;
	virtual RenderGroup_t GetRenderGroup() OVERRIDE { return RENDER_GROUP_OPAQUE_ENTITY; }
#else
	virtual int UpdateTransmitState() OVERRIDE { return SetTransmitState( FL_EDICT_ALWAYS ); }
	virtual ~CSteveEnderPearlEntity();
	static CSteveEnderPearlEntity *Throw( CBasePlayer *pOwner );
	void PearlThink();
	void PearlFrame();
	struct StevePearlSim_t *m_pSim;
#endif
};

// FireballEntity (a ghast's fireball): the server steps it with steve::SteveWorld::tickFireball and
// explodes it on contact. Only a Pyro's airblast reflects it (Deflected), which hands it, its team
// and its explosion to the Pyro. Clients draw the fire charge sprite in its team's colour.
// What a CSteveFireballEntity is: Steve's fire charge (TF2 rocket damage), a ghast's fireball or a wither
// skull (Minecraft's: a direct hit, then a small explosion). A "dangerous" skull flies slower (inertia 0.73).
enum SteveFireballKind_t
{
	STEVE_FIREBALL_STEVE = 0,
	STEVE_FIREBALL_GHAST,
	STEVE_FIREBALL_SKULL,
	STEVE_FIREBALL_SKULL_DANGEROUS,
	STEVE_FIREBALL_WIND_CHARGE,	// Steve's wind charge: no damage but 1 half-heart on a direct hit; it bursts into a push (WindBurst)
};

class CSteveFireballEntity : public CBaseEntity
{
public:
	DECLARE_CLASS( CSteveFireballEntity, CBaseEntity );
	DECLARE_NETWORKCLASS();

	CSteveFireballEntity();
	virtual void Spawn() OVERRIDE;

	CNetworkVar( int, m_iKind );			// SteveFireballKind_t
	CNetworkVar( float, m_flSkullYaw );		// a skull's heading (Minecraft degrees), to turn its model
	CNetworkVar( float, m_flSkullPitch );
	STEVE_PROJECTILE_NETVARS
	CNetworkVector( m_vecSimPower );		// FireballState::power, which it accelerates by each tick
	CNetworkVar( float, m_flSimInertia );	// and the share of its motion it keeps

#ifdef CLIENT_DLL
	virtual ~CSteveFireballEntity();
	virtual bool ShouldDraw() OVERRIDE { return !m_bHiddenTwin; }
	virtual bool ShouldInterpolate() OVERRIDE { return false; }
	virtual void ClientThink() OVERRIDE;
	virtual void OnDataChanged( DataUpdateType_t updateType ) OVERRIDE;
	struct SteveClientSim_t *m_pClientSim;
	STEVE_PROJECTILE_CLIENT_VARS
	virtual int DrawModel( int flags ) OVERRIDE;
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE;
	virtual RenderGroup_t GetRenderGroup() OVERRIDE { return RENDER_GROUP_OPAQUE_ENTITY; }
#else
	virtual int UpdateTransmitState() OVERRIDE { return SetTransmitState( FL_EDICT_ALWAYS ); }
	virtual ~CSteveFireballEntity();
	// Airblast (CTFWeaponBase::DeflectProjectiles) finds it through FL_GRENADE and the spatial partition.
	virtual bool IsDeflectable() OVERRIDE { return true; }
	virtual void Deflected( CBaseEntity *pDeflectedBy, Vector &vecDir ) OVERRIDE;
	static CSteveFireballEntity *Launch( CBasePlayer *pOwner );
	// Steve's wind charge: from his eye along his view, flying straight (steve::windChargeLaunch).
	static CSteveFireballEntity *LaunchWindCharge( CBasePlayer *pOwner );
	void WindBurst( const steve::ArrowTickResult &result );
	// A mob's (GhastEntity, WitherEntity): from vecFrom toward vecToward (Source units), never hitting
	// pShooter, credited to pCredit (its Steve), flDamageScale TF2 damage per half-heart.
	static CSteveFireballEntity *LaunchMob( CBaseEntity *pShooter, CBasePlayer *pCredit, int iKind, const Vector &vecFrom,
											const Vector &vecToward, float flDamageScale );
	void MobImpact( const steve::ArrowTickResult &result );
	void FireballThink();
	void FireballFrame();
	struct SteveFireballSim_t *m_pSim;
	bool m_bCrit;	// a crit: Steve's own shot rolled one (TF's random crit), or a crit-boosted Pyro reflected it; the blast is DMG_CRITICAL
#endif
};

#endif // STEVE_ENTITIES_H
