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

	CNetworkVar( float, m_flCartYaw );	// steve::Minecart::yRot (Minecraft degrees)
	CNetworkHandle( CBaseEntity, m_hRider );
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

#ifdef CLIENT_DLL
	virtual bool ShouldDraw() OVERRIDE { return true; }
	// No model, so Source would not interpolate these; they move at the snapshot rate otherwise.
	virtual bool ShouldInterpolate() OVERRIDE { return true; }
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

#ifdef CLIENT_DLL
	virtual bool ShouldDraw() OVERRIDE { return true; }
	virtual bool ShouldInterpolate() OVERRIDE { return true; }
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
class CSteveFireballEntity : public CBaseEntity
{
public:
	DECLARE_CLASS( CSteveFireballEntity, CBaseEntity );
	DECLARE_NETWORKCLASS();

	CSteveFireballEntity();
	virtual void Spawn() OVERRIDE;

#ifdef CLIENT_DLL
	virtual bool ShouldDraw() OVERRIDE { return true; }
	virtual bool ShouldInterpolate() OVERRIDE { return true; }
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
	void FireballThink();
	void FireballFrame();
	struct SteveFireballSim_t *m_pSim;
	bool m_bCrit;	// reflected by a crit-boosted Pyro: the impact is a mini-crit
#endif
};

#endif // STEVE_ENTITIES_H
