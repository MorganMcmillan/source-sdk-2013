//========= Steve (TF2 Realms) ================================================
//
// Steve's mobs on the client (steve/steve_mob.h): no studio model, just the
// ported Minecraft model (steve_core's appendMobQuads), animated like
// LivingRenderer does it:
//   walking   LivingEntity.updateLimbSwing, from how fast the mob is moving
//   head      turned toward its target, at most 75 degrees off its body (BodyController)
//   arms      the networked swing and aggressive state (zombie arms up)
//   hurt      a red tint for 10 ticks after a hit, and while dying
//   dying     the 20-tick topple
//
// Mobs belong to the Steve who hatched them, like an Engineer's buildings: his
// team sees "<mob> summoned by <Steve>" and its health when looking at one
// (tf_hud_target_id.cpp), and its kills are his, with the mob's egg as the
// kill icon (d_steve_<mob>).
//
//=============================================================================
#include "cbase.h"
#include "NextBot/C_NextBot.h"
#include "steve/steve_mob.h"
#include "c_tf_player.h"
#include "model_types.h"
#include "collisionutils.h"
#include "hud.h"
#include "fmtstr.h"
#include "vgui/ILocalize.h"
#include "tier3/tier3.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern int SteveDrawMob( steve::MobType type, const steve::MobPose &pose, const Vector &vecLightPos, bool bHurt, bool bOnFire, float flAlpha = 1.0f );
extern void SteveMobArrived( C_BaseEntity *pMob, int iType );	// c_steve_grid.cpp: the Crafter's own predicted mob can go

class C_SteveMob : public C_NextBotCombatCharacter
{
public:
	DECLARE_CLASS( C_SteveMob, C_NextBotCombatCharacter );
	DECLARE_CLIENTCLASS();

	C_SteveMob();
	virtual ~C_SteveMob();

	virtual bool ShouldDraw( void ) OVERRIDE { return !IsDormant(); }	// there's no studio model to say so
	virtual bool ShouldInterpolate( void ) OVERRIDE { return true; }
	virtual int DrawModel( int flags ) OVERRIDE;
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE;
	virtual void OnDataChanged( DataUpdateType_t updateType ) OVERRIDE;
	virtual RenderGroup_t GetRenderGroup( void ) OVERRIDE { return RENDER_GROUP_TRANSLUCENT_ENTITY; }
	virtual ShadowType_t ShadowCastType( void ) OVERRIDE { return SHADOWS_NONE; }
	virtual void UpdateClientSideAnimation( void ) OVERRIDE {}
	// No model, so the base would keep it out of client traces (the target ID's ray went through it); its box is networked.
	virtual CollideType_t GetCollideType( void ) OVERRIDE { return IsSolid() ? ENTITY_SHOULD_COLLIDE : ENTITY_SHOULD_NOT_COLLIDE; }

	// Target ID, as for an Engineer's building: his team (and spies, and spectators) see whose it is and
	// its health.
	virtual bool IsVisibleToTargetID( void ) const OVERRIDE;
	virtual int GetHealth( void ) const OVERRIDE { return m_flDeathTime > 0.0f ? 0 : m_iHealth; }
	virtual int GetMaxHealth( void ) const OVERRIDE { return MAX( 1, m_iMobMaxHealth ); }
	// "<mob> summoned by <owner>".
	void GetTargetIDString( wchar_t *pszID, int nIDBytes ) const;
	bool IsWither( void ) const { return GetMobType() == steve::MobType::Wither; }

private:
	steve::MobType GetMobType( void ) const
	{
		return m_nMobType >= 0 && m_nMobType < (int)steve::MobType::Total ? (steve::MobType)m_nMobType : steve::MobType::Zombie;
	}

	int m_nMobType;
	int m_nCubeSize;	// magma cube: 4 large, 2 medium, 1 small
	bool m_bAggressive;
	float m_flSwingTime;
	float m_flHurtTime;
	float m_flDeathTime;
	float m_flStunTime;
	float m_flDrawStart;
	float m_flSwelling;
	int m_iMobMaxHealth;
	bool m_bOnFire;		// alight: Minecraft's fire is drawn on it
	bool m_bCharging;
	bool m_bBaby;		// a chicken jockey's zombie: half size
	bool m_bRiding;		// and seated on its chicken
	float m_flSpawnEnd;
	float m_flSideHeads[4];
	EHANDLE m_hTarget;

	// LivingEntity.updateLimbSwing, integrated on the client from the drawn position.
	Vector m_vecLastPos;
	float m_flLastTime;
	float m_flLimbSwing;
	float m_flLimbAmount;

public:
	int m_nDebugDraws;	// testing (steve_cl_mobs)
};

IMPLEMENT_CLIENTCLASS_DT( C_SteveMob, DT_SteveMob, CSteveMob )
	RecvPropInt( RECVINFO( m_nMobType ) ),
	RecvPropInt( RECVINFO( m_nCubeSize ) ),
	RecvPropBool( RECVINFO( m_bAggressive ) ),
	RecvPropFloat( RECVINFO( m_flSwingTime ) ),
	RecvPropFloat( RECVINFO( m_flHurtTime ) ),
	RecvPropFloat( RECVINFO( m_flDeathTime ) ),
	RecvPropFloat( RECVINFO( m_flStunTime ) ),
	RecvPropFloat( RECVINFO( m_flDrawStart ) ),
	RecvPropFloat( RECVINFO( m_flSwelling ) ),
	RecvPropInt( RECVINFO( m_iHealth ) ),
	RecvPropInt( RECVINFO( m_iMobMaxHealth ) ),
	RecvPropBool( RECVINFO( m_bOnFire ) ),
	RecvPropBool( RECVINFO( m_bCharging ) ),
	RecvPropBool( RECVINFO( m_bBaby ) ),
	RecvPropBool( RECVINFO( m_bRiding ) ),
	RecvPropFloat( RECVINFO( m_flSpawnEnd ) ),
	RecvPropArray3( RECVINFO_ARRAY( m_flSideHeads ), RecvPropFloat( RECVINFO( m_flSideHeads[0] ) ) ),
	RecvPropEHandle( RECVINFO( m_hTarget ) ),
END_RECV_TABLE()

static CUtlVector< C_SteveMob * > s_ClientMobs;

// The nearest mob (by its box) that the segment hits before flBest, as a fraction of it: a projectile this client flies
// stops at it, as the server's does (steve_grid_server.cpp playerClip). iHit is the mob's entity index.
bool SteveClientMobClip( const Vector &start, const Vector &delta, int ignoreIndex, float &flBest, int &iHit )
{
	bool bHit = false;
	for ( int i = 0; i < s_ClientMobs.Count(); ++i )
	{
		C_SteveMob *pMob = s_ClientMobs[i];
		if ( pMob->IsDormant() || pMob->GetHealth() <= 0 || pMob->entindex() == ignoreIndex )
			continue;
		CBaseTrace tr;
		if ( IntersectRayWithBox( start, delta, pMob->GetAbsOrigin() + pMob->WorldAlignMins(), pMob->GetAbsOrigin() + pMob->WorldAlignMaxs(), 0.0f, &tr ) && tr.fraction < flBest )
		{
			flBest = tr.fraction;
			iHit = pMob->entindex();
			bHit = true;
		}
	}
	return bHit;
}

C_SteveMob::~C_SteveMob()
{
	s_ClientMobs.FindAndFastRemove( this );
}

C_SteveMob::C_SteveMob()
{
	s_ClientMobs.AddToTail( this );
	m_nMobType = 0;
	m_nCubeSize = steve::kMagmaCubeLargeSize;
	m_bAggressive = false;
	m_flSwingTime = m_flHurtTime = m_flDeathTime = m_flStunTime = m_flDrawStart = m_flSwelling = 0.0f;
	m_iMobMaxHealth = 0;
	m_bCharging = false;
	m_bBaby = m_bRiding = m_bOnFire = false;
	m_flSpawnEnd = 0.0f;
	for ( int i = 0; i < 4; ++i )
		m_flSideHeads[i] = 0.0f;
	m_vecLastPos = vec3_origin;
	m_flLastTime = -1.0f;
	m_flLimbSwing = m_flLimbAmount = 0.0f;
	m_nDebugDraws = 0;
}

bool C_SteveMob::IsVisibleToTargetID( void ) const
{
	C_TFPlayer *pLocal = C_TFPlayer::GetLocalTFPlayer();
	if ( !pLocal )
		return false;
	return pLocal->GetTeamNumber() == TEAM_SPECTATOR || pLocal->IsPlayerClass( TF_CLASS_SPY ) ||
		   pLocal->InSameDisguisedTeam( const_cast< C_SteveMob * >( this ) );
}

void C_SteveMob::GetTargetIDString( wchar_t *pszID, int nIDBytes ) const
{
	pszID[0] = L'\0';
	const wchar_t *pszMob = g_pVGuiLocalize->Find( CFmtStr( "#Steve_Mob_%s", steve::mobStats( GetMobType() ).name ) );
	if ( !pszMob )
		pszMob = L"";
	wchar_t wszOwner[ MAX_PLAYER_NAME_LENGTH ];
	wszOwner[0] = L'\0';
	C_BasePlayer *pOwner = ToBasePlayer( GetOwnerEntity() );
	if ( pOwner )
		g_pVGuiLocalize->ConvertANSIToUnicode( pOwner->GetPlayerName(), wszOwner, sizeof( wszOwner ) );
	const wchar_t *pszFormat = g_pVGuiLocalize->Find( "#Steve_Mob_TargetID" );
	if ( pszFormat )
		g_pVGuiLocalize->ConstructString( pszID, nIDBytes, pszFormat, 2, pszMob, wszOwner );
}

bool IsSteveMob( C_BaseEntity *pEnt )
{
	return dynamic_cast< C_SteveMob * >( pEnt ) != NULL;
}

// For hud_steve.cpp's boss bars: the n-th live Wither (any team) in the entity list, or false past the last.
bool SteveWitherBar( int n, int &iTeam, float &flFraction, bool &bOwned, char *pszOwner, int nOwner )
{
	for ( C_BaseEntity *pEnt = ClientEntityList().FirstBaseEntity(); pEnt; pEnt = ClientEntityList().NextBaseEntity( pEnt ) )
	{
		C_SteveMob *pMob = dynamic_cast< C_SteveMob * >( pEnt );
		if ( !pMob || !pMob->IsWither() || pMob->GetHealth() <= 0 || pMob->IsDormant() )
			continue;
		if ( n-- > 0 )
			continue;
		iTeam = pMob->GetTeamNumber();
		C_BasePlayer *pOwner = ToBasePlayer( pMob->GetOwnerEntity() );
		V_strncpy( pszOwner, pOwner ? pOwner->GetPlayerName() : "", nOwner );
		bOwned = pMob->GetOwnerEntity() && pMob->GetOwnerEntity() == C_BasePlayer::GetLocalPlayer() && pMob->GetTeamNumber() == pMob->GetOwnerEntity()->GetTeamNumber();
		flFraction = Clamp( (float)pMob->GetHealth() / (float)pMob->GetMaxHealth(), 0.0f, 1.0f );
		return true;
	}
	return false;
}

// For tf_hud_target_id.cpp: the ID line and health when the target is one of Steve's mobs.
bool SteveMobTargetID( C_BaseEntity *pEnt, wchar_t *pszID, int nIDBytes, float &flHealth, float &flMaxHealth )
{
	C_SteveMob *pMob = dynamic_cast< C_SteveMob * >( pEnt );
	if ( !pMob )
		return false;
	pMob->GetTargetIDString( pszID, nIDBytes );
	flHealth = (float)pMob->GetHealth();
	flMaxHealth = (float)pMob->GetMaxHealth();
	return true;
}

// For tf_hud_deathnotice.cpp: the name of a mob from an "object_destroyed" event's objecttype
// (STEVE_MOB_OBJECTTYPE_BASE + its steve::MobType), or false if it isn't one.
bool SteveMobObjectName( int iObjectType, char *pszName, int nSize )
{
	const int iMob = iObjectType - STEVE_MOB_OBJECTTYPE_BASE;
	if ( iMob < 0 || iMob >= (int)steve::MobType::Count )
		return false;
	const char *pszToken = CFmtStr( "#Steve_Mob_%s", steve::mobStats( (steve::MobType)iMob ).name );
	const wchar_t *pszLocalized = g_pVGuiLocalize->Find( pszToken );
	if ( pszLocalized )
		g_pVGuiLocalize->ConvertUnicodeToANSI( pszLocalized, pszName, nSize );
	else
		V_strncpy( pszName, steve::mobStats( (steve::MobType)iMob ).name, nSize );
	return true;
}

//-----------------------------------------------------------------------------
// Kill icons: a mob's kills show its spawn egg (d_steve_<mob>; dneg_ when you're in it), as a
// sentry's show the sentry. The kill feed names the mob (it's the inflictor: its bite, a skeleton's
// arrow, a creeper's blast).
//-----------------------------------------------------------------------------
class CSteveMobKillIcons : public CAutoGameSystem
{
public:
	CSteveMobKillIcons() : CAutoGameSystem( "CSteveMobKillIcons" ) {}

	virtual void LevelInitPostEntity() OVERRIDE
	{
		for ( int i = 0; i < (int)steve::MobType::Count; ++i )
		{
			const char *pszName = steve::mobStats( (steve::MobType)i ).name;
			const char *pszPrefixes[] = { "d_", "dneg_" };
			for ( int p = 0; p < ARRAYSIZE( pszPrefixes ); ++p )
			{
				CHudTexture tex;
				V_sprintf_safe( tex.szShortName, "%ssteve_%s", pszPrefixes[p], pszName );
				// The wither's icon is what summons it.
				if ( (steve::MobType)i == steve::MobType::Wither )
					V_strcpy_safe( tex.szTextureFile, "vgui/steve/items/wither_summon" );
				else
					V_sprintf_safe( tex.szTextureFile, "vgui/steve/items/%s_spawn_egg", pszName );
				tex.bRenderUsingFont = false;
				// The icon is the whole texture, whatever size this Minecraft version's is (the wither's was a 64x64
				// drawing before 1.21.5 and is a 16x16 egg since; a rectangle larger than the texture tiles it).
				IMaterial *pMaterial = materials->FindMaterial( tex.szTextureFile, TEXTURE_GROUP_VGUI );
				const bool bFound = pMaterial && !pMaterial->IsErrorMaterial();
				tex.rc.left = 0;
				tex.rc.top = 0;
				tex.rc.right = bFound ? pMaterial->GetMappingWidth() : 16;
				tex.rc.bottom = bFound ? pMaterial->GetMappingHeight() : 16;
				DevMsg( "steve: kill icon %s is %dx%d%s\n", tex.szShortName, tex.rc.right, tex.rc.bottom, bFound ? "" : " (texture not found)" );
				gHUD.AddSearchableHudIconToList( tex );
			}
		}
	}
};
static CSteveMobKillIcons s_SteveMobKillIcons;

void C_SteveMob::OnDataChanged( DataUpdateType_t updateType )
{
	BaseClass::OnDataChanged( updateType );
	if ( updateType == DATA_UPDATE_CREATED )
		SteveMobArrived( this, m_nMobType );
}

void C_SteveMob::GetRenderBounds( Vector &mins, Vector &maxs )
{
	SteveMobBounds( GetMobType(), mins, maxs, m_nCubeSize );
	// The ghast's tentacles hang about its height below its box.
	if ( GetMobType() == steve::MobType::Ghast )
		mins.z = -maxs.z;
	// Arms held out in front, and the body lying down after death.
	const float flReach = MAX( maxs.z, STEVE_BLOCK_HU );
	mins.x = MIN( mins.x, -flReach );
	mins.y = MIN( mins.y, -flReach );
	maxs.x = MAX( maxs.x, flReach );
	maxs.y = MAX( maxs.y, flReach );
}

int C_SteveMob::DrawModel( int flags )
{
	if ( !( flags & STUDIO_RENDER ) && !( flags & STUDIO_TRANSPARENCY ) )
		return 0;

	++m_nDebugDraws;
	const float flNow = gpGlobals->curtime;
	const Vector vecOrigin = GetRenderOrigin();
	const bool bDead = m_flDeathTime > 0.0f;

	// Walk cycle, as for Steve (SteveDrawPlayerModel): the swing advances with the distance moved.
	if ( m_flLastTime < 0.0f )
	{
		m_vecLastPos = vecOrigin;
		m_flLastTime = flNow;
	}
	const float flDt = clamp( flNow - m_flLastTime, 0.0f, 0.1f );
	if ( flDt > 0.0f )
	{
		const float flBlocksPerTick = bDead ? 0.0f : ( vecOrigin - m_vecLastPos ).Length2D() / STEVE_BLOCK_HU / flDt * STEVE_TICK_INTERVAL;
		const float flTarget = MIN( flBlocksPerTick * 4.0f, 1.0f );
		m_flLimbAmount += ( flTarget - m_flLimbAmount ) * MIN( 1.0f, flDt / STEVE_TICK_INTERVAL * 0.4f );
		m_flLimbSwing += m_flLimbAmount * ( flDt / STEVE_TICK_INTERVAL );
	}
	m_vecLastPos = vecOrigin;
	m_flLastTime = flNow;

	const steve::MobStats stats = steve::mobStatsFor( GetMobType(), m_nCubeSize );
	steve::MobPose pose;
	pose.cubeSize = m_nCubeSize;
	pose.position = SourceToSteve( vecOrigin );
	const float flBodyYaw = GetRenderAngles().y;
	pose.bodyYaw = -90.0f - flBodyYaw;	// Source yaw to Minecraft yaw
	pose.limbSwing = m_flLimbSwing;
	pose.limbSwingAmount = m_flLimbAmount;
	pose.ageInTicks = flNow / STEVE_TICK_INTERVAL;
	pose.aggressive = m_bAggressive;
	pose.team = SteveTeamColor( GetTeamNumber() );

	// LookControl: the head turns toward the target, within 75 degrees of the body.
	C_BaseEntity *pTarget = m_hTarget.Get();
	if ( pTarget && !bDead )
	{
		const Vector vecEye = vecOrigin + Vector( 0, 0, stats.eyeHeight * STEVE_BLOCK_HU );
		QAngle angLook;
		VectorAngles( pTarget->WorldSpaceCenter() - vecEye, angLook );
		pose.headYaw = clamp( -AngleNormalize( angLook.y - flBodyYaw ), -stats.maxHeadYaw, stats.maxHeadYaw );
		pose.headPitch = clamp( AngleNormalize( angLook.x ), -40.0f, 40.0f );
	}

	// The ravager's counters, run down on the client as RavagerEntity.aiStep does: the bite (10 ticks from
	// when it bit), the stun (40 ticks), then the roar (20 ticks).
	if ( GetMobType() == steve::MobType::Ravager )
	{
		if ( m_flSwingTime > 0.0f && !bDead )
		{
			const float flBite = steve::RavagerBrain::kAttackTicks - ( flNow - m_flSwingTime ) / STEVE_TICK_INTERVAL;
			pose.attackTicks = flBite > 0.0f && flBite <= steve::RavagerBrain::kAttackTicks ? flBite : 0.0f;
		}
		if ( m_flStunTime > 0.0f && !bDead )
		{
			const float flTicks = ( flNow - m_flStunTime ) / STEVE_TICK_INTERVAL;
			const float flStun = steve::RavagerBrain::kStunTicks, flRoar = steve::RavagerBrain::kRoarTicks;
			if ( flTicks >= 0.0f && flTicks < flStun )
				pose.stunnedTicks = flStun - flTicks;
			else if ( flTicks >= flStun && flTicks < flStun + flRoar )
				pose.roarTicks = flStun + flRoar - flTicks;
		}
		// Stunned, its head hangs; the target isn't looked at.
		if ( pose.stunnedTicks > 0.0f )
			pose.headYaw = pose.headPitch = 0.0f;
	}
	// LivingEntity.swing: a 6-tick arm swing from when the server swung.
	else if ( m_flSwingTime > 0.0f )
	{
		const float flSwing = ( flNow - m_flSwingTime ) / ( 6.0f * STEVE_TICK_INTERVAL );
		pose.attackAnim = flSwing >= 0.0f && flSwing < 1.0f ? flSwing : 0.0f;
	}
	if ( bDead )
		pose.deathTicks = ( flNow - m_flDeathTime ) / STEVE_TICK_INTERVAL;
	// The skeleton's draw (the bow's pulling sprites) and the creeper's swell.
	if ( m_flDrawStart > 0.0f && !bDead )
		pose.drawTicks = MAX( 0.0f, ( flNow - m_flDrawStart ) / STEVE_TICK_INTERVAL );
	pose.swelling = m_flSwelling;
	// The ghast's charging face; the wither growing as it spawns, its shield at half health, its side heads.
	pose.charging = m_bCharging;
	pose.baby = m_bBaby;
	pose.riding = m_bRiding;
	if ( m_flSpawnEnd > 0.0f )
		pose.invulnerableTicks = MAX( 0.0f, ( m_flSpawnEnd - flNow ) / STEVE_TICK_INTERVAL );
	pose.powered = GetMobType() == steve::MobType::Wither && !bDead && GetHealth() <= GetMaxHealth() / 2;
	for ( int i = 0; i < 2; ++i )
	{
		pose.sideHeadYaw[i] = m_flSideHeads[i * 2];
		pose.sideHeadPitch[i] = m_flSideHeads[i * 2 + 1];
	}

	const bool bHurt = bDead || ( m_flHurtTime > 0.0f && flNow - m_flHurtTime < steve::kMobHurtTicks * STEVE_TICK_INTERVAL );
	return SteveDrawMob( GetMobType(), pose, vecOrigin + Vector( 0, 0, stats.height * 0.5f * STEVE_BLOCK_HU ), bHurt, m_bOnFire && !bDead );
}

// Testing: the mobs this client knows about, and whether they're being drawn.
CON_COMMAND( steve_cl_mobs, "List Steve's mobs on the client." )
{
	for ( C_BaseEntity *pEnt = ClientEntityList().FirstBaseEntity(); pEnt; pEnt = ClientEntityList().NextBaseEntity( pEnt ) )
	{
		C_SteveMob *pMob = dynamic_cast< C_SteveMob * >( pEnt );
		if ( !pMob )
			continue;
		const Vector &v = pMob->GetRenderOrigin();
		Msg( "steve_cl_mobs: #%d team %d at (%.0f %.0f %.0f) dormant %d shoulddraw %d draws %d renderhandle %d\n", pMob->entindex(), pMob->GetTeamNumber(),
			v.x, v.y, v.z, pMob->IsDormant() ? 1 : 0, pMob->ShouldDraw() ? 1 : 0, pMob->m_nDebugDraws, (int)pMob->RenderHandle() );
	}
}
