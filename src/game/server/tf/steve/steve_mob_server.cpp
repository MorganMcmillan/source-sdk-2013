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
#include "steve/steve_shots.h"
#include "steve/steve_grid.h"
#include "steve/steve_entities.h"
#include "tier0/valve_minmax_off.h"
#include "steve/world.h"
#include "tier0/valve_minmax_on.h"
#include "tf_player.h"
#include "tf_gamerules.h"
#include "tf_weaponbase.h"
#include "GameEventListener.h"
#include "nav_mesh/tf_nav_area.h"
#include "nav_pathfind.h"
#include "func_respawnroom.h"
#include "func_no_build.h"
#include "world.h"
#include "collisionutils.h"
#include "trains.h"
#include "NextBot.h"
#include "NextBotBehavior.h"
#include "NextBotGroundLocomotion.h"
#include "NextBotBodyInterface.h"
#include "Path/NextBotPathFollow.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

ConVar steve_mob_speed_scale("steve_mob_speed_scale", "1", FCVAR_NOTIFY, "Scale on mobs' Minecraft walking speed (a zombie walks about 112 Hammer units a second).");
ConVar steve_mob_burn_time("steve_mob_burn_time", "8", FCVAR_NOTIFY, "Seconds a mob burns after a Pyro's flames or a flare, or fire, sets it alight (Minecraft: 8).");
ConVar steve_mob_burn_damage("steve_mob_burn_damage", "1", FCVAR_NOTIFY, "Half-hearts a burning mob loses each second (Minecraft: 1).");
ConVar steve_mob_spawn_ai_delay("steve_mob_spawn_ai_delay", "1", FCVAR_NOTIFY, "Seconds a newly placed mob's AI stays off.");
ConVar steve_mob_max("steve_mob_max", "32", FCVAR_NOTIFY, "Most of Steve's mobs alive on the server at once; spawning past it removes the oldest.");
ConVar steve_mob_knockback_scale("steve_mob_knockback_scale", "0.5", FCVAR_NOTIFY, "Scale on the knockback a mob's hit gives (Minecraft's LivingEntity.knockback, strength 0.4).");
ConVar steve_mob_zombie_damage_scale("steve_mob_zombie_damage_scale", "1", FCVAR_NOTIFY, "Scale on a zombie's hit (Minecraft's 3 half-hearts, scaled like Steve's hearts: 24).");
ConVar steve_mob_skeleton_damage_scale("steve_mob_skeleton_damage_scale", "1", FCVAR_NOTIFY, "Scale on a skeleton's arrows (Minecraft's 3-4 half-hearts at full draw, scaled like Steve's hearts).");
ConVar steve_mob_wither_skeleton_damage_scale("steve_mob_wither_skeleton_damage_scale", "1", FCVAR_NOTIFY, "Scale on a wither skeleton's sword (8 half-hearts with its stone sword: 64) and its Wither bleed.");
ConVar steve_mob_creeper_damage_scale("steve_mob_creeper_damage_scale", "1", FCVAR_NOTIFY, "Scale on a creeper's explosion (up to 43 half-hearts point blank: 344).");
ConVar steve_mob_vindicator_damage_scale("steve_mob_vindicator_damage_scale", "1", FCVAR_NOTIFY, "Scale on a vindicator's axe (13 half-hearts with its iron axe: 104).");
ConVar steve_mob_ghast_damage_scale("steve_mob_ghast_damage_scale", "1", FCVAR_NOTIFY, "Scale on a ghast's fireball (6 half-hearts on a direct hit: 48, and its small explosion).");
ConVar steve_mob_wither_damage_scale("steve_mob_wither_damage_scale", "1", FCVAR_NOTIFY, "Scale on the wither's skulls (8 half-hearts on a hit: 64, Wither, and their explosion) and its spawn blast.");
ConVar steve_mob_enderman_damage_scale("steve_mob_enderman_damage_scale", "1", FCVAR_NOTIFY, "Scale on an enderman's hit (7 half-hearts: 56).");
ConVar steve_mob_magma_cube_damage_scale("steve_mob_magma_cube_damage_scale", "1", FCVAR_NOTIFY, "Scale on a magma cube's touch (size + 2 half-hearts: 48 for the large one, 32 and 24 for the pieces).");
ConVar steve_mob_piglin_brute_damage_scale("steve_mob_piglin_brute_damage_scale", "1", FCVAR_NOTIFY, "Scale on a piglin brute's golden axe (13 half-hearts: 104).");
ConVar steve_mob_enderman_teleport_range("steve_mob_enderman_teleport_range", "32", FCVAR_NOTIFY, "How far (blocks, over the nav mesh) an enderman teleports to dodge a projectile (Minecraft: 32).");
ConVar steve_mob_creeper_fuse_speed("steve_mob_creeper_fuse_speed", "2", FCVAR_NOTIFY, "Creeper fuse speed multiplier (whole number; 1 = Minecraft's 30-tick fuse, 2 = twice as fast).", true, 1, true, 30);
ConVar steve_mob_ghast_fire_rate("steve_mob_ghast_fire_rate", "2", FCVAR_NOTIFY, "Ghast fireball rate multiplier (whole number; 1 = Minecraft's shot every 60 ticks, 2 = twice as often).", true, 1, true, 20);
ConVar steve_mob_skeleton_fire_rate("steve_mob_skeleton_fire_rate", "1", FCVAR_NOTIFY, "Skeleton fire rate multiplier: divides the wait between a shot and the next draw (13 ticks at 1; 2 = about twice as often).", true, 0.1f, true, 13);
extern ConVar steve_mob_max_hull_height, steve_mob_max_hull, steve_mob_spawn_reach; // steve_grid.cpp: shared, so the client can place the mob it shows at once
ConVar steve_mob_ravager_damage_scale("steve_mob_ravager_damage_scale", "1", FCVAR_NOTIFY, "Scale on a ravager's bite (12 half-hearts: 96) and roar (6: 48).");
ConVar steve_mob_roar_knockback_max("steve_mob_roar_knockback_max", "1.5", FCVAR_NOTIFY, "Cap on the ravager's strongKnockback, in blocks per tick (it's 4 / distance squared, unbounded up close).");

// Each mob's damage scale (steve::MobType order); NULL until the mob is added.
static ConVar *s_pMobDamageScales[(int)steve::MobType::Total] = {&steve_mob_zombie_damage_scale, &steve_mob_skeleton_damage_scale,
																 &steve_mob_wither_skeleton_damage_scale, &steve_mob_creeper_damage_scale, &steve_mob_vindicator_damage_scale, &steve_mob_ravager_damage_scale,
																 &steve_mob_ghast_damage_scale, &steve_mob_wither_damage_scale, &steve_mob_enderman_damage_scale,
																 &steve_mob_magma_cube_damage_scale, &steve_mob_piglin_brute_damage_scale};

// The sounds each mob has (Steve.entity.<mob>.<event>, extract_minecraft_assets.py's SOUND_EVENTS).
static const char *SteveMobSoundEvents(steve::MobType type)
{
	switch (type)
	{
	case steve::MobType::Zombie:
		return " ambient hurt death step ";
	case steve::MobType::Skeleton:
		return " ambient hurt death step shoot ";
	case steve::MobType::WitherSkeleton:
		return " ambient hurt death step ";
	case steve::MobType::Creeper:
		return " hurt death primed ";
	case steve::MobType::Vindicator:
		return " ambient hurt death ";
	case steve::MobType::Ravager:
		return " ambient hurt death step attack stunned roar ";
	case steve::MobType::Ghast:
		return " ambient hurt death warn shoot ";
	case steve::MobType::Wither:
		return " ambient hurt death shoot spawn break_block ";
	case steve::MobType::Chicken:
		return " ambient hurt death step ";
	case steve::MobType::Enderman:
		return " ambient hurt death scream teleport ";
	case steve::MobType::MagmaCube:
		return " hurt hurt_small death death_small squish squish_small jump ";
	case steve::MobType::PiglinBrute:
		return " ambient hurt death step ";
	default:
		return " ";
	}
}

static bool SteveMobHasSound(steve::MobType type, const char *pszEvent)
{
	return V_strstr(SteveMobSoundEvents(type), CFmtStr(" %s ", pszEvent)) != NULL;
}
static float SteveMobDamageScale(steve::MobType type)
{
	const ConVar *pVar = s_pMobDamageScales[(int)type];
	return pVar ? pVar->GetFloat() : 1.0f;
}


// Minecraft's blocks-per-tick motion as a Source direction (x, z up, y = -Minecraft z).
static inline Vector SteveMotionToSource(const steve::Vec3d &v)
{
	return Vector((float)v.x, (float)-v.z, (float)v.y) * STEVE_BLOCK_HU;
}

extern ConVar steve_ignore_nobuild;
ConVar steve_mob_debug("steve_mob_debug", "0", FCVAR_CHEAT, "Log mob hits, damage taken and deaths.");
ConVar steve_mob_jockey_chance("steve_mob_jockey_chance", "0.05", FCVAR_NOTIFY, "Chance (0 to 1) that a zombie egg raises a chicken jockey: a baby zombie on an invincible chicken, which stays on the map when the baby dies.");

class CSteveMob;

//-----------------------------------------------------------------------------
// Steve's blocks aren't in the nav mesh. A nav area that his blocks fill at body
// height is avoided; one they partly fill costs more, so a single block in a
// corridor doesn't close it. Cached for a second per area.
//-----------------------------------------------------------------------------
static float SteveAreaBlockage(const CNavArea *area)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid || !area)
		return 0.0f;

	struct Cache_t
	{
		float flTime;
		float flBlocked;
	};
	static CUtlMap<unsigned int, Cache_t> s_Cache(DefLessFunc(unsigned int));
	const unsigned short iCached = s_Cache.Find(area->GetID());
	if (s_Cache.IsValidIndex(iCached))
	{
		const Cache_t &c = s_Cache[iCached];
		if (c.flTime <= gpGlobals->curtime && gpGlobals->curtime - c.flTime < 1.0f)
			return c.flBlocked;
	}

	Extent ext;
	area->GetExtent(&ext);
	const int x0 = (int)floorf(ext.lo.x / STEVE_BLOCK_HU), x1 = (int)floorf(ext.hi.x / STEVE_BLOCK_HU);
	const int z0 = (int)floorf(-ext.hi.y / STEVE_BLOCK_HU), z1 = (int)floorf(-ext.lo.y / STEVE_BLOCK_HU);
	// Very large areas are sampled rather than checked cell by cell.
	const int nStep = MAX(1, MAX(x1 - x0 + 1, z1 - z0 + 1) / 16);
	int nColumns = 0, nBlocked = 0;
	for (int x = x0; x <= x1; x += nStep)
	{
		for (int z = z0; z <= z1; z += nStep)
		{
			const Vector vecColumn((x + 0.5f) * STEVE_BLOCK_HU, -(z + 0.5f) * STEVE_BLOCK_HU, 0.0f);
			const int yFeet = (int)floorf(area->GetZ(vecColumn) / STEVE_BLOCK_HU + 0.01f);
			++nColumns;
			// A mob two blocks tall needs both cells above the floor free.
			for (int y = yFeet; y <= yFeet + 1; ++y)
			{
				if (pGrid->Grid().getBlockState(steve::BlockPos{x, y, z}).isFullBlock())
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
	s_Cache.InsertOrReplace(area->GetID(), c);
	return c.flBlocked;
}

//-----------------------------------------------------------------------------
// Locomotion: TF2's ground locomotion at the mob's Minecraft speed.
//-----------------------------------------------------------------------------
class CSteveMobLocomotion : public NextBotGroundLocomotion
{
public:
	CSteveMobLocomotion(INextBot *bot) : NextBotGroundLocomotion(bot) {}
	// Flying mobs (the ghast, the wither) move themselves (CSteveMob::FlyMove): no walking, no gravity.
	virtual void Update(void) OVERRIDE;

	virtual float GetRunSpeed(void) const OVERRIDE;
	virtual float GetWalkSpeed(void) const OVERRIDE { return GetRunSpeed(); }
	virtual float GetStepHeight(void) const OVERRIDE;										// Entity.maxUpStep
	virtual float GetMaxJumpHeight(void) const OVERRIDE;									// a mob's jump clears a block
	virtual float GetDeathDropHeight(void) const OVERRIDE { return 3.0f * STEVE_BLOCK_HU; } // PathNavigator's getMaxFallDistance
	// Players and other mobs are walked through; doors, Steve's blocks and the rest of the map are solid.
	virtual bool ShouldCollideWith(const CBaseEntity *object) const OVERRIDE { return !object || !const_cast<CBaseEntity *>(object)->IsCombatCharacter(); }
	virtual bool IsAreaTraversable(const CNavArea *baseArea) const OVERRIDE;

private:
	virtual float GetMaxYawRate(void) const OVERRIDE { return 720.0f; }
};

//-----------------------------------------------------------------------------
// Body: the hull is the mob's Minecraft bounding box. No studio model.
//-----------------------------------------------------------------------------
class CSteveMobBody : public IBody
{
public:
	CSteveMobBody(INextBot *bot) : IBody(bot) {}
	virtual float GetHullWidth(void) const OVERRIDE;
	virtual float GetStandHullHeight(void) const OVERRIDE;
	virtual float GetCrouchHullHeight(void) const OVERRIDE { return GetStandHullHeight(); }
	virtual unsigned int GetSolidMask(void) const OVERRIDE { return MASK_NPCSOLID | CONTENTS_PLAYERCLIP; }
	// IBody refuses every activity, and NextBotGroundLocomotion::Jump does nothing without ACT_JUMP: the magma cube's hops need it.
	// shortcut: only the magma cube may jump, so the other mobs keep their tested movement (no gap jumps, and OnStuck's Jump stays a no-op).
	virtual bool StartActivity(Activity act, unsigned int flags = 0) OVERRIDE;
};

//-----------------------------------------------------------------------------
class CSteveMobIntention : public IIntention
{
public:
	CSteveMobIntention(CSteveMob *me);
	virtual ~CSteveMobIntention();
	virtual void Reset(void) OVERRIDE;
	virtual void Update(void) OVERRIDE;
	virtual INextBotEventResponder *FirstContainedResponder(void) const OVERRIDE { return m_behavior; }
	virtual INextBotEventResponder *NextContainedResponder(INextBotEventResponder *current) const OVERRIDE { return NULL; }

private:
	Behavior<CSteveMob> *m_behavior;
};

//-----------------------------------------------------------------------------
DECLARE_AUTO_LIST(ISteveMobAutoList);

class CSteveMob : public NextBotCombatCharacter, public ISteveMobAutoList
{
public:
	DECLARE_CLASS(CSteveMob, NextBotCombatCharacter);
	DECLARE_SERVERCLASS();

	CSteveMob();
	virtual ~CSteveMob();

	static CSteveMob *Create(steve::MobType type, const Vector &vecPos, float flYaw, CTFPlayer *pOwner, bool bBaby = false, int iCubeSize = 0);
	// A chicken jockey (ZombieEntity.finalizeSpawn): a baby zombie seated on a chicken. The zombie picks the targets and the
	// chicken carries it to them (a vanilla rider drives its mount's navigation); the chicken can't be hurt and stays on the
	// map when the baby is gone. Returns the baby.
	static CSteveMob *CreateJockey(const Vector &vecPos, float flYaw, CTFPlayer *pOwner);
	bool IsBaby(void) const { return m_bBaby; }
	bool IsRiding(void) const { return m_bRiding; }
	CSteveMob *GetRider(void) const { return m_hRider.Get(); }
	bool UpdateRiding(void); // whether its mount is still under it
	void RideMount(void);	 // ChickenEntity.positionRider
	void Dismount(void);

	virtual void Precache(void) OVERRIDE;
	virtual void Spawn(void) OVERRIDE;
	// A Wither's boss bar shows wherever it is, so it is sent to everyone, not just those who can see it.
	virtual int UpdateTransmitState(void) OVERRIDE { return SetTransmitState(GetMobType() == steve::MobType::Wither ? FL_EDICT_ALWAYS : FL_EDICT_PVSCHECK); }
	virtual int OnTakeDamage_Alive(const CTakeDamageInfo &info) OVERRIDE;
	virtual void TraceAttack(const CTakeDamageInfo &info, const Vector &vecDir, trace_t *ptr, CDmgAccumulator *pAccumulator = NULL) OVERRIDE;
	virtual void Event_Killed(const CTakeDamageInfo &info) OVERRIDE;
	virtual void UpdateOnRemove(void) OVERRIDE;
	virtual Vector EyePosition(void) OVERRIDE { return GetAbsOrigin() + Vector(0, 0, (m_bBaby ? steve::kBabyEyeHeight : Stats().eyeHeight) * STEVE_BLOCK_HU); }

	virtual CSteveMobIntention *GetIntentionInterface(void) const OVERRIDE { return m_pIntention; }
	virtual CSteveMobLocomotion *GetLocomotionInterface(void) const OVERRIDE { return m_pLocomotor; }
	virtual CSteveMobBody *GetBodyInterface(void) const OVERRIDE { return m_pBody; }

	int m_nDebugUpdates; // testing (steve_mobs): behavior updates so far
	// MOVEMENT_SPEED as it is now (the ravager's eases toward its chase speed, and drops to 0 while it can't move).
	float GetSpeedAttribute(void) const { return m_flSpeedAttr; }
	// RavagerEntity.isImmobile / canSee: biting, stunned or roaring.
	bool IsImmobile(void) const { return m_Ravager.immobile() || m_Creeper.swelling; }
	bool IsBlind(void) const { return m_Ravager.blind(); }
	// Skeleton: what its bow goal wants this tick (walk in, stand, or strafe), for the behavior.
	const steve::BowBrain::Result &GetBowMove(void) const { return m_BowMove; }
	// Strafing walks at 0.7 of its speed (MoveControl.strafe's inputs of 0.5 each way).
	float GetMoveScale(void) const { return m_flMoveScale; }
	void SetMoveScale(float flScale) { m_flMoveScale = flScale; }
	// Testing (steve_mob_test_stun): as if its bite were blocked and the roll came up "stunned".
	void DebugStun(void)
	{
		m_Ravager.blocked(0.0);
		m_flStunTime = gpGlobals->curtime;
		EmitSound("Steve.entity.ravager.stunned");
	}
	steve::MobType GetMobType(void) const { return (steve::MobType)m_nMobType.Get(); }
	const steve::MobStats &Stats(void) const { return GetMobType() == steve::MobType::MagmaCube ? m_CubeStats : steve::mobStats(GetMobType()); }
	// Magma cube: 4 large, 2 medium, 1 small. A piece of a split one is any smaller than the egg's.
	int GetCubeSize(void) const { return m_nCubeSize; }
	bool IsSplitCube(void) const { return GetMobType() == steve::MobType::MagmaCube && m_nCubeSize < steve::kMagmaCubeLargeSize; }
	CTFPlayer *GetOwnerPlayer(void) const { return ToTFPlayer(GetOwnerEntity()); }
	// Minecraft half-hearts to TF2 health, like Steve's hearts (mobs.h mobTf2Scale).
	static float TfScale(void);
	float GetSpawnTime(void) const { return m_flSpawnTime; }

	bool IsDying(void) const { return m_flDeathTime > 0.0f; }
	float GetDeathTime(void) const { return m_flDeathTime; }
	bool ShouldRemove(void) const;
	bool IsValidTarget(CBaseCombatCharacter *pTarget) const;
	// The ghast and the magma cube only go for targets within 4 blocks of their own height (their NearestAttackableTargetGoal).
	bool IsWithinTargetHeight(CBaseEntity *pTarget) const;
	// The wither's shield (WitherEntity.isPowered): at half health or below.
	bool IsPowered(void) const { return GetMobType() == steve::MobType::Wither && GetHealth() <= GetMaxHealth() / 2; }

	// Goat horn: the owner's mode (0 attack, 1 target, 2 stop, 3 return, tf_player.h).
	int GetHornMode(void) const;
	// The spot a ground mob should walk to under Target or Return; false for Attack, Stop, or Return with the owner dead.
	bool GetCommandWalkTo(Vector *pvecOut) const;

	// One 20 Hz tick of the Minecraft AI against the current target (NULL when idle).
	void AITick(CBaseCombatCharacter *pTarget);
	void SetTarget(CBaseCombatCharacter *pTarget) { m_hTarget = pTarget; }
	CBaseCombatCharacter *GetTarget(void) const { return m_hTarget.Get(); }

private:
	void Swing(void) { m_flSwingTime = gpGlobals->curtime; }
	void HitTarget(CBaseCombatCharacter *pTarget, bool bKnockback = true);
	void CubeTouch(void);
	void Knockback(CBaseCombatCharacter *pVictim, const Vector &vecVelocity);
	void RavagerBlocked(CBaseCombatCharacter *pTarget);
	void RavagerRoar(void);
	void SkeletonTick(CBaseCombatCharacter *pTarget);
	void SkeletonShoot(CBaseCombatCharacter *pTarget, float flPower);
	void CreeperTick(CBaseCombatCharacter *pTarget);
	void CreeperExplode(void);
	void EmitMobSound(const char *pszEvent);
	void AnnounceDeath(const CTakeDamageInfo &info);
	void ShoveFromCart(CBaseEntity *pCart);
	friend bool SteveShoveMobFromTrain(CBaseEntity *pOther, CBaseEntity *pTrain);
	void FlyMove(bool &bOnGround);
	void SetMinecraftYaw(float flYaw);
	float GetMinecraftYaw(void) const { return -90.0f - GetAbsAngles().y; }
	void GhastTick(CBaseCombatCharacter *pTarget);
	void WitherTick(CBaseCombatCharacter *pTarget);
	void WitherShootAt(int iHead, const steve::Vec3d &at, bool bDangerous);
	CBaseCombatCharacter *WitherPickHeadTarget(void);
	void WitherBreakBlocks(void);
	void CubeTick(void);
	void CubeSplit(void);
	// Enderman.teleport: to a random spot within flRange blocks over the nav mesh (a few tries); false if none fits.
	bool TeleportRandomly(float flRange);
	// Enderman.teleportTowards: 16 blocks toward the target, give or take a few.
	bool TeleportTowards(CBaseEntity *pTarget);
	bool TeleportTo(const Vector &vecPos);
	void TickSounds(void);
	void TickBurning(void);
	void SetBurning(CBaseEntity *pAttacker);
	const char *SoundName(const char *pszEvent) const;

	CHandle<CSteveMob> m_hMount; // a jockey's chicken
	CHandle<CSteveMob> m_hRider; // a chicken's jockey

	CSteveMobIntention *m_pIntention;
	CSteveMobLocomotion *m_pLocomotor;
	CSteveMobBody *m_pBody;

	steve::MeleeBrain m_Brain;
	steve::RavagerBrain m_Ravager;
	steve::BowBrain m_Bow;
	steve::BowBrain::Result m_BowMove;
	bool m_bBowActive;
	steve::CreeperBrain m_Creeper;
	steve::GhastAttack m_GhastAttack;
	steve::GhastFlight m_GhastFlight;
	steve::WitherBrain m_Wither;
	steve::Vec3d m_flyVelocity;						// a flyer's motion, blocks per tick (Minecraft axes)
	CHandle<CBaseCombatCharacter> m_hHeadTarget[2]; // the wither's side heads' own targets
	float m_flHeadYaw[2], m_flHeadPitch[2];			// and where they look (Minecraft degrees, absolute)
	float m_flMoveScale;
	float m_flSpeedAttr;
	steve::MobStats m_CubeStats; // the magma cube's stats at its size (Stats())
	int m_iJumpDelay = 0;		 // magma cube: ticks until its next hop (CubeMobMoveControl.jumpDelay)
	struct CubeHurt_t
	{
		EHANDLE hVictim;
		float flNext;
	};
	CUtlVector<CubeHurt_t> m_CubeHurt; // magma cube: whom it hurt in the last 10 ticks
	int m_iCubeTurnTime = 0;	 // and until it picks a new way to hop with no target (CubeMobRandomDirectionGoal)
	bool m_bCubeAirborne = false;
	int m_iTeleportTime = 0; // enderman: ticks since it last teleported toward its target
	float m_flBurnEnd = 0.0f, m_flNextBurn = 0.0f; // while it's alight: when the fire goes out, and its next 1 s damage
	EHANDLE m_hBurnAttacker;						// whoever lit it, credited with the burn damage
	int m_iAmbientSoundTime;
	float m_flWalkDist, m_flNextStep;
	Vector m_vecLastPos;
	float m_flSpawnTime;
	bool m_bTeamOverride = false; // spawned by steve_spawn_mob: kept even if its owner isn't a Crafter or on its team

	CNetworkVar(int, m_nMobType);
	CNetworkVar(int, m_nCubeSize);
	CNetworkVar(bool, m_bAggressive);
	CNetworkVar(float, m_flSwingTime);				 // when the current arm swing began, or 0
	CNetworkVar(float, m_flHurtTime);				 // when it was last hurt (the red flash), or 0
	CNetworkVar(float, m_flDeathTime);				 // when it died, or 0 while alive
	CNetworkVar(float, m_flStunTime);				 // ravager: when its last stun began, or 0 (the roar follows it)
	CNetworkVar(float, m_flDrawStart);				 // skeleton: when it began drawing its bow, or 0
	CNetworkVar(float, m_flSwelling);				 // creeper: getSwelling (0 until lit)
	CNetworkVar(int, m_iMobMaxHealth);				 // for the target ID's health bar (with m_iHealth)
	CNetworkVar(bool, m_bOnFire);					 // alight: the clients draw Minecraft's fire on it
	CNetworkVar(bool, m_bCharging);					 // ghast: charging a fireball (its open-mouthed face)
	CNetworkVar(bool, m_bBaby);						 // a jockey's zombie: half size, and faster
	CNetworkVar(bool, m_bRiding);					 // and seated on its chicken
	CNetworkVar(float, m_flSpawnEnd);				 // wither: when it finishes spawning (0 once done)
	CNetworkArray(float, m_flSideHeads, 4);			 // wither: side heads' yaw and pitch relative to the body
	IMPLEMENT_NETWORK_VAR_FOR_DERIVED(m_iHealth);	 // sent (DT_SteveMob), so changes must be noticed
	CNetworkHandle(CBaseCombatCharacter, m_hTarget); // what it's after; the client turns its head to it
};

IMPLEMENT_AUTO_LIST(ISteveMobAutoList);

// One network class for every mob type; each type has its own entity name so kills name the mob.
LINK_ENTITY_TO_CLASS(steve_zombie, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_skeleton, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_wither_skeleton, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_creeper, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_vindicator, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_ravager, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_ghast, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_wither, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_chicken, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_enderman, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_magma_cube, CSteveMob);
LINK_ENTITY_TO_CLASS(steve_piglin_brute, CSteveMob);

IMPLEMENT_SERVERCLASS_ST(CSteveMob, DT_SteveMob)
SendPropInt(SENDINFO(m_nMobType), 4, SPROP_UNSIGNED),
	SendPropInt(SENDINFO(m_nCubeSize), 3, SPROP_UNSIGNED),
	SendPropBool(SENDINFO(m_bAggressive)),
	SendPropFloat(SENDINFO(m_flSwingTime), 0, SPROP_NOSCALE),
	SendPropFloat(SENDINFO(m_flHurtTime), 0, SPROP_NOSCALE),
	SendPropFloat(SENDINFO(m_flDeathTime), 0, SPROP_NOSCALE),
	SendPropFloat(SENDINFO(m_flStunTime), 0, SPROP_NOSCALE),
	SendPropFloat(SENDINFO(m_flDrawStart), 0, SPROP_NOSCALE),
	SendPropFloat(SENDINFO(m_flSwelling), 0, SPROP_NOSCALE),
	// Health for teammates' target ID, as a building's.
	SendPropInt(SENDINFO(m_iHealth), -1, SPROP_VARINT | SPROP_CHANGES_OFTEN),
	SendPropInt(SENDINFO(m_iMobMaxHealth), -1, SPROP_VARINT | SPROP_UNSIGNED),
	SendPropBool(SENDINFO(m_bOnFire)),
	SendPropBool(SENDINFO(m_bCharging)),
	SendPropBool(SENDINFO(m_bBaby)),
	SendPropBool(SENDINFO(m_bRiding)),
	SendPropFloat(SENDINFO(m_flSpawnEnd), 0, SPROP_NOSCALE),
	SendPropArray3(SENDINFO_ARRAY3(m_flSideHeads), SendPropFloat(SENDINFO_ARRAY(m_flSideHeads), 0, SPROP_NOSCALE)),
	SendPropEHandle(SENDINFO(m_hTarget)),
	END_SEND_TABLE()

	//-----------------------------------------------------------------------------
	float CSteveMobLocomotion::GetRunSpeed(void) const
{
	const CSteveMob *me = static_cast<const CSteveMob *>(GetBot()->GetEntity());
	// A magma cube only moves while it's in the air (CubeMobMoveControl stands still between hops: CSteveMob::CubeTick gives it its speed).
	if (me->GetMobType() == steve::MobType::MagmaCube && IsOnGround())
		return 0.0f;
	// blocks per tick -> Hammer units per second
	// The attack goal's speed modifier while it has a target (the wither skeleton's 1.2).
	const float flModifier = me->GetTarget() ? me->Stats().chaseModifier : 1.0f;
	// Deliberately not vanilla: a jockey's chicken gets the baby zombie's 1.5x speed bonus.
	const CSteveMob *pRider = me->GetRider();
	const float flAttr = me->GetSpeedAttribute() * (pRider && !pRider->IsDying() ? 1.5f : 1.0f);
	return steve::mobGroundSpeed(flAttr, flModifier) * 20.0f * STEVE_BLOCK_HU * me->GetMoveScale() * steve_mob_speed_scale.GetFloat();
}

void CSteveMobLocomotion::Update(void)
{
	const CSteveMob *me = static_cast<const CSteveMob *>(GetBot()->GetEntity());
	if (steve::mobFlies(me->GetMobType()) || me->IsRiding())
		return;						   // a jockey is carried by its chicken (CSteveMob::RideMount)
	NextBotGroundLocomotion::Update(); // not BaseClass: that is NextBotGroundLocomotion's own, ILocomotion
}

float CSteveMobLocomotion::GetStepHeight(void) const
{
	const CSteveMob *me = static_cast<const CSteveMob *>(GetBot()->GetEntity());
	return me->Stats().stepHeight * STEVE_BLOCK_HU;
}

// How high (blocks) a magma cube's hop goes: AbstractCubeMob's jump power 0.42 plus MagmaCube.jumpFromGround's 0.1 a size,
// run through LivingEntity's gravity (0.08 a tick) and drag (0.98).
static float SteveCubeJumpHeight(int iSize)
{
	float flV = 0.42f + 0.1f * iSize, flY = 0.0f;
	while (flV > 0.0f)
	{
		flY += flV;
		flV = (flV - 0.08f) * 0.98f;
	}
	return flY;
}

float CSteveMobLocomotion::GetMaxJumpHeight(void) const
{
	const CSteveMob *me = static_cast<const CSteveMob *>(GetBot()->GetEntity());
	if (me->GetMobType() == steve::MobType::MagmaCube)
		return SteveCubeJumpHeight(me->GetCubeSize()) * STEVE_BLOCK_HU;
	return MAX(1.25f, me->Stats().stepHeight + 0.25f) * STEVE_BLOCK_HU;
}

bool CSteveMobLocomotion::IsAreaTraversable(const CNavArea *baseArea) const
{
	const CTFNavArea *area = static_cast<const CTFNavArea *>(baseArea);
	const int iTeam = GetBot()->GetEntity()->GetTeamNumber();
	if (area->IsBlocked(iTeam))
		return false;
	// Like TF2's bots, never into the enemy's spawn room (unless the round is over and we won).
	if (!TFGameRules() || !TFGameRules()->RoundHasBeenWon() || TFGameRules()->GetWinningTeam() != iTeam)
	{
		if (area->HasAttributeTF(TF_NAV_SPAWN_ROOM_RED) && iTeam == TF_TEAM_BLUE)
			return false;
		if (area->HasAttributeTF(TF_NAV_SPAWN_ROOM_BLUE) && iTeam == TF_TEAM_RED)
			return false;
	}
	return SteveAreaBlockage(baseArea) < 0.5f;
}

bool CSteveMobBody::StartActivity(Activity act, unsigned int flags)
{
	const CSteveMob *me = static_cast<const CSteveMob *>(GetBot()->GetEntity());
	return act == ACT_JUMP && me->GetMobType() == steve::MobType::MagmaCube;
}

float CSteveMobBody::GetHullWidth(void) const
{
	const CSteveMob *me = static_cast<const CSteveMob *>(GetBot()->GetEntity());
	return SteveMobMoveHalfWidth(me->GetMobType(), me->GetCubeSize()) * 2.0f;
}

float CSteveMobBody::GetStandHullHeight(void) const
{
	const CSteveMob *me = static_cast<const CSteveMob *>(GetBot()->GetEntity());
	return SteveMobMoveHeight(me->GetMobType(), me->GetCubeSize());
}

//-----------------------------------------------------------------------------
// Path cost: CZombiePathCost's, plus a penalty for areas Steve's blocks partly fill.
//-----------------------------------------------------------------------------
class CSteveMobPathCost : public IPathCost
{
public:
	CSteveMobPathCost(CSteveMob *me) : m_me(me) {}

	virtual float operator()(CNavArea *area, CNavArea *fromArea, const CNavLadder *ladder, const CFuncElevator *elevator, float length) const OVERRIDE
	{
		if (fromArea == NULL)
			return 0.0f;
		ILocomotion *mover = m_me->GetLocomotionInterface();
		if (!mover->IsAreaTraversable(area) || ladder)
			return -1.0f; // Minecraft mobs don't climb ladders

		float dist = length > 0.0f ? length : (area->GetCenter() - fromArea->GetCenter()).Length();
		const float deltaZ = fromArea->ComputeAdjacentConnectionHeightChange(area);
		if (deltaZ >= mover->GetStepHeight())
		{
			if (deltaZ >= mover->GetMaxJumpHeight())
				return -1.0f;
			dist *= 2.0f; // jumping up is slower than walking
		}
		else if (deltaZ < -mover->GetDeathDropHeight())
		{
			return -1.0f;
		}
		dist *= 1.0f + 4.0f * SteveAreaBlockage(area);
		return dist + fromArea->GetCostSoFar();
	}

private:
	CSteveMob *m_me;
};

//-----------------------------------------------------------------------------
// Behavior: chase and hit the target, wander when there's none, and die.
//-----------------------------------------------------------------------------
class CSteveMobBehavior : public Action<CSteveMob>
{
public:
	virtual ActionResult<CSteveMob> OnStart(CSteveMob *me, Action<CSteveMob> *priorAction) OVERRIDE
	{
		m_path.SetMinLookAheadDistance(0.5f * STEVE_BLOCK_HU);
		m_flNextAITick = gpGlobals->curtime;
		m_flLastSeen = 0.0f;
		return Continue();
	}

	virtual ActionResult<CSteveMob> Update(CSteveMob *me, float interval) OVERRIDE
	{
		if (me->IsDying())
		{
			// LivingEntity.tickDeath: removed when deathTime reaches 20.
			if (gpGlobals->curtime - me->GetDeathTime() >= steve::kMobDeathTicks * STEVE_TICK_INTERVAL)
			{
				UTIL_Remove(me);
				return Done();
			}
			return Continue();
		}
		if (me->ShouldRemove())
		{
			UTIL_Remove(me);
			return Done();
		}

		// Like CBaseObject::UpdateDisabledState: once a round is won, the losing team's mobs go inert
		// (no targeting, moving or attacking). A stalemate has no winner, so nobody is disabled.
		if (TFGameRules() && TFGameRules()->RoundHasBeenWon() && TFGameRules()->GetWinningTeam() != me->GetTeamNumber())
		{
			m_flNextAITick = gpGlobals->curtime; // no backlog of ticks to run when the next round starts
			return Continue();
		}

		++me->m_nDebugUpdates;
		if (me->GetHornMode() == 2)
		{
			// Goat horn "Stop": it stands where it is, with no walking, hopping or teleporting, but still picks a target and
			// attacks whatever comes within its reach or range.
			SelectTarget(me);
			m_path.Invalidate();
			m_wanderPath.Invalidate();
			if (me->GetTarget())
				me->GetLocomotionInterface()->FaceTowards(me->GetTarget()->GetAbsOrigin());
			while (m_flNextAITick <= gpGlobals->curtime)
			{
				m_flNextAITick += STEVE_TICK_INTERVAL;
				me->AITick(me->GetTarget());
			}
			return Continue();
		}
		SelectTarget(me);
		CBaseCombatCharacter *pTarget = me->GetTarget();
		Vector vecCommandTo;
		const bool bRiding = me->UpdateRiding();
		if (steve::mobFlies(me->GetMobType()))
		{
			// The ghast and the wither steer themselves in AITick (no nav mesh in the air).
		}
		else if (bRiding)
		{
			me->RideMount(); // its chicken does the walking
		}
		else if (!me->IsImmobile() && me->GetCommandWalkTo(&vecCommandTo))
		{
			// Goat horn Target / Return: walking to the spot wins over chasing and wandering (the mob still
			// attacks what it reaches: AITick below). Near the spot it stays put.
			if ((vecCommandTo - me->GetAbsOrigin()).AsVector2D().IsLengthGreaterThan(2.0f * STEVE_BLOCK_HU))
			{
				if (m_path.GetAge() > 0.5f || !m_path.IsValid())
				{
					CSteveMobPathCost cost(me);
					m_path.Compute(me, vecCommandTo, cost);
				}
				m_path.Update(me);
			}
			if (pTarget)
				me->GetLocomotionInterface()->FaceTowards(pTarget->GetAbsOrigin());
			m_wanderPath.Invalidate();
		}
		else if (pTarget)
		{
			// MeleeAttackGoal: keep walking at the target until well inside the reach the attack checks
			// (feet to feet, in blocks), as Minecraft's mobs walk right up to you.
			const float flDistSq = (pTarget->GetAbsOrigin() - me->GetAbsOrigin()).LengthSqr() / (STEVE_BLOCK_HU * STEVE_BLOCK_HU);
			const float flReachSq = (float)steve::mobMeleeReachSqr(me->GetMobType(), 0.6f);
			me->SetMoveScale(1.0f);
			if (me->IsImmobile())
				; // biting, stunned or roaring (the ravager), swelling (the creeper): it stands still
			else if (me->GetMobType() == steve::MobType::Skeleton && !me->GetBowMove().moveToTarget)
				SkeletonStrafe(me, pTarget);
			else if (me->GetMobType() == steve::MobType::Skeleton || flDistSq > flReachSq * 0.64f || !me->IsLineOfSightClear(pTarget))
			{
				if (m_path.GetAge() > 0.5f || !m_path.IsValid())
				{
					CSteveMobPathCost cost(me);
					m_path.Compute(me, pTarget, cost);
				}
				m_path.Update(me);
			}
			me->GetLocomotionInterface()->FaceTowards(pTarget->GetAbsOrigin());
			m_wanderPath.Invalidate();
		}
		else
		{
			me->SetMoveScale(1.0f);
			if (!me->IsImmobile())
				Wander(me);
		}

		// The Minecraft side runs at 20 Hz.
		while (m_flNextAITick <= gpGlobals->curtime)
		{
			m_flNextAITick += STEVE_TICK_INTERVAL;
			me->AITick(me->GetTarget());
		}
		return Continue();
	}

	virtual EventDesiredResult<CSteveMob> OnStuck(CSteveMob *me) OVERRIDE
	{
		// Try another route rather than giving up (TF2's skeletons kill themselves here).
		m_path.Invalidate();
		m_wanderPath.Invalidate();
		me->GetLocomotionInterface()->Jump();
		me->GetLocomotionInterface()->ClearStuckStatus("repath");
		return TryContinue();
	}

	virtual EventDesiredResult<CSteveMob> OnKilled(CSteveMob *me, const CTakeDamageInfo &info) OVERRIDE
	{
		return TryContinue(); // the body stays for the death animation (Update removes it)
	}

	virtual const char *GetName(void) const OVERRIDE { return "SteveMob"; }

private:
	// NearestAttackableTargetGoal: the nearest enemy it can see within its follow range. A target is
	// kept while it stays in range and has been seen in the last 3 seconds (TargetGoal's memory).
	void SelectTarget(CSteveMob *me)
	{
		if (me->GetMobType() == steve::MobType::Chicken)
		{
			// A jockey's chicken goes where its rider wants (a vanilla rider drives its mount's navigation); alone it wanders.
			CSteveMob *pRider = me->GetRider();
			CBaseCombatCharacter *pRiderTarget = pRider && !pRider->IsDying() ? pRider->GetTarget() : NULL;
			if (pRiderTarget != me->GetTarget())
				m_path.Invalidate();
			me->SetTarget(pRiderTarget);
			return;
		}
		const float flRange = me->Stats().followRange * STEVE_BLOCK_HU;
		CBaseCombatCharacter *pCurrent = me->GetTarget();
		if (pCurrent && me->IsValidTarget(pCurrent) && !me->IsRangeGreaterThan(pCurrent, flRange))
		{
			if (!me->IsBlind() && me->IsLineOfSightClear(pCurrent))
				m_flLastSeen = gpGlobals->curtime;
			if (gpGlobals->curtime - m_flLastSeen < 3.0f)
			{
				if (!m_retargetTimer.IsElapsed())
					return;
			}
		}

		// NearestAttackableTargetGoal looks again every 10 ticks or so.
		if (!m_retargetTimer.IsElapsed() && pCurrent)
			return;
		m_retargetTimer.Start(0.5f);
		if (me->IsBlind())
		{
			// RavagerEntity.canSee: nothing new while stunned or roaring; the current target is kept
			// while it's remembered.
			if (pCurrent && (!me->IsValidTarget(pCurrent) || gpGlobals->curtime - m_flLastSeen >= 3.0f))
				me->SetTarget(NULL);
			return;
		}

		CBaseCombatCharacter *pBest = NULL;
		float flBestSq = flRange * flRange;
		CUtlVector<CTFPlayer *> players;
		CollectPlayers(&players, me->GetTeamNumber() == TF_TEAM_RED ? TF_TEAM_BLUE : TF_TEAM_RED, COLLECT_ONLY_LIVING_PLAYERS);
		for (int i = 0; i < players.Count(); ++i)
		{
			const float flSq = me->GetRangeSquaredTo(players[i]);
			if (flSq < flBestSq && me->IsValidTarget(players[i]) && me->IsWithinTargetHeight(players[i]) && me->IsLineOfSightClear(players[i]))
			{
				pBest = players[i];
				flBestSq = flSq;
			}
		}
		for (int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i)
		{
			CSteveMob *pOther = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[i]);
			const float flSq = me->GetRangeSquaredTo(pOther);
			if (pOther != me && flSq < flBestSq && me->IsValidTarget(pOther) && me->IsWithinTargetHeight(pOther) && me->IsLineOfSightClear(pOther))
			{
				pBest = pOther;
				flBestSq = flSq;
			}
		}
		if (pBest)
		{
			if (pBest != pCurrent)
				m_path.Invalidate();
			m_flLastSeen = gpGlobals->curtime;
			me->SetTarget(pBest);
		}
		else if (!pCurrent || !me->IsValidTarget(pCurrent) || gpGlobals->curtime - m_flLastSeen >= 3.0f ||
				 me->IsRangeGreaterThan(pCurrent, flRange))
		{
			me->SetTarget(NULL);
		}
	}

	// RangedBowAttackGoal in range: stand, or strafe round the target (MoveControl.strafe), staying on the
	// nav mesh (it won't strafe off an edge: MoveControl checks the spot is walkable).
	void SkeletonStrafe(CSteveMob *me, CBaseCombatCharacter *pTarget)
	{
		m_path.Invalidate();
		const steve::BowBrain::Result &r = me->GetBowMove();
		if (!r.strafe)
			return;
		Vector vecFwd = pTarget->GetAbsOrigin() - me->GetAbsOrigin();
		vecFwd.z = 0.0f;
		if (vecFwd.NormalizeInPlace() < 1.0f)
			return;
		const Vector vecSide(-vecFwd.y, vecFwd.x, 0.0f); // to its left (Minecraft's xxa)
		Vector vecDir = vecFwd * r.strafeForward + vecSide * r.strafeRight;
		vecDir.NormalizeInPlace();
		const Vector vecGoal = me->GetAbsOrigin() + vecDir * STEVE_BLOCK_HU;
		if (!TheNavMesh->GetNavArea(vecGoal + Vector(0, 0, 0.5f * STEVE_BLOCK_HU), 1.5f * STEVE_BLOCK_HU))
			return;
		me->SetMoveScale(0.7071f);
		me->GetLocomotionInterface()->Approach(vecGoal);
	}

	// WaterAvoidingRandomWalkingGoal: about once every 6 seconds, a walk to a random spot
	// within 10 blocks.
	void Wander(CSteveMob *me)
	{
		if (m_wanderPath.IsValid())
		{
			m_wanderPath.Update(me);
			if ((m_wanderPath.GetEndPosition() - me->GetAbsOrigin()).AsVector2D().IsLengthLessThan(0.5f * STEVE_BLOCK_HU))
				m_wanderPath.Invalidate();
			return;
		}
		if (RandomInt(0, 120 * 3) != 0) // 1 in 120 per Minecraft tick; Update runs about 3 times a tick
			return;
		CNavArea *pStart = me->GetLastKnownArea();
		if (!pStart)
			return;
		CUtlVector<CNavArea *> areas;
		CollectSurroundingAreas(&areas, pStart, 10.0f * STEVE_BLOCK_HU, me->GetLocomotionInterface()->GetStepHeight(), me->GetLocomotionInterface()->GetDeathDropHeight());
		if (areas.Count() == 0)
			return;
		CNavArea *pGoal = areas[RandomInt(0, areas.Count() - 1)];
		if (!me->GetLocomotionInterface()->IsAreaTraversable(pGoal))
			return;
		CSteveMobPathCost cost(me);
		m_wanderPath.Compute(me, pGoal->GetRandomPoint(), cost);
	}

	PathFollower m_path;
	PathFollower m_wanderPath;
	CountdownTimer m_retargetTimer;
	float m_flNextAITick;
	float m_flLastSeen;
};

CSteveMobIntention::CSteveMobIntention(CSteveMob *me) : IIntention(me)
{
	m_behavior = new Behavior<CSteveMob>(new CSteveMobBehavior);
}

CSteveMobIntention::~CSteveMobIntention()
{
	delete m_behavior;
}

void CSteveMobIntention::Reset(void)
{
	delete m_behavior;
	m_behavior = new Behavior<CSteveMob>(new CSteveMobBehavior);
}

void CSteveMobIntention::Update(void)
{
	// A newly placed mob stands still for a moment before its AI starts (it still falls to the ground), so it can't hit anyone at once.
	const CSteveMob *me = static_cast<const CSteveMob *>(GetBot());
	if (!me->IsDying() && gpGlobals->curtime < me->GetSpawnTime() + steve_mob_spawn_ai_delay.GetFloat())
		return;
	m_behavior->Update(static_cast<CSteveMob *>(GetBot()), GetUpdateInterval());
}

//-----------------------------------------------------------------------------
// CSteveMob
//-----------------------------------------------------------------------------
CSteveMob::CSteveMob()
{
	m_pIntention = new CSteveMobIntention(this);
	m_pLocomotor = new CSteveMobLocomotion(this);
	m_pBody = new CSteveMobBody(this);
	m_nMobType = (int)steve::MobType::Zombie;
	m_nCubeSize = steve::kMagmaCubeLargeSize;
	m_CubeStats = steve::mobStats(steve::MobType::MagmaCube);
	m_bAggressive = false;
	m_flSwingTime = 0.0f;
	m_flHurtTime = 0.0f;
	m_flDeathTime = 0.0f;
	m_flStunTime = 0.0f;
	m_flDrawStart = 0.0f;
	m_flSwelling = 0.0f;
	m_iMobMaxHealth = 0;
	m_bCharging = false;
	m_bBaby = false;
	m_bRiding = false;
	m_flSpawnEnd = 0.0f;
	for (int i = 0; i < 4; ++i)
		m_flSideHeads.Set(i, 0.0f);
	m_flyVelocity = steve::Vec3d{0.0, 0.0, 0.0};
	m_flHeadYaw[0] = m_flHeadYaw[1] = m_flHeadPitch[0] = m_flHeadPitch[1] = 0.0f;
	m_bBowActive = false;
	m_flMoveScale = 1.0f;
	m_flSpeedAttr = 0.0f;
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

float CSteveMob::TfScale(void)
{
	return steve::mobTf2Scale(GetPlayerClassData(TF_CLASS_STEVE)->m_nMaxHealth);
}

const char *CSteveMob::SoundName(const char *pszEvent) const
{
	// Used straight away by EmitSound / PrecacheScriptSound (the server is single-threaded).
	static char s_szName[128];
	V_sprintf_safe(s_szName, "Steve.entity.%s.%s", Stats().name, pszEvent);
	return s_szName;
}

// Precaches every mob's sounds. Mobs spawn from eggs at runtime, which doesn't run their Precache(), so the grid calls this at level start.
void SteveMob_PrecacheSounds(void)
{
	for (int i = 0; i < (int)steve::MobType::Total; ++i)
	{
		const steve::MobType type = (steve::MobType)i;
		CUtlStringList events;
		V_SplitString(SteveMobSoundEvents(type), " ", events);
		FOR_EACH_VEC(events, e)
		{
			if (events[e][0])
				CBaseEntity::PrecacheScriptSound(CFmtStr("Steve.entity.%s.%s", steve::mobStats(type).name, events[e]));
		}
	}
}

void CSteveMob::Precache(void)
{
	BaseClass::Precache();
	SteveMob_PrecacheSounds();
}

void CSteveMob::EmitMobSound(const char *pszEvent)
{
	// The small magma cubes have their own hurt, death and squish; an enderman that's after someone screams.
	if (GetMobType() == steve::MobType::MagmaCube && m_nCubeSize <= 1 && (!V_strcmp(pszEvent, "hurt") || !V_strcmp(pszEvent, "death") || !V_strcmp(pszEvent, "squish")))
		pszEvent = CFmtStr("%s_small", pszEvent);
	else if (GetMobType() == steve::MobType::Enderman && m_bAggressive && !V_strcmp(pszEvent, "ambient"))
		pszEvent = "scream";
	if (!SteveMobHasSound(GetMobType(), pszEvent))
		return;
	if (GetMobType() == steve::MobType::Wither && (!V_strcmp(pszEvent, "spawn") || !V_strcmp(pszEvent, "death")))
	{
		// A warning for the other team only, heard map-wide (the script's soundlevel is SNDLVL_NONE).
		CRecipientFilter filter;
		filter.MakeReliable();
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			CBasePlayer *pPlayer = UTIL_PlayerByIndex(i);
			if (pPlayer && pPlayer->GetTeamNumber() == GetEnemyTeam(GetTeamNumber()))
				filter.AddRecipient(pPlayer);
		}
		CBaseEntity::EmitSound(filter, entindex(), SoundName(pszEvent));
		return;
	}
	EmitSound(SoundName(pszEvent));
}

void CSteveMob::Spawn(void)
{
	Precache();
	BaseClass::Spawn();
	m_CubeStats = steve::mobStatsFor(steve::MobType::MagmaCube, m_nCubeSize);

	Vector mins, maxs;
	SteveMobBounds(GetMobType(), mins, maxs, m_nCubeSize);
	if (m_bBaby)
	{
		mins *= steve::kBabyScale;
		maxs *= steve::kBabyScale;
	}
	// The wither's outer heads stick out past its 0.9-block body: its hitbox is wide enough to hit them.
	const float flReach = (float)steve::mobHeadReach(GetMobType()) * STEVE_BLOCK_HU;
	if (flReach > maxs.x)
	{
		mins.x = mins.y = -flReach;
		maxs.x = maxs.y = flReach;
	}
	SetSize(mins, maxs);
	CollisionProp()->SetSurroundingBoundsType(USE_OBB_COLLISION_BOUNDS);

	const int iHealth = MAX(1, (int)(Stats().maxHealth * TfScale() + 0.5f));
	SetMaxHealth(iHealth);
	SetHealth(iHealth);
	m_iMobMaxHealth = iHealth;
	if (GetMobType() == steve::MobType::Wither)
	{
		// WitherEntity.makeInvulnerable: a third of its health, 220 ticks of growing before the blast.
		SetHealth(MAX(1, iHealth / 3));
		m_flSpawnEnd = gpGlobals->curtime + steve::WitherBrain::kSpawnTicks * STEVE_TICK_INTERVAL;
		DispatchUpdateTransmitState();
		m_flHeadYaw[0] = m_flHeadYaw[1] = GetMinecraftYaw();
	}
	AddFlag(FL_NPC);
	m_flSpawnTime = gpGlobals->curtime;
	m_flSpeedAttr = Stats().movementSpeed * (m_bBaby ? 1.5f : 1.0f); // ZombieEntity.SPEED_MODIFIER_BABY: MULTIPLY_BASE 0.5
	m_vecLastPos = GetAbsOrigin();
	m_iAmbientSoundTime = -80; // Mob.getAmbientSoundInterval
}

// Set by steve_spawn_mob around one spawn: the team the mob joins instead of its owner's (0 = the owner's).
static int s_iSpawnTeam = 0;
// Set with it: how far steve_spawn_mob reaches, in blocks (a spawn egg uses steve_mob_spawn_reach).
static float s_flSpawnReach = 0.0f;

CSteveMob *CSteveMob::Create(steve::MobType type, const Vector &vecPos, float flYaw, CTFPlayer *pOwner, bool bBaby, int iCubeSize)
{
	// Over the server's limit: the oldest mob goes (not for the pieces a magma cube splits into: they come from one that's already there).
	const int nOver = iCubeSize ? 0 : ISteveMobAutoList::AutoList().Count() + 1 - MAX(1, steve_mob_max.GetInt());
	for (int n = 0; n < nOver; ++n)
	{
		CSteveMob *pOldest = NULL;
		for (int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i)
		{
			CSteveMob *pMob = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[i]);
			if (!pMob->IsMarkedForDeletion() && (!pOldest || pMob->GetSpawnTime() < pOldest->GetSpawnTime()))
				pOldest = pMob;
		}
		if (pOldest)
			UTIL_Remove(pOldest);
	}

	CSteveMob *pMob = (CSteveMob *)CreateEntityByName(SteveMobClassname(type));
	if (!pMob)
		return NULL;
	pMob->m_nMobType = (int)type;
	pMob->m_bBaby = bBaby && type == steve::MobType::Zombie;
	if (type == steve::MobType::MagmaCube && iCubeSize)
		pMob->m_nCubeSize = iCubeSize;
	pMob->ChangeTeam(s_iSpawnTeam ? s_iSpawnTeam : pOwner ? pOwner->GetTeamNumber()
														  : TEAM_UNASSIGNED);
	pMob->m_bTeamOverride = s_iSpawnTeam != 0;
	pMob->SetOwnerEntity(pOwner);
	pMob->SetAbsOrigin(vecPos);
	pMob->SetAbsAngles(QAngle(0, flYaw, 0));
	DispatchSpawn(pMob);
	pMob->SetAbsOrigin(vecPos);
	return pMob;
}

CSteveMob *CSteveMob::CreateJockey(const Vector &vecPos, float flYaw, CTFPlayer *pOwner)
{
	CSteveMob *pChicken = Create(steve::MobType::Chicken, vecPos, flYaw, pOwner);
	if (!pChicken)
		return NULL;
	CSteveMob *pBaby = Create(steve::MobType::Zombie, vecPos, flYaw, pOwner, true);
	if (!pBaby)
		return pChicken; // it couldn't be made: the chicken alone
	pBaby->m_hMount = pChicken;
	pChicken->m_hRider = pBaby;
	pBaby->UpdateRiding();
	pBaby->RideMount();
	return pBaby;
}

bool CSteveMob::UpdateRiding(void)
{
	CSteveMob *pMount = m_hMount.Get();
	m_bRiding = pMount && pMount->IsAlive();
	if (!m_bRiding)
		Dismount();
	return m_bRiding;
}

// Off the chicken, staying where it is in the world.
void CSteveMob::Dismount(void)
{
	if (!GetMoveParent())
		return;
	const Vector vecPos = GetAbsOrigin();
	const QAngle ang = GetAbsAngles();
	SetParent(NULL);
	SetAbsOrigin(vecPos);
	SetAbsAngles(ang);
}

// ChickenEntity.positionRider: half the chicken's height up its back and 0.1 blocks behind its middle, facing the way it does.
void CSteveMob::RideMount(void)
{
	CSteveMob *pMount = m_hMount.Get();
	if (!pMount)
		return;
	// Parented, so it moves and turns with the chicken every frame (and interpolates with it on clients),
	// instead of being teleported to where the chicken was at the last behavior update.
	if (GetMoveParent() == pMount)
		return;
	SetParent(pMount);
	SetLocalOrigin(Vector(-steve::kChickenRiderBehind * STEVE_BLOCK_HU, 0.0f, pMount->Stats().height * 0.5f * STEVE_BLOCK_HU));
	SetLocalAngles(vec3_angle);
	SetAbsVelocity(vec3_origin);
}

bool CSteveMob::ShouldRemove(void) const
{
	// The owner left, changed team or stopped being Steve.
	if (m_bTeamOverride)
		return false;
	CTFPlayer *pOwner = GetOwnerPlayer();
	return !pOwner || pOwner->GetTeamNumber() != GetTeamNumber() || !pOwner->IsPlayerClass(TF_CLASS_STEVE);
}

bool CSteveMob::IsValidTarget(CBaseCombatCharacter *pTarget) const
{
	if (!pTarget || !pTarget->IsAlive() || pTarget->GetTeamNumber() == GetTeamNumber())
		return false;
	if (pTarget->GetTeamNumber() != TF_TEAM_RED && pTarget->GetTeamNumber() != TF_TEAM_BLUE)
		return false;

	CSteveMob *pMob = dynamic_cast<CSteveMob *>(pTarget);
	if (pMob && (pMob->IsDying() || pMob->GetMobType() == steve::MobType::Chicken))
		return false; // (a chicken can't be hurt, so it isn't worth chasing)

	// Out of reach: in a spawn room, or off the nav mesh (CZombieAttack::IsPotentiallyChaseable).
	CTFNavArea *pArea = (CTFNavArea *)pTarget->GetLastKnownArea();
	if (!pArea || pArea->HasAttributeTF(TF_NAV_SPAWN_ROOM_BLUE | TF_NAV_SPAWN_ROOM_RED))
		return false;

	CTFPlayer *pPlayer = ToTFPlayer(pTarget);
	if (pPlayer)
	{
		// As TF2's skeletons: cloaked spies are invisible unless something gives them away, and a
		// spy disguised as our team is left alone.
		if (pPlayer->m_Shared.IsStealthed() && !pPlayer->m_Shared.InCond(TF_COND_BURNING) && !pPlayer->m_Shared.InCond(TF_COND_URINE) &&
			!pPlayer->m_Shared.InCond(TF_COND_STEALTHED_BLINK) && !pPlayer->m_Shared.InCond(TF_COND_BLEEDING))
			return false;
		if (pPlayer->m_Shared.InCond(TF_COND_DISGUISED) && pPlayer->m_Shared.GetDisguiseTeam() == GetTeamNumber())
			return false;
		if (pPlayer->m_Shared.InCond(TF_COND_HALLOWEEN_GHOST_MODE))
			return false;
	}
	return true;
}

bool CSteveMob::IsWithinTargetHeight(CBaseEntity *pTarget) const
{
	// MagmaCube.addTargetingGoals: the same 4-block limit on the players it picks.
	if (GetMobType() != steve::MobType::Ghast && GetMobType() != steve::MobType::MagmaCube)
		return true;
	return fabs(pTarget->GetAbsOrigin().z - GetAbsOrigin().z) <= 4.0f * STEVE_BLOCK_HU;
}

// Entity.setSecondsOnFire; the wither, wither skeleton and magma cube are fireImmune.
void CSteveMob::SetBurning(CBaseEntity *pAttacker)
{
	if (GetMobType() == steve::MobType::WitherSkeleton || GetMobType() == steve::MobType::Wither || GetMobType() == steve::MobType::Chicken ||
		GetMobType() == steve::MobType::MagmaCube)
		return;
	if (GetWaterLevel() >= WL_Waist)
		return;
	if (!m_bOnFire)
		m_flNextBurn = gpGlobals->curtime + 1.0f;
	m_bOnFire = true;
	m_flBurnEnd = gpGlobals->curtime + steve_mob_burn_time.GetFloat();
	if (pAttacker && pAttacker != this)
		m_hBurnAttacker = pAttacker;
}

// Entity.baseTick's fire: out in water or when the time is up; otherwise 1 half-heart a second. Standing in
// Steve's fire (an enemy team's, or the map's) lights it too.
void CSteveMob::TickBurning(void)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (pGrid)
	{
		const float B = STEVE_BLOCK_HU;
		const Vector o = GetAbsOrigin(), mins = WorldAlignMins(), maxs = WorldAlignMaxs();
		bool bLit = false;
		for (int x = (int)floor((o.x + mins.x) / B); x <= (int)floor((o.x + maxs.x) / B) && !bLit; ++x)
			for (int y = (int)floor((o.z + mins.z) / B); y <= (int)floor((o.z + maxs.z) / B) && !bLit; ++y)
				for (int z = (int)floor(-(o.y + maxs.y) / B); z <= (int)floor(-(o.y + mins.y) / B) && !bLit; ++z)
				{
					const steve::BlockPos cell{x, y, z};
					if (pGrid->World().hasFire(cell) && pGrid->World().fireOwner(cell).team != GetTeamNumber())
						bLit = true;
				}
		if (bLit)
			SetBurning(NULL);
	}
	if (!m_bOnFire)
		return;
	if (GetWaterLevel() >= WL_Waist || gpGlobals->curtime >= m_flBurnEnd)
	{
		m_bOnFire = false;
		return;
	}
	if (gpGlobals->curtime >= m_flNextBurn)
	{
		m_flNextBurn += 1.0f;
		CBaseEntity *pAttacker = m_hBurnAttacker ? m_hBurnAttacker.Get() : this;
		CTakeDamageInfo info(pAttacker, pAttacker, steve_mob_burn_damage.GetFloat() * TfScale(), DMG_BURN | DMG_PREVENT_PHYSICS_FORCE);
		TakeDamage(info);
	}
}

void CSteveMob::AITick(CBaseCombatCharacter *pTarget)
{
	TickSounds();
	TickBurning();
	// MOVEMENT_SPEED with a target or without (the enderman's SPEED_MODIFIER_ATTACKING); the ravager eases between them below.
	if (GetMobType() != steve::MobType::Ravager)
		m_flSpeedAttr = (pTarget ? Stats().targetSpeed : Stats().movementSpeed) * (m_bBaby ? 1.5f : 1.0f);
	if (GetMobType() == steve::MobType::MagmaCube)
	{
		// No attack goal swings: AbstractCubeMob.playerTouch hurts whoever it touches (CubeTouch), with no knockback.
		CubeTick();
		CubeTouch();
		m_bAggressive = pTarget != NULL;
		return;
	}
	// EndermanLookForPlayerGoal.tick: with its target more than 16 blocks off, it teleports toward it every 30 ticks.
	if (GetMobType() == steve::MobType::Enderman && pTarget && GetHornMode() != 2 && GetRangeSquaredTo(pTarget) > 16.0f * 16.0f * STEVE_BLOCK_HU * STEVE_BLOCK_HU && m_iTeleportTime++ >= 30 && TeleportTowards(pTarget))
		m_iTeleportTime = 0;
	Vector vecCommand;
	if (steve::mobFlies(GetMobType()) && GetCommandWalkTo(&vecCommand))
	{
		// Goat horn Target / Return: a flyer has no nav mesh, so it steers straight at the spot, hovering 3 blocks above it.
		const steve::Vec3d toSpot = SourceToSteve(vecCommand + Vector(0, 0, 3.0f * STEVE_BLOCK_HU)) - SourceToSteve(GetAbsOrigin());
		const double flLen = std::sqrt(toSpot.x * toSpot.x + toSpot.y * toSpot.y + toSpot.z * toSpot.z);
		if (flLen > 1.5)
			m_flyVelocity = m_flyVelocity + toSpot * (0.15 / flLen);
	}
	if (GetMobType() == steve::MobType::Chicken)
		return; // it never attacks
	if (GetMobType() == steve::MobType::Skeleton)
	{
		SkeletonTick(pTarget);
		return;
	}
	if (GetMobType() == steve::MobType::Creeper)
	{
		CreeperTick(pTarget);
		return;
	}
	if (GetMobType() == steve::MobType::Ghast)
	{
		GhastTick(pTarget);
		return;
	}
	if (GetMobType() == steve::MobType::Wither)
	{
		WitherTick(pTarget);
		return;
	}
	const bool bRavager = GetMobType() == steve::MobType::Ravager;
	if (bRavager)
	{
		// RavagerEntity.aiStep: the stun wears off into a roar, whose blast comes 10 ticks in.
		const bool bWasStunned = m_Ravager.stunnedTick > 0;
		if (m_Ravager.tick())
			RavagerRoar();
		if (bWasStunned && m_Ravager.stunnedTick == 0)
			EmitSound("Steve.entity.ravager.roar");
		// Its speed eases toward 0.35 with a target (0.3 without), and is 0 while it can't move.
		const float flWant = pTarget ? Stats().targetSpeed : Stats().movementSpeed;
		m_flSpeedAttr = m_Ravager.immobile() ? 0.0f : m_flSpeedAttr + (flWant - m_flSpeedAttr) * 0.1f;
	}
	// LivingEntity.aiStep: while immobile (the ravager biting, stunned or roaring) no goal runs, so no attacks.
	if (pTarget && !m_Ravager.immobile())
	{
		// MeleeAttackGoal measures from the mob to the target's feet, in blocks.
		const double flDistSq = (pTarget->GetAbsOrigin() - GetAbsOrigin()).LengthSqr() / (STEVE_BLOCK_HU * STEVE_BLOCK_HU);
		const double flReachSq = steve::mobMeleeReachSqr(GetMobType(), 0.6f);
		const bool bZombieArms = GetMobType() == steve::MobType::Zombie;
		if (m_Brain.tick(flDistSq, flReachSq, bZombieArms) && IsLineOfSightClear(pTarget))
		{
			Swing();
			CTFPlayer *pPlayer = ToTFPlayer(pTarget);
			if (bRavager)
			{
				// doHurtTarget: the bite, whether or not it gets through.
				m_Ravager.bite();
				EmitSound("Steve.entity.ravager.attack");
			}
			// A shield block in Minecraft; TF2 has no shields that block, so it's an Ubercharge or Bonk!
			if (bRavager && pPlayer && pPlayer->m_Shared.IsInvulnerable())
				RavagerBlocked(pTarget);
			else
				HitTarget(pTarget);
		}
		m_bAggressive = m_Brain.aggressive;
	}
	else if (!pTarget && m_Brain.active)
	{
		m_Brain.stop();
		m_bAggressive = false;
	}
}

void CSteveMob::HitTarget(CBaseCombatCharacter *pTarget, bool bKnockback)
{
	// MobEntity.doHurtTarget: the mob's attack damage, scaled like Steve's hearts. The owner gets the
	// credit (and the kill); the mob is the inflictor, so the kill feed names it.
	const float flDamage = Stats().attackDamage * TfScale() * SteveMobDamageScale(GetMobType());
	CBaseEntity *pAttacker = GetOwnerPlayer() ? (CBaseEntity *)GetOwnerPlayer() : (CBaseEntity *)this;

	Vector vecDir = pTarget->WorldSpaceCenter() - WorldSpaceCenter();
	vecDir.z = 0.0f;
	vecDir.NormalizeInPlace();
	CTakeDamageInfo info(this, pAttacker, flDamage, DMG_CLUB);
	info.SetDamagePosition(pTarget->WorldSpaceCenter());
	CalculateMeleeDamageForce(&info, vecDir, WorldSpaceCenter(), 1.0f);
	pTarget->TakeDamage(info);
	if (steve_mob_debug.GetBool())
		Msg("steve_mob: %s #%d hit %s for %.0f (now %d hp)\n", Stats().name, entindex(), pTarget->IsPlayer() ? ToBasePlayer(pTarget)->GetPlayerName() : pTarget->GetClassname(), flDamage, pTarget->GetHealth());

	// LivingEntity.knockback: 0.4 from the hit, plus half the mob's ATTACK_KNOCKBACK; pushed away, and up
	// off the ground by at most 0.4.
	const float flStrength = steve::mobHitKnockback(GetMobType());
	if (bKnockback)
		Knockback(pTarget, Vector(vecDir.x * flStrength, vecDir.y * flStrength, MIN(0.4f, flStrength)));

	// WitherSkeletonEntity.doHurtTarget: Wither, 1 half-heart every 40 ticks. As TF2's bleed (a tick every
	// 0.5 s): the same damage a second, for 5 seconds (vanilla's 10 shortened for TF2's pace).
	CTFPlayer *pVictim = ToTFPlayer(pTarget);
	if (GetMobType() == steve::MobType::WitherSkeleton && pVictim && pVictim->IsAlive() && GetOwnerPlayer())
	{
		const int nBleed = MAX(1, (int)(TfScale() * SteveMobDamageScale(GetMobType()) / 4.0f + 0.5f));
		pVictim->m_Shared.MakeBleed(GetOwnerPlayer(), NULL, 5.0f, nBleed);
	}
}

// A push in Minecraft blocks per tick (Source x/y horizontal, z up), on players only: NextBots steer
// their own velocity.
void CSteveMob::Knockback(CBaseCombatCharacter *pVictim, const Vector &vecVelocity)
{
	CTFPlayer *pPlayer = ToTFPlayer(pVictim);
	if (!pPlayer || !pPlayer->IsAlive())
		return;
	const float flScale = 20.0f * STEVE_BLOCK_HU * steve_mob_knockback_scale.GetFloat(); // blocks/tick -> HU/s
	Vector vecImpulse = vecVelocity * flScale;
	if (pPlayer->GetGroundEntity())
		pPlayer->SetGroundEntity(NULL);
	else
		vecImpulse.z = 0.0f;
	pPlayer->ApplyAbsVelocityImpulse(vecImpulse);
}

// RavagerEntity.strongKnockback, capped (steve_mob_roar_knockback_max): Source x/y/z from Minecraft x/z/y.
static Vector SteveRavagerStrongKnockback(const Vector &vecDeltaBlocks)
{
	const steve::Vec3d kb = steve::ravagerStrongKnockback(vecDeltaBlocks.x, vecDeltaBlocks.y);
	Vector vecKb((float)kb.x, (float)kb.z, (float)kb.y);
	const float flLen = vecKb.AsVector2D().Length(), flMax = steve_mob_roar_knockback_max.GetFloat();
	if (flLen > flMax)
	{
		vecKb.x *= flMax / flLen;
		vecKb.y *= flMax / flLen;
	}
	return vecKb;
}

// RavagerEntity.blockedByShield: half the time it's stunned (and the blocker pushed off it);
// otherwise the blocker is thrown back hard. Nothing while it's roaring.
void CSteveMob::RavagerBlocked(CBaseCombatCharacter *pTarget)
{
	if (m_Ravager.roarTick != 0)
		return;
	const Vector vecDelta = (pTarget->GetAbsOrigin() - GetAbsOrigin()) / STEVE_BLOCK_HU;
	if (m_Ravager.blocked(RandomFloat(0.0f, 1.0f)))
	{
		m_flStunTime = gpGlobals->curtime;
		EmitSound("Steve.entity.ravager.stunned");
		Vector vecPush(vecDelta.x, vecDelta.y, 0.0f);
		vecPush.NormalizeInPlace();
		Knockback(pTarget, vecPush * 0.4f); // Entity.push: the two bodies shove apart
	}
	else
	{
		Knockback(pTarget, SteveRavagerStrongKnockback(vecDelta));
	}
	if (steve_mob_debug.GetBool())
		Msg("steve_mob: ravager #%d blocked by %s: %s\n", entindex(), ToBasePlayer(pTarget) ? ToBasePlayer(pTarget)->GetPlayerName() : pTarget->GetClassname(),
			m_Ravager.stunnedTick > 0 ? "stunned" : "knocked back");
}

// RavagerEntity.roar: everything within 4 blocks of its box takes 6 damage and is thrown back.
// Other ravagers are left alone, and so are its teammates (TF2's friendly fire is off).
void CSteveMob::RavagerRoar(void)
{
	if (!IsAlive() || IsDying())
		return;
	const float flRange = steve::RavagerBrain::kRoarRange * STEVE_BLOCK_HU;
	const Vector vecMins = GetAbsOrigin() + WorldAlignMins() - Vector(flRange, flRange, flRange);
	const Vector vecMaxs = GetAbsOrigin() + WorldAlignMaxs() + Vector(flRange, flRange, flRange);
	CUtlVector<CBaseCombatCharacter *> victims;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		CBasePlayer *pPlayer = UTIL_PlayerByIndex(i);
		if (pPlayer && pPlayer->IsAlive())
			victims.AddToTail(pPlayer);
	}
	SteveServer_CollectMobs(&victims);
	CBaseEntity *pAttacker = GetOwnerPlayer() ? (CBaseEntity *)GetOwnerPlayer() : (CBaseEntity *)this;
	const float flDamage = steve::RavagerBrain::kRoarDamage * TfScale() * SteveMobDamageScale(GetMobType());
	int nHit = 0;
	FOR_EACH_VEC(victims, i)
	{
		CBaseCombatCharacter *pVictim = victims[i];
		CSteveMob *pMob = dynamic_cast<CSteveMob *>(pVictim);
		if (pVictim == this || pVictim->GetTeamNumber() == GetTeamNumber() || (pMob && pMob->GetMobType() == steve::MobType::Ravager))
			continue;
		const Vector vecVictimMins = pVictim->GetAbsOrigin() + pVictim->WorldAlignMins();
		const Vector vecVictimMaxs = pVictim->GetAbsOrigin() + pVictim->WorldAlignMaxs();
		if (!IsBoxIntersectingBox(vecMins, vecMaxs, vecVictimMins, vecVictimMaxs))
			continue;
		CTakeDamageInfo info(this, pAttacker, flDamage, DMG_CLUB);
		info.SetDamagePosition(WorldSpaceCenter());
		pVictim->TakeDamage(info);
		Knockback(pVictim, SteveRavagerStrongKnockback((pVictim->GetAbsOrigin() - GetAbsOrigin()) / STEVE_BLOCK_HU));
		++nHit;
	}
	if (steve_mob_debug.GetBool())
		Msg("steve_mob: ravager #%d roared, hitting %d for %.0f\n", entindex(), nHit, flDamage);
}

//-----------------------------------------------------------------------------
// Magma cube (AbstractCubeMob, MagmaCube). It hops: on the ground it waits out jumpDelay (nextInt(20) + 10, times 4 for a
// magma cube, a third of that with a target), then jumps with the speed it moves at for the whole hop; in the air it
// keeps going. Dying, it splits into 2-4 cubes of half the size (to size 1).
//-----------------------------------------------------------------------------
void CSteveMob::CubeTick(void)
{
	CSteveMobLocomotion *pLoco = m_pLocomotor;
	const bool bOnGround = pLoco->IsOnGround();
	if (bOnGround && m_bCubeAirborne)
		EmitMobSound("squish"); // landed
	m_bCubeAirborne = !bOnGround;
	if (!bOnGround || IsImmobile() || m_bRiding || GetHornMode() == 2) // "Stop" holds it still
		return;
	// CubeMobRandomDirectionGoal: with no target (and no goat horn spot to go to), a new way to face every 40-100 ticks.
	Vector vecUnused;
	if (!GetTarget() && !GetCommandWalkTo(&vecUnused) && --m_iCubeTurnTime <= 0)
	{
		m_iCubeTurnTime = 40 + RandomInt(0, 59);
		SetMinecraftYaw((float)RandomInt(0, 359));
	}
	if (m_iJumpDelay-- > 0)
		return;
	m_iJumpDelay = (RandomInt(0, 19) + 10) * 4;
	if (GetTarget())
		m_iJumpDelay /= 3;
	pLoco->Jump();
	// The hop's reach: AbstractCubeMob's ground speed, MOVEMENT_SPEED * 0.216 / 0.546^3 blocks a tick, carried on by the air's 0.91
	// a tick after one tick of ground drag (0.546). Source has no air drag, so the speed over the whole airtime is what covers it.
	const float flBlocks = 1.327f * m_flSpeedAttr * (1.0f + 0.546f / 0.09f);
	const float flAirTime = 2.0f * sqrtf(2.0f * SteveCubeJumpHeight(m_nCubeSize) * STEVE_BLOCK_HU / 1000.0f); // NextBotGroundLocomotion::GetGravity (private)
	Vector vecFwd;
	AngleVectors(GetAbsAngles(), &vecFwd);
	vecFwd.z = 0.0f;
	vecFwd.NormalizeInPlace();
	Vector vecVel = pLoco->GetVelocity();
	vecVel.x = vecFwd.x * flBlocks * STEVE_BLOCK_HU / flAirTime * steve_mob_speed_scale.GetFloat();
	vecVel.y = vecFwd.y * flBlocks * STEVE_BLOCK_HU / flAirTime * steve_mob_speed_scale.GetFloat();
	pLoco->SetVelocity(vecVel);
	EmitMobSound("jump");
}

// AbstractCubeMob.playerTouch / push -> dealDamage: every enemy (not just its target) whose box is within the cube's own,
// widened by Mob.isWithinMeleeAttackRange's sqrt(2.04) - 0.6 blocks each way sideways, and in sight, takes size + 2 half-hearts.
// LivingEntity's hurt immunity lets a victim be hurt again 10 ticks later; TF2 has none, so it's kept per victim here.
void CSteveMob::CubeTouch(void)
{
	if (IsDying())
		return;
	if (TFGameRules() && TFGameRules()->RoundHasBeenWon() && TFGameRules()->GetWinningTeam() != GetTeamNumber())
		return;
	for (int h = m_CubeHurt.Count() - 1; h >= 0; --h)
		if (!m_CubeHurt[h].hVictim.Get() || gpGlobals->curtime >= m_CubeHurt[h].flNext)
			m_CubeHurt.Remove(h);
	const float flReach = (sqrtf(2.04f) - 0.6f) * STEVE_BLOCK_HU;
	const Vector vecMin = GetAbsOrigin() + WorldAlignMins() - Vector(flReach, flReach, 0.0f);
	const Vector vecMax = GetAbsOrigin() + WorldAlignMaxs() + Vector(flReach, flReach, 0.0f);

	CUtlVector<CBaseCombatCharacter *> victims;
	CUtlVector<CTFPlayer *> players;
	CollectPlayers(&players, GetEnemyTeam(GetTeamNumber()), COLLECT_ONLY_LIVING_PLAYERS);
	FOR_EACH_VEC(players, i)
		victims.AddToTail(players[i]);
	for (int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i)
	{
		CSteveMob *pOther = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[i]);
		if (pOther != this)
			victims.AddToTail(pOther);
	}
	FOR_EACH_VEC(victims, v)
	{
		CBaseCombatCharacter *pVictim = victims[v];
		if (!IsValidTarget(pVictim))
			continue;
		const Vector vecVMin = pVictim->GetAbsOrigin() + pVictim->WorldAlignMins(), vecVMax = pVictim->GetAbsOrigin() + pVictim->WorldAlignMaxs();
		if (vecVMin.x > vecMax.x || vecVMax.x < vecMin.x || vecVMin.y > vecMax.y || vecVMax.y < vecMin.y || vecVMin.z > vecMax.z || vecVMax.z < vecMin.z)
			continue;
		if (!IsLineOfSightClear(pVictim))
			continue;
		// Each victim is hurt at most every 10 ticks by this cube: an entry stays in the list until that time is up.
		bool bWaiting = false;
		FOR_EACH_VEC(m_CubeHurt, h)
			bWaiting = bWaiting || m_CubeHurt[h].hVictim.Get() == pVictim;
		if (bWaiting)
			continue;
		CubeHurt_t hurt;
		hurt.hVictim = pVictim;
		hurt.flNext = gpGlobals->curtime + 10.0f * STEVE_TICK_INTERVAL;
		m_CubeHurt.AddToTail(hurt);
		HitTarget(pVictim, false);
	}
}

// AbstractCubeMob.remove: 2 + nextInt(3) cubes of half the size, in a 2x2 spread of half the dead one's width over its middle,
// half a block up, facing every way. They're on its team (and its owner's) and don't count against the egg's cap.
void CSteveMob::CubeSplit(void)
{
	if (m_nCubeSize <= 1)
		return;
	const int nCount = steve::magmaCubeSplitCount(m_nCubeSize, RandomInt(0, 2));
	const float flOffset = Stats().width * 0.5f * STEVE_BLOCK_HU;
	const int iOldTeam = s_iSpawnTeam;
	s_iSpawnTeam = GetTeamNumber();
	for (int i = 0; i < nCount; ++i)
	{
		const Vector vecPos = GetAbsOrigin() + Vector(((i % 2) - 0.5f) * flOffset, ((i / 2) - 0.5f) * flOffset, 0.5f * STEVE_BLOCK_HU);
		if (CSteveMob *pChild = Create(steve::MobType::MagmaCube, vecPos, RandomFloat(0.0f, 360.0f), GetOwnerPlayer(), false, m_nCubeSize / 2))
			pChild->m_bTeamOverride = m_bTeamOverride;
	}
	s_iSpawnTeam = iOldTeam;
}

//-----------------------------------------------------------------------------
// Enderman teleporting (Enderman.teleport / teleportTowards): there are no blocks to find ground in, so it picks a nav area
// and a spot in it, as the zombie's wander does, and takes it if its hull fits.
//-----------------------------------------------------------------------------
bool CSteveMob::TeleportTo(const Vector &vecPos)
{
	const float flHalf = SteveMobMoveHalfWidth(GetMobType()), flHeight = SteveMobMoveHeight(GetMobType());
	trace_t tr;
	UTIL_TraceHull(vecPos + Vector(0, 0, 2.0f), vecPos + Vector(0, 0, 1.0f), Vector(-flHalf, -flHalf, 0.0f), Vector(flHalf, flHalf, flHeight), MASK_NPCSOLID, this, COLLISION_GROUP_NPC, &tr);
	if (tr.startsolid || tr.fraction < 1.0f)
		return false;
	const Vector vecOld = GetAbsOrigin();
	CPASAttenuationFilter filter(vecOld);
	CBaseEntity::EmitSound(filter, 0, SoundName("teleport"), &vecOld);
	Teleport(&vecPos, NULL, &vec3_origin);
	m_pLocomotor->SetVelocity(vec3_origin);
	EmitMobSound("teleport");
	return true;
}

bool CSteveMob::TeleportRandomly(float flRange)
{
	CNavArea *pStart = GetLastKnownArea();
	if (!pStart || IsDying())
		return false;
	CUtlVector<CNavArea *> areas;
	CollectSurroundingAreas(&areas, pStart, flRange * STEVE_BLOCK_HU, 32.0f * STEVE_BLOCK_HU, 32.0f * STEVE_BLOCK_HU);
	for (int nTry = 0; nTry < 16 && areas.Count() > 0; ++nTry) // (Minecraft tries 64 spots)
	{
		CNavArea *pArea = areas[RandomInt(0, areas.Count() - 1)];
		if (pArea == pStart || !m_pLocomotor->IsAreaTraversable(pArea))
			continue;
		if (TeleportTo(pArea->GetRandomPoint()))
			return true;
	}
	return false;
}

bool CSteveMob::TeleportTowards(CBaseEntity *pTarget)
{
	// The way back from the target's eye, normalised, as vanilla does: 16 blocks the other way (toward it), +-4 across, +-8 up.
	Vector vecDir = GetAbsOrigin() - pTarget->GetAbsOrigin();
	vecDir.NormalizeInPlace();
	const Vector vecGoal = GetAbsOrigin() + Vector(RandomFloat(-4.0f, 4.0f), RandomFloat(-4.0f, 4.0f), 0.0f) * STEVE_BLOCK_HU - vecDir * 16.0f * STEVE_BLOCK_HU;
	CNavArea *pArea = TheNavMesh->GetNearestNavArea(vecGoal, false, 6.0f * STEVE_BLOCK_HU);
	if (!pArea || !m_pLocomotor->IsAreaTraversable(pArea))
		return false;
	Vector vecPos;
	pArea->GetClosestPointOnArea(vecGoal, &vecPos);
	return TeleportTo(vecPos);
}

void CSteveMob::TickSounds(void)
{
	// Mob.baseTick: an ambient sound now and then (getAmbientSoundInterval 80 ticks).
	if (RandomInt(0, 999) < m_iAmbientSoundTime++)
	{
		m_iAmbientSoundTime = -80;
		EmitMobSound("ambient");
	}
	// Entity.move: a step sound every block walked on the ground.
	const Vector vecPos = GetAbsOrigin();
	if (!m_bRiding && GetLocomotionInterface()->IsOnGround()) // (a rider's chicken makes the steps)
		m_flWalkDist += (vecPos - m_vecLastPos).Length2D() / STEVE_BLOCK_HU;
	m_vecLastPos = vecPos;
	if (m_flWalkDist > m_flNextStep)
	{
		m_flNextStep = m_flWalkDist + 1.0f;
		EmitMobSound("step");
	}
}

// A shot that lands in a head counts as a headshot for the weapons that care (DMG_USE_HITLOCATIONS: the
// sniper rifle, Ambassador and the like), as CTFPlayer::TraceAttack does: a crit, which OnTakeDamage_Alive triples.
void CSteveMob::TraceAttack(const CTakeDamageInfo &info, const Vector &vecDir, trace_t *ptr, CDmgAccumulator *pAccumulator)
{
	CTakeDamageInfo adjusted = info;
	CTFPlayer *pAttacker = ToTFPlayer(info.GetAttacker());
	if ((info.GetDamageType() & DMG_USE_HITLOCATIONS) && pAttacker && !IsDying() &&
		steve::mobHeadHit(GetMobType(), m_bBaby, SourceToSteve(GetAbsOrigin()), GetMinecraftYaw(), SourceToSteve(ptr->endpos), 0.05))
	{
		CTFWeaponBase *pWeapon = pAttacker->GetActiveTFWeapon();
		if (!pWeapon || pWeapon->CanFireCriticalShot(true, this))
		{
			adjusted.AddDamageType(DMG_CRITICAL);
			adjusted.SetDamageCustom(TF_DMG_CUSTOM_HEADSHOT);
			if (pWeapon)
				pWeapon->WeaponSound(BURST);
		}
	}
	BaseClass::TraceAttack(adjusted, vecDir, ptr, pAccumulator);
}

int CSteveMob::OnTakeDamage_Alive(const CTakeDamageInfo &info)
{
	// Teammates can't hurt it.
	if (info.GetAttacker() && info.GetAttacker() != this && info.GetAttacker()->GetTeamNumber() == GetTeamNumber())
		return 0;
	if (IsDying())
		return 0;
	// The payload cart: func_tracktrain crushes whatever blocks it (Blocked), sparing only players. Mobs are
	// spared too, and shoved out of its way as it would push a player, so they can't hold it up either.
	// (Hurt triggers riding on the cart, which some maps have, are ignored.)
	CBaseEntity *pInflictor = info.GetInflictor();
	if (pInflictor)
	{
		if (dynamic_cast<CFuncTrackTrain *>(pInflictor))
		{
			ShoveFromCart(pInflictor);
			return 0;
		}
		if (FClassnameIs(pInflictor, "trigger_hurt") && dynamic_cast<CFuncTrackTrain *>(pInflictor->GetMoveParent()))
			return 0;
	}
	// The chicken outlives its rider (and the map's kill triggers): nothing hurts it.
	if (GetMobType() == steve::MobType::Chicken)
		return 0;
	// EntityType.WITHER_SKELETON, WITHER and MAGMA_CUBE are fireImmune.
	if ((GetMobType() == steve::MobType::WitherSkeleton || GetMobType() == steve::MobType::Wither || GetMobType() == steve::MobType::MagmaCube) &&
		(info.GetDamageType() & DMG_BURN))
		return 0;

	// Enderman.hurtServer: a projectile does nothing to it; it teleports away instead (flames aren't projectiles).
	if (GetMobType() == steve::MobType::Enderman && pInflictor && pInflictor != info.GetAttacker() &&
		(dynamic_cast<CBaseProjectile *>(pInflictor) || dynamic_cast<CBaseGrenade *>(pInflictor) || FClassnameIs(pInflictor, "steve_arrow") ||
		 FClassnameIs(pInflictor, "steve_fireball") || FClassnameIs(pInflictor, "steve_ender_pearl")))
	{
		TeleportRandomly(steve_mob_enderman_teleport_range.GetFloat());
		return 0;
	}

	if (info.GetDamageType() & DMG_IGNITE)
		SetBurning(info.GetAttacker());

	CTakeDamageInfo adjusted = info;
	if (GetMobType() == steve::MobType::Wither)
	{
		// WitherEntity.hurt: nothing hurts it while it spawns. Hurt, it breaks out of whatever is round it.
		if (m_Wither.invulnerable())
			return 0;
		m_Wither.hurt();
		// Its shield, below half health: bullets do half (explosions are the way to finish it).
		if (IsPowered() && (info.GetDamageType() & (DMG_BULLET | DMG_BUCKSHOT)))
			adjusted.SetDamage(adjusted.GetDamage() * 0.5f);
	}
	// GhastEntity.hurt: a fireball sent by a player (Steve's fire charge, or one a Pyro reflected) kills it.
	if (GetMobType() == steve::MobType::Ghast && pInflictor && FClassnameIs(pInflictor, "steve_fireball") && ToBasePlayer(info.GetAttacker()))
		adjusted.SetDamage(1000.0f * TfScale());

	// Crits: only CTFPlayer applies them itself, so do it here (full crit 3x, mini-crit 1.35x).
	if (info.GetDamageType() & DMG_CRITICAL)
		adjusted.SetDamage(adjusted.GetDamage() * 3.0f);
	else if (info.GetCritType() == CTakeDamageInfo::CRIT_MINI)
		adjusted.SetDamage(adjusted.GetDamage() * 1.35f);

	// CombatRules.getDamageAfterAbsorb: its Minecraft armor, in half-hearts.
	const float flScale = TfScale();
	adjusted.SetDamage(steve::damageAfterArmor(adjusted.GetDamage() / flScale, Stats().armor) * flScale);
	if (adjusted.GetDamage() > 0.0f)
	{
		m_flHurtTime = gpGlobals->curtime;
		if (GetHealth() > adjusted.GetDamage())
			EmitMobSound("hurt");
	}
	const int nHealthBefore = GetHealth();
	const int nTaken = BaseClass::OnTakeDamage_Alive(adjusted);
	// The HUD's damage numbers listen for npc_hurt, as fired for Engineer's buildings (CBaseObject::OnTakeDamage).
	const int nDamage = nHealthBefore - GetHealth(); // the base returns 1/0, not the amount
	if (nDamage > 0)
	{
		if (IGameEvent *event = gameeventmanager->CreateEvent("npc_hurt"))
		{
			CTFPlayer *pTFAttacker = ToTFPlayer(info.GetAttacker());
			event->SetInt("entindex", entindex());
			event->SetInt("health", MAX(0, GetHealth()));
			event->SetInt("damageamount", nDamage);
			event->SetBool("crit", (info.GetDamageType() & DMG_CRITICAL) ? true : false);
			event->SetInt("attacker_player", pTFAttacker ? pTFAttacker->GetUserID() : 0);
			event->SetInt("weaponid", pTFAttacker && pTFAttacker->GetActiveTFWeapon() ? pTFAttacker->GetActiveTFWeapon()->GetWeaponID() : 0);
			gameeventmanager->FireEvent(event);
		}
	}
	return nTaken;
}

int CSteveMob::GetHornMode(void) const
{
	CTFPlayer *pOwner = GetOwnerPlayer();
	return pOwner ? pOwner->GetSteveHornMode() : 0;
}

bool CSteveMob::GetCommandWalkTo(Vector *pvecOut) const
{
	CTFPlayer *pOwner = GetOwnerPlayer();
	const int iMode = GetHornMode();
	if (iMode == 1)
		*pvecOut = pOwner->GetSteveHornTarget();
	else if (iMode == 3 && pOwner->IsAlive())
		*pvecOut = pOwner->GetAbsOrigin(); // no distance limit: the nav mesh path is computed from anywhere
	else
		return false;
	return true;
}

void CSteveMob::UpdateOnRemove(void)
{
	BaseClass::UpdateOnRemove();
}

void CSteveMob::Event_Killed(const CTakeDamageInfo &info)
{
	AnnounceDeath(info);
	EmitMobSound("death");
	m_flDeathTime = gpGlobals->curtime;
	if (GetMobType() == steve::MobType::MagmaCube)
		CubeSplit();
	Dismount();
	m_hMount = NULL; // a dead jockey falls off its chicken, which carries on without it
	m_bRiding = false;
	m_bAggressive = false;
	m_bOnFire = false;
	m_hTarget = NULL;
	AddSolidFlags(FSOLID_NOT_SOLID);
	m_takedamage = DAMAGE_NO;
	BaseClass::Event_Killed(info);
	// LivingEntity.tickDeath: removed when deathTime reaches 20. NextBot stops updating the dead,
	// so this can't wait for the behavior.
	SetContextThink(&CBaseEntity::SUB_Remove, gpGlobals->curtime + steve::kMobDeathTicks * STEVE_TICK_INTERVAL, "SteveMobRemove");
}

// Out of the payload cart's way (it calls this every tick it's blocked by the mob): a step to the side
// of the track the mob is already on, else ahead of the cart, else to the other side, wherever its box fits.
void CSteveMob::ShoveFromCart(CBaseEntity *pCart)
{
	Vector vecAway = WorldSpaceCenter() - pCart->WorldSpaceCenter();
	vecAway.z = 0.0f;
	vecAway.NormalizeInPlace();
	Vector vecAhead = pCart->GetAbsVelocity();
	vecAhead.z = 0.0f;
	if (vecAhead.NormalizeInPlace() < 1.0f)
		vecAhead = vecAway;
	Vector vecSide(-vecAhead.y, vecAhead.x, 0.0f);
	if (vecSide.Dot(vecAway) < 0.0f)
		vecSide = -vecSide;
	const Vector vecDirs[] = {vecSide, vecAhead, -vecSide, Vector(0, 0, 1)};
	CTraceFilterSkipTwoEntities filter(this, pCart, COLLISION_GROUP_NONE);
	// A big mob (the wither) needs a longer step than a zombie to be clear of the cart, so widen it until
	// the box fits somewhere rather than leaving the cart stuck behind it.
	const float flSteps[] = {16.0f, 32.0f, 64.0f, 128.0f, 256.0f};
	for (int s = 0; s < ARRAYSIZE(flSteps); ++s)
	{
		for (int i = 0; i < ARRAYSIZE(vecDirs); ++i)
		{
			const Vector vecFrom = GetAbsOrigin() + Vector(0, 0, 1.0f);
			const Vector vecTo = vecFrom + vecDirs[i] * flSteps[s];
			trace_t tr;
			UTIL_TraceHull(vecFrom, vecTo, WorldAlignMins(), WorldAlignMaxs(), MASK_NPCSOLID | CONTENTS_PLAYERCLIP, &filter, &tr);
			if (!tr.startsolid && !tr.allsolid && tr.fraction >= 1.0f)
			{
				SetAbsOrigin(vecTo);
				return;
			}
		}
	}
}

bool SteveIsMob(CBaseEntity *pEnt)
{
	return dynamic_cast<CSteveMob *>(pEnt) != NULL;
}

// Called from CFuncTrackTrain::Blocked: a mob in the cart's way is shoved aside instead of stopping it.
// Returns true if pOther is a mob (handled; the train must not damage or push it further).
bool SteveShoveMobFromTrain(CBaseEntity *pOther, CBaseEntity *pTrain)
{
	CSteveMob *pMob = dynamic_cast<CSteveMob *>(pOther);
	if (!pMob)
		return false;
	pMob->ShoveFromCart(pTrain);
	return true;
}

// The kill feed, as when an Engineer's building is destroyed (CBaseObject::Killed): "<killer> [weapon]
// <Mob> (<owner>)". Only for a player's kill; the death notice names the mob from its objecttype.
void CSteveMob::AnnounceDeath(const CTakeDamageInfo &info)
{
	CTFPlayer *pOwner = GetOwnerPlayer();
	CTFPlayer *pScorer = ToTFPlayer(info.GetAttacker());
	if (!pOwner || !pScorer || pScorer == pOwner || !TFGameRules())
		return;
	IGameEvent *event = gameeventmanager->CreateEvent("object_destroyed");
	if (!event)
		return;

	int iWeaponID = TF_WEAPON_NONE;
	const char *pszWeapon = TFGameRules()->GetKillingWeaponName(info, NULL, &iWeaponID);
	const char *pszWeaponLog = pszWeapon;
	CTFWeaponBase *pWeapon = dynamic_cast<CTFWeaponBase *>(pScorer->Weapon_OwnsThisID(iWeaponID));
	CEconItemView *pItem = pWeapon ? pWeapon->GetAttributeContainer()->GetItem() : NULL;
	if (pItem && pItem->GetStaticData())
	{
		if (pItem->GetStaticData()->GetIconClassname())
			pszWeapon = pItem->GetStaticData()->GetIconClassname();
		if (pItem->GetStaticData()->GetLogClassname())
			pszWeaponLog = pItem->GetStaticData()->GetLogClassname();
	}

	event->SetInt("userid", pOwner->GetUserID());
	event->SetInt("attacker", pScorer->GetUserID());
	event->SetString("weapon", pszWeapon);
	event->SetString("weapon_logclassname", pszWeaponLog);
	event->SetInt("weaponid", iWeaponID);
	event->SetInt("priority", 6);
	event->SetInt("objecttype", STEVE_MOB_OBJECTTYPE_BASE + (int)GetMobType());
	event->SetInt("index", entindex());
	event->SetBool("was_building", false);
	event->SetInt("team", GetTeamNumber());
	gameeventmanager->FireEvent(event);
}

//-----------------------------------------------------------------------------
// Skeleton: RangedBowAttackGoal. The goal runs while it has a target; it draws for 20 ticks, shoots,
// and waits 40 (Normal), strafing round targets within 15 blocks it has seen for a second.
//-----------------------------------------------------------------------------
void CSteveMob::SkeletonTick(CBaseCombatCharacter *pTarget)
{
	if (!pTarget)
	{
		if (m_bBowActive)
			m_Bow.stop();
		m_bBowActive = false;
		m_bAggressive = false;
		m_flDrawStart = 0.0f;
		m_BowMove = steve::BowBrain::Result();
		return;
	}
	m_bBowActive = true;
	m_bAggressive = true; // the bow pose
	// distanceToSqr(target.x, target.minY, target.z), in blocks.
	const double flDistSq = (pTarget->GetAbsOrigin() - GetAbsOrigin()).LengthSqr() / (STEVE_BLOCK_HU * STEVE_BLOCK_HU);
	const bool bWasDrawing = m_Bow.useTicks >= 0;
	m_BowMove = m_Bow.tick(flDistSq, IsLineOfSightClear(pTarget), RandomFloat(0.0f, 1.0f), RandomFloat(0.0f, 1.0f),
						   Max(1, RoundFloatToInt(steve::BowBrain::kAttackInterval / steve_mob_skeleton_fire_rate.GetFloat())));
	if (m_Bow.useTicks < 0)
		m_flDrawStart = 0.0f;
	else if (!bWasDrawing)
		m_flDrawStart = gpGlobals->curtime;
	if (m_BowMove.shoot)
		SkeletonShoot(pTarget, m_BowMove.power);
}

// AbstractSkeletonEntity.performRangedAttack: one of Steve's arrows, from its eye less 0.1, credited to its
// owner and scaled like the other mobs' hits.
void CSteveMob::SkeletonShoot(CBaseCombatCharacter *pTarget, float flPower)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid)
		return;
	steve::JavaRandom &random = pGrid->World().random();
	const steve::Vec3d from = SourceToSteve(EyePosition()) - steve::Vec3d{0.0, 0.1, 0.0};
	const double flHeight = (pTarget->WorldAlignMaxs().z - pTarget->WorldAlignMins().z) / STEVE_BLOCK_HU;
	const steve::Vec3d v = steve::skeletonArrowVelocity(from, SourceToSteve(pTarget->GetAbsOrigin()), flHeight, random);
	const double flBase = steve::skeletonArrowBaseDamage(flPower, random);
	CSteveArrowEntity::Launch(this, GetOwnerPlayer(), from.x, from.y, from.z, v.x, v.y, v.z, false, flBase,
							  TfScale() * SteveMobDamageScale(GetMobType()));
	EmitMobSound("shoot");
	if (steve_mob_debug.GetBool())
		Msg("steve_mob: skeleton #%d shot at %s (power %.2f)\n", entindex(), pTarget->IsPlayer() ? ToBasePlayer(pTarget)->GetPlayerName() : pTarget->GetClassname(), flPower);
}

//-----------------------------------------------------------------------------
// Creeper: CreeperSwellGoal and the fuse. It walks up (MeleeAttackGoal), stops within 3 blocks to swell,
// and goes off 30 ticks later, unless its target gets 7 blocks away or out of sight first.
//-----------------------------------------------------------------------------
void CSteveMob::CreeperTick(CBaseCombatCharacter *pTarget)
{
	const double flDistSq = pTarget ? (pTarget->GetAbsOrigin() - GetAbsOrigin()).LengthSqr() / (STEVE_BLOCK_HU * STEVE_BLOCK_HU) : -1.0;
	const steve::CreeperBrain::Result r = m_Creeper.tick(pTarget != NULL, flDistSq, pTarget && IsLineOfSightClear(pTarget), steve_mob_creeper_fuse_speed.GetInt());
	m_flSwelling = (float)m_Creeper.swell / (float)(steve::CreeperBrain::kMaxSwell - 2);
	m_bAggressive = false;
	if (r.primed)
		EmitMobSound("primed");
	if (r.explode)
		CreeperExplode();
}

// CreeperEntity.explodeCreeper: a radius-3 blast that breaks blocks, credited to its owner (so his team is
// spared, as from his TNT), then it's gone. The damage is scaled like a mob's hit, not like TNT.
void CSteveMob::CreeperExplode(void)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	steve::BlockOwner owner;
	CTFPlayer *pOwner = GetOwnerPlayer();
	owner.playerId = pOwner ? pOwner->entindex() : -1;
	owner.team = GetTeamNumber();
	const steve::Vec3d center = SourceToSteve(GetAbsOrigin());
	const float flScale = TfScale() * SteveMobDamageScale(GetMobType());
	// Out of the way first: the blast mustn't count it. (It's still there to be the inflictor, so the kill
	// feed shows the creeper; UTIL_Remove takes it at the end of the frame.)
	m_takedamage = DAMAGE_NO;
	AddSolidFlags(FSOLID_NOT_SOLID);
	UTIL_Remove(this);
	if (pGrid)
		pGrid->World().explode(center, steve::CreeperBrain::kExplosionRadius, owner, flScale, entindex());
	if (steve_mob_debug.GetBool())
		Msg("steve_mob: creeper #%d exploded\n", entindex());
}

//-----------------------------------------------------------------------------
// Flying (the ghast and the wither): Entity.move with its motion for this tick, Y first, then X and Z,
// each stopped by whatever its movement hull hits (that part of the motion is lost, as in Minecraft).
//-----------------------------------------------------------------------------
void CSteveMob::FlyMove(bool &bOnGround)
{
	const float flHalf = SteveMobMoveHalfWidth(GetMobType());
	const Vector vecMins(-flHalf, -flHalf, 0.0f), vecMaxs(flHalf, flHalf, SteveMobMoveHeight(GetMobType()));
	CTraceFilterSimple filter(this, COLLISION_GROUP_NONE);
	const Vector vecMotion = SteveMotionToSource(m_flyVelocity);
	Vector vecPos = GetAbsOrigin();
	bOnGround = false;
	for (int axis = 0; axis < 3; ++axis)
	{
		const int c = axis == 0 ? 2 : axis == 1 ? 0
												: 1; // Source z (Minecraft y), then x, then y (Minecraft z)
		if (vecMotion[c] == 0.0f)
			continue;
		Vector vecTo = vecPos;
		vecTo[c] += vecMotion[c];
		trace_t tr;
		UTIL_TraceHull(vecPos, vecTo, vecMins, vecMaxs, MASK_NPCSOLID | CONTENTS_PLAYERCLIP, &filter, &tr);
		if (tr.startsolid)
			continue;
		vecPos = tr.endpos;
		if (tr.fraction < 1.0f)
		{
			if (c == 2 && vecMotion[c] < 0.0f)
				bOnGround = true;
			// Lose that part of the motion.
			if (c == 2)
				m_flyVelocity.y = 0.0;
			else if (c == 0)
				m_flyVelocity.x = 0.0;
			else
				m_flyVelocity.z = 0.0;
		}
	}
	SetAbsOrigin(vecPos);
}

void CSteveMob::SetMinecraftYaw(float flYaw)
{
	SetAbsAngles(QAngle(0.0f, AngleNormalize(-90.0f - flYaw), 0.0f));
}

//-----------------------------------------------------------------------------
// Ghast: RandomFlyGoal and its move controller drift it about; LookAroundGoal faces its target (or the way
// it's going); FireballAttackGoal charges and spits fireballs at targets in sight within 64 blocks.
//-----------------------------------------------------------------------------
void CSteveMob::GhastTick(CBaseCombatCharacter *pTarget)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid)
		return;
	steve::JavaRandom &random = pGrid->World().random();

	// MoveHelperController.canReach: its box, stepped a block at a time toward the spot, stays clear.
	const float flHalf = SteveMobMoveHalfWidth(GetMobType());
	const Vector vecMins(-flHalf, -flHalf, 0.0f), vecMaxs(flHalf, flHalf, SteveMobMoveHeight(GetMobType()));
	CTraceFilterSimple filter(this, COLLISION_GROUP_NONE);
	const Vector vecStart = GetAbsOrigin();
	const steve::Vec3d impulse = m_GhastFlight.tick(SourceToSteve(vecStart), random, [&](const steve::Vec3d &dir, int nBlocks)
													{
		const Vector vecStep = SteveMotionToSource( dir );
		Vector vecAt = vecStart;
		for ( int i = 1; i < nBlocks; ++i )
		{
			vecAt += vecStep;
			trace_t tr;
			UTIL_TraceHull( vecAt, vecAt, vecMins, vecMaxs, MASK_NPCSOLID | CONTENTS_PLAYERCLIP, &filter, &tr );
			if ( tr.startsolid || tr.allsolid )
				return false;
		}
		return true; });
	Vector vecCommand;
	if (!GetCommandWalkTo(&vecCommand) && GetHornMode() != 2) // Target / Return steer it instead (AITick); Stop holds it
		m_flyVelocity = m_flyVelocity + impulse;
	bool bOnGround = false;
	FlyMove(bOnGround);
	m_flyVelocity = m_flyVelocity * steve::kFlyingFriction;

	// LookAroundGoal.
	const double flDistSq = pTarget ? (pTarget->GetAbsOrigin() - GetAbsOrigin()).LengthSqr() / (STEVE_BLOCK_HU * STEVE_BLOCK_HU) : 0.0;
	if (pTarget && flDistSq < 4096.0)
	{
		const Vector vecTo = pTarget->GetAbsOrigin() - GetAbsOrigin();
		SetMinecraftYaw((float)(-atan2((double)vecTo.x, (double)-vecTo.y) * 180.0 / M_PI));
	}
	else if (!pTarget && (m_flyVelocity.x * m_flyVelocity.x + m_flyVelocity.z * m_flyVelocity.z) > 1.0e-6)
	{
		SetMinecraftYaw((float)(-atan2(m_flyVelocity.x, m_flyVelocity.z) * 180.0 / M_PI));
	}

	// FireballAttackGoal.
	const steve::GhastAttack::Result r = m_GhastAttack.tick(pTarget != NULL, flDistSq, pTarget && IsLineOfSightClear(pTarget), steve_mob_ghast_fire_rate.GetInt());
	m_bCharging = pTarget && m_GhastAttack.charging();
	if (r.warn)
		EmitMobSound("warn");
	if (r.shoot && pTarget)
	{
		steve::Vec3d from, toward;
		const double flHeight = (pTarget->WorldAlignMaxs().z - pTarget->WorldAlignMins().z) / STEVE_BLOCK_HU;
		steve::ghastFireballAim(SourceToSteve(GetAbsOrigin()), GetMinecraftYaw(), SourceToSteve(pTarget->GetAbsOrigin()), flHeight, from, toward);
		CSteveFireballEntity::LaunchMob(this, GetOwnerPlayer(), STEVE_FIREBALL_GHAST, SteveToSource(from), SteveMotionToSource(toward),
										TfScale() * SteveMobDamageScale(GetMobType()));
		EmitMobSound("shoot");
		if (steve_mob_debug.GetBool())
			Msg("steve_mob: ghast #%d fired at %s\n", entindex(), pTarget->IsPlayer() ? ToBasePlayer(pTarget)->GetPlayerName() : pTarget->GetClassname());
	}
}

//-----------------------------------------------------------------------------
// Wither: WitherEntity.customServerAiStep (its spawning, the side heads, breaking blocks, healing), the main
// head's RangedAttackGoal, and aiStep's flight: it hangs 5 blocks over its target (level with it once
// shielded), closing in to within 3 blocks, under gravity.
//-----------------------------------------------------------------------------
void CSteveMob::WitherTick(CBaseCombatCharacter *pTarget)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid)
		return;
	steve::JavaRandom &random = pGrid->World().random();
	const steve::Vec3d feet = SourceToSteve(GetAbsOrigin());
	const bool bSpawning = m_Wither.invulnerable();

	const double flDistSq = pTarget ? (pTarget->GetAbsOrigin() - GetAbsOrigin()).LengthSqr() / (STEVE_BLOCK_HU * STEVE_BLOCK_HU) : 0.0;
	const steve::WitherBrain::Result r = m_Wither.tick(pTarget != NULL, flDistSq, pTarget && IsLineOfSightClear(pTarget));
	if (r.heal > 0.0f)
		TakeHealth(r.heal * TfScale(), DMG_GENERIC);
	if (r.spawnBlast)
	{
		m_flSpawnEnd = 0.0f;
		EmitMobSound("spawn");
		const steve::Vec3d eye = SourceToSteve(EyePosition());
		CTFPlayer *pOwner = GetOwnerPlayer();
		pGrid->World().explode(eye, steve::WitherBrain::kSpawnExplosionRadius,
							   steve::BlockOwner{pOwner ? pOwner->entindex() : -1, GetTeamNumber()},
							   TfScale() * SteveMobDamageScale(GetMobType()), entindex());
	}
	if (r.destroyBlocks)
		WitherBreakBlocks();
	if (r.mainShot && pTarget)
	{
		// performRangedAttack(0, target): at half its eye height; one in a thousand is a dangerous skull.
		const Vector vecAt = pTarget->GetAbsOrigin() + Vector(0, 0, (pTarget->EyePosition().z - pTarget->GetAbsOrigin().z) * 0.5f);
		WitherShootAt(0, SourceToSteve(vecAt), random.nextFloat() < 0.001f);
	}

	// The side heads.
	for (int i = 0; i < 2; ++i)
	{
		CBaseCombatCharacter *pHead = m_hHeadTarget[i].Get();
		const bool bUsable = pHead && IsValidTarget(pHead) &&
							 (pHead->GetAbsOrigin() - GetAbsOrigin()).LengthSqr() <= 900.0f * STEVE_BLOCK_HU * STEVE_BLOCK_HU &&
							 IsLineOfSightClear(pHead);
		const steve::WitherBrain::HeadAction a = m_Wither.headTick(i, pHead != NULL, bUsable, random);
		if (a.idleShot)
		{
			const steve::Vec3d at{feet.x + (random.nextDouble() * 2.0 - 1.0) * 10.0, feet.y + (random.nextDouble() * 2.0 - 1.0) * 5.0,
								  feet.z + (random.nextDouble() * 2.0 - 1.0) * 10.0};
			WitherShootAt(i + 1, at, true);
		}
		if (a.shoot && pHead)
		{
			const Vector vecAt = pHead->GetAbsOrigin() + Vector(0, 0, (pHead->EyePosition().z - pHead->GetAbsOrigin().z) * 0.5f);
			WitherShootAt(i + 1, SourceToSteve(vecAt), false);
		}
		if (a.dropTarget)
			m_hHeadTarget[i] = NULL;
		if (a.pickTarget)
			m_hHeadTarget[i] = WitherPickHeadTarget();
	}

	// aiStep: steer, then move and fall (LivingEntity.travel).
	steve::Vec3d targetFeet{0.0, 0.0, 0.0};
	if (pTarget)
		targetFeet = SourceToSteve(pTarget->GetAbsOrigin());
	if (GetHornMode() == 2)
		m_flyVelocity = steve::Vec3d{0.0, 0.0, 0.0}; // goat horn "Stop": it stays where it is, still shooting
	else
		m_flyVelocity = steve::witherSteer(m_flyVelocity, feet, pTarget && !bSpawning, targetFeet, IsPowered());
	if (m_flyVelocity.x * m_flyVelocity.x + m_flyVelocity.z * m_flyVelocity.z > 0.05)
		SetMinecraftYaw((float)(atan2(m_flyVelocity.z, m_flyVelocity.x) * 180.0 / M_PI) - 90.0f);
	bool bOnGround = false;
	FlyMove(bOnGround);
	m_flyVelocity = steve::witherDrag(m_flyVelocity, bOnGround);

	// Where the side heads look: at their targets, else ahead (turning 10 degrees a tick, 40 up or down).
	const float flBodyYaw = GetMinecraftYaw();
	for (int i = 0; i < 2; ++i)
	{
		CBaseCombatCharacter *pHead = m_hHeadTarget[i].Get();
		if (pHead)
		{
			const steve::Vec3d head = steve::witherHeadPos(i + 1, SourceToSteve(GetAbsOrigin()), flBodyYaw);
			const steve::Vec3d eye = SourceToSteve(pHead->EyePosition());
			const double dx = eye.x - head.x, dy = eye.y - head.y, dz = eye.z - head.z;
			const float flYaw = (float)(atan2(dz, dx) * 180.0 / M_PI) - 90.0f;
			const float flPitch = (float)-(atan2(dy, sqrt(dx * dx + dz * dz)) * 180.0 / M_PI);
			m_flHeadPitch[i] = steve::witherRotlerp(m_flHeadPitch[i], flPitch, 40.0f);
			m_flHeadYaw[i] = steve::witherRotlerp(m_flHeadYaw[i], flYaw, 10.0f);
		}
		else
		{
			m_flHeadYaw[i] = steve::witherRotlerp(m_flHeadYaw[i], flBodyYaw, 10.0f);
		}
		m_flSideHeads.Set(i * 2, AngleNormalize(m_flHeadYaw[i] - flBodyYaw));
		m_flSideHeads.Set(i * 2 + 1, m_flHeadPitch[i]);
	}
}

// WitherEntity.performRangedAttack(head, x, y, z, dangerous): a skull from that head toward the point.
void CSteveMob::WitherShootAt(int iHead, const steve::Vec3d &at, bool bDangerous)
{
	const steve::Vec3d from = steve::witherHeadPos(iHead, SourceToSteve(GetAbsOrigin()), GetMinecraftYaw());
	const steve::Vec3d toward{at.x - from.x, at.y - from.y, at.z - from.z};
	CSteveFireballEntity::LaunchMob(this, GetOwnerPlayer(), bDangerous ? STEVE_FIREBALL_SKULL_DANGEROUS : STEVE_FIREBALL_SKULL,
									SteveToSource(from), SteveMotionToSource(toward), TfScale() * SteveMobDamageScale(GetMobType()));
	EmitMobSound("shoot");
}

// A side head's new target: a random enemy it can see within 20 blocks across and 8 up or down of its box
// (up to ten tries, as the vanilla loop does).
CBaseCombatCharacter *CSteveMob::WitherPickHeadTarget(void)
{
	CUtlVector<CBaseCombatCharacter *> candidates;
	const Vector vecMins = GetAbsOrigin() + WorldAlignMins() - Vector(20, 20, 8) * STEVE_BLOCK_HU;
	const Vector vecMaxs = GetAbsOrigin() + WorldAlignMaxs() + Vector(20, 20, 8) * STEVE_BLOCK_HU;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		CBasePlayer *pPlayer = UTIL_PlayerByIndex(i);
		if (pPlayer && pPlayer->IsAlive())
			candidates.AddToTail(pPlayer);
	}
	SteveServer_CollectMobs(&candidates);
	for (int i = candidates.Count() - 1; i >= 0; --i)
	{
		CBaseCombatCharacter *p = candidates[i];
		const Vector &o = p->GetAbsOrigin();
		if (p == this || !IsValidTarget(p) || o.x < vecMins.x || o.y < vecMins.y || o.z < vecMins.z || o.x > vecMaxs.x || o.y > vecMaxs.y || o.z > vecMaxs.z)
			candidates.Remove(i);
	}
	CSteveGrid *pGrid = CSteveGrid::Get();
	for (int n = 0; n < 10 && candidates.Count() > 0 && pGrid; ++n)
	{
		const int i = pGrid->World().random().nextInt(candidates.Count());
		if (IsLineOfSightClear(candidates[i]))
			return candidates[i];
		candidates.Remove(i);
	}
	return NULL;
}

// Hurt a second ago: it breaks the blocks of Steve's grid around it, 3 across and 4 up from its feet.
void CSteveMob::WitherBreakBlocks(void)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid)
		return;
	const steve::Vec3d feet = SourceToSteve(GetAbsOrigin());
	const int x0 = (int)floor(feet.x), y0 = (int)floor(feet.y), z0 = (int)floor(feet.z);
	bool bBroke = false;
	for (int dx = -1; dx <= 1; ++dx)
		for (int dz = -1; dz <= 1; ++dz)
			for (int dy = 0; dy <= 3; ++dy)
				bBroke = pGrid->World().removeBlock(steve::BlockPos{x0 + dx, y0 + dy, z0 + dz}) || bBroke;
	if (bBroke)
		EmitMobSound("break_block");
}

//-----------------------------------------------------------------------------
// The spawn egg (SpawnEggItem.useOn): right-click the floor, or a wall to put the mob
// at its foot. Returns true when a mob was spawned; says why not otherwise.
//-----------------------------------------------------------------------------
// How many live mobs of steve::MobType iMob the player owns, for the HUD's egg grid.
int SteveServer_CountMobs(CTFPlayer *pPlayer, int iMob)
{
	int n = 0;
	for (int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i)
	{
		CSteveMob *pMob = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[i]);
		if (pMob->GetOwnerPlayer() == pPlayer && (int)pMob->GetMobType() == iMob && !pMob->IsSplitCube() && !pMob->IsDying() && !pMob->IsMarkedForDeletion())
			++n;
	}
	return n;
}

// The health of the weakest live mob of steve::MobType iMob the player owns, as 0-255 of its maximum (1 at the least while
// alive, 254 at the most while hurt, so any damage shows the bar like ItemStack.isBarVisible), or 0 with none: the egg grid's durability bar.
int SteveServer_LowMobHealth(CTFPlayer *pPlayer, int iMob)
{
	float flLow = 2.0f;
	for (int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i)
	{
		CSteveMob *pMob = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[i]);
		if (pMob->GetOwnerPlayer() == pPlayer && (int)pMob->GetMobType() == iMob && !pMob->IsSplitCube() && !pMob->IsDying() && !pMob->IsMarkedForDeletion())
			flLow = MIN(flLow, (float)pMob->GetHealth() / MAX(1, pMob->GetMaxHealth()));
	}
	if (flLow > 1.0f)
		return 0;
	return flLow >= 1.0f ? 255 : clamp((int)(flLow * 255.0f + 0.5f), 1, 254);
}

// Why the last SteveServer_UseSpawnEgg returned false (steve_spawn_mob prints it).
static char s_szSpawnFail[200];

static bool SpawnFail(CTFPlayer *pPlayer, const char *pszFmt, ...)
{
	va_list args;
	va_start(args, pszFmt);
	V_vsnprintf(s_szSpawnFail, sizeof(s_szSpawnFail), pszFmt, args);
	va_end(args);
	return false;
}

// Whether a mob of this type can be put where the player is aiming, and where: every check a spawn makes, none of its effects.
// SteveServer_UseSpawnEgg makes the mob only if this says yes, and the Spawn Egg Chicken's see-through copy shows only if it does.
bool SteveServer_SpawnSite(CTFPlayer *pPlayer, steve::MobType type, Vector &vecPos)
{
	s_szSpawnFail[0] = '\0';
	if (!pPlayer)
		return SpawnFail(pPlayer, "no player");
	if (TheNavMesh->GetNavAreaCount() == 0)
		return SpawnFail(pPlayer, "this map has no navigation mesh");

	char szFail[200];
	const float flReach = s_flSpawnReach > 0.0f ? s_flSpawnReach : steve_mob_spawn_reach.GetFloat();
	if (!SteveMobSpawnSite(pPlayer, type, flReach, vecPos, szFail, sizeof(szFail)))
		return SpawnFail(pPlayer, "%s", szFail); // the spot is the same one the Crafter's client shows the mob at

	if (!steve_ignore_nobuild.GetBool() && (PointInRespawnRoom(NULL, vecPos + Vector(0, 0, 8), false) || PointInNoBuildForSteve(vecPos + Vector(0, 0, 8), s_iSpawnTeam ? s_iSpawnTeam : pPlayer->GetTeamNumber())))
		return SpawnFail(pPlayer, "respawn rooms and no-build zones don't allow mobs (steve_ignore_nobuild 1 lifts it)");
	if (!TheNavMesh->GetNearestNavArea(vecPos, true, 2.0f * STEVE_BLOCK_HU, false, false))
		return SpawnFail(pPlayer, "no navigation mesh within 2 blocks of (%.0f %.0f %.0f): the mob couldn't walk", vecPos.x, vecPos.y, vecPos.z);
	return true;
}

bool SteveServer_UseSpawnEgg(CTFPlayer *pPlayer, steve::MobType type)
{
	Vector vecPos;
	if (!SteveServer_SpawnSite(pPlayer, type, vecPos))
	{
		if (pPlayer)
			SteveServer_Deny(pPlayer);
		return false;
	}

	// Mobs spawned from an egg face away from the player, as they do in Minecraft.
	const bool bJockey = type == steve::MobType::Zombie && RandomFloat(0.0f, 1.0f) < steve_mob_jockey_chance.GetFloat();
	if (!(bJockey ? CSteveMob::CreateJockey(vecPos, pPlayer->EyeAngles().y, pPlayer)
				  : CSteveMob::Create(type, vecPos, pPlayer->EyeAngles().y, pPlayer)))
	{
		SpawnFail(pPlayer, "the %s entity could not be created", steve::mobStats(type).name);
		SteveServer_Deny(pPlayer);
		return false;
	}
	return true;
}

// Testing: spawn a mob where the player is looking, ignoring cooldowns.
CON_COMMAND_F(steve_spawn_mob, "steve_spawn_mob <zombie|skeleton|...> [red|blue]: spawn one of Steve's mobs where you're looking, on your team or the one given.", FCVAR_CHEAT)
{
	CTFPlayer *pPlayer = ToTFPlayer(UTIL_GetCommandClient());
	if (!pPlayer)
		return;
	const char *pszName = args.ArgC() > 1 ? args.Arg(1) : "zombie";
	const char *pszTeam = args.ArgC() > 2 ? args.Arg(2) : "";
	int iTeam = 0;
	if (FStrEq(pszTeam, "red"))
		iTeam = TF_TEAM_RED;
	else if (FStrEq(pszTeam, "blue") || FStrEq(pszTeam, "blu"))
		iTeam = TF_TEAM_BLUE;
	else if (pszTeam[0])
	{
		Msg("steve_spawn_mob: team must be red or blue, not %s\n", pszTeam);
		return;
	}
	for (int i = 0; i < (int)steve::MobType::Total; ++i)
	{
		if (FStrEq(pszName, steve::mobStats((steve::MobType)i).name))
		{
			s_flSpawnReach = 64.0f;
			s_iSpawnTeam = iTeam ? iTeam : pPlayer->GetTeamNumber(); // also frees the mob from needing a Crafter owner
			const bool bSpawned = SteveServer_UseSpawnEgg(pPlayer, (steve::MobType)i);
			s_iSpawnTeam = 0;
			s_flSpawnReach = 0.0f;
			if (bSpawned)
				Msg("steve_spawn_mob: spawned %s (%d mobs now)\n", pszName, ISteveMobAutoList::AutoList().Count());
			else
				Msg("steve_spawn_mob: %s failed: %s\n", pszName, s_szSpawnFail);
			return;
		}
	}
	Msg("steve_spawn_mob: unknown mob %s\n", pszName);
}

// Testing: list the live mobs.
CON_COMMAND_F(steve_mobs, "List Steve's mobs: type, team, health, position, target.", FCVAR_CHEAT)
{
	Msg("steve_mobs: %d\n", ISteveMobAutoList::AutoList().Count());
	for (int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i)
	{
		CSteveMob *pMob = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[i]);
		CBaseCombatCharacter *pTarget = pMob->GetTarget();
		const Vector &v = pMob->GetAbsOrigin();
		CTFNavArea *pArea = (CTFNavArea *)pMob->GetLastKnownArea();
		Msg("  #%d %s team %d hp %d/%d at (%.0f %.0f %.0f) speed %.0f target %s%s owner %s updates %d area %d%s\n", pMob->entindex(), pMob->Stats().name,
			pMob->GetTeamNumber(), pMob->GetHealth(), pMob->GetMaxHealth(), v.x, v.y, v.z, pMob->GetAbsVelocity().Length2D(),
			pTarget ? (pTarget->IsPlayer() ? ToBasePlayer(pTarget)->GetPlayerName() : pTarget->GetClassname()) : "none",
			pMob->IsDying() ? " DYING" : "", pMob->GetOwnerPlayer() ? pMob->GetOwnerPlayer()->GetPlayerName() : "none",
			pMob->m_nDebugUpdates, pArea ? (int)pArea->GetID() : -1,
			pArea && pArea->HasAttributeTF(TF_NAV_SPAWN_ROOM_BLUE | TF_NAV_SPAWN_ROOM_RED) ? " (spawn room)" : "");
	}
}

// Testing: put a player <blocks> in front of you, on the floor (to give mobs a target).
CON_COMMAND_F(steve_mob_test_bring, "steve_mob_test_bring <player name> <blocks> [mob]: move a player in front of you (or of the first mob).", FCVAR_CHEAT)
{
	CTFPlayer *pPlayer = ToTFPlayer(UTIL_GetCommandClient());
	if (!pPlayer || args.ArgC() < 3)
		return;
	CBasePlayer *pTarget = UTIL_PlayerByName(args.Arg(1));
	if (!pTarget)
	{
		Msg("steve_mob_test_bring: no player %s\n", args.Arg(1));
		return;
	}
	// From you, along your view; or with "mob", from the first mob along its facing.
	CBaseEntity *pFrom = pPlayer;
	QAngle angFrom(0, pPlayer->EyeAngles().y, 0);
	if (args.ArgC() > 3 && FStrEq(args.Arg(3), "mob") && ISteveMobAutoList::AutoList().Count() > 0)
	{
		pFrom = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[0]);
		angFrom = QAngle(0, pFrom->GetAbsAngles().y, 0);
	}
	Vector vecFwd;
	AngleVectors(angFrom, &vecFwd);
	const Vector vecAbove = pFrom->GetAbsOrigin() + vecFwd * atof(args.Arg(2)) * STEVE_BLOCK_HU + Vector(0, 0, 32);
	trace_t tr;
	UTIL_TraceHull(vecAbove, vecAbove - Vector(0, 0, 256), VEC_HULL_MIN, VEC_HULL_MAX, MASK_PLAYERSOLID, pTarget, COLLISION_GROUP_PLAYER_MOVEMENT, &tr);
	pTarget->Teleport(&tr.endpos, NULL, &vec3_origin);
	Msg("steve_mob_test_bring: %s to (%.0f %.0f %.0f)\n", pTarget->GetPlayerName(), tr.endpos.x, tr.endpos.y, tr.endpos.z);
}

// Testing: hurt every mob, from you, as a melee hit would.
CON_COMMAND_F(steve_mob_test_hurt, "steve_mob_test_hurt <damage>: damage every one of Steve's mobs.", FCVAR_CHEAT)
{
	const float flDamage = args.ArgC() > 1 ? atof(args.Arg(1)) : 40.0f;
	for (int i = ISteveMobAutoList::AutoList().Count() - 1; i >= 0; --i)
	{
		CSteveMob *pMob = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[i]);
		// From the world: a teammate (the player) can't hurt it.
		CTakeDamageInfo info(GetWorldEntity(), GetWorldEntity(), flDamage, DMG_CLUB);
		info.SetDamagePosition(pMob->WorldSpaceCenter());
		pMob->TakeDamage(info);
		Msg("steve_mob_test_hurt: #%d now %d hp%s\n", pMob->entindex(), pMob->GetHealth(), pMob->IsDying() ? " (dying)" : "");
	}
}

// Testing: move to the biggest dry nav area near you that isn't a spawn room, facing along it.
CON_COMMAND_F(steve_mob_test_arena, "Move to a big open nav area near you (outside spawn rooms), to test mobs.", FCVAR_CHEAT)
{
	CTFPlayer *pPlayer = ToTFPlayer(UTIL_GetCommandClient());
	if (!pPlayer)
		return;
	CNavArea *pBest = NULL;
	float flBestSize = 0.0f;
	FOR_EACH_VEC(TheNavAreas, i)
	{
		CTFNavArea *pArea = (CTFNavArea *)TheNavAreas[i];
		if (pArea->HasAttributeTF(TF_NAV_SPAWN_ROOM_BLUE | TF_NAV_SPAWN_ROOM_RED) || pArea->IsUnderwater())
			continue;
		if ((pArea->GetCenter() - pPlayer->GetAbsOrigin()).IsLengthGreaterThan(2000.0f))
			continue;
		const float flSize = MAX(pArea->GetSizeX(), pArea->GetSizeY());
		if (flSize > flBestSize)
		{
			pBest = pArea;
			flBestSize = flSize;
		}
	}
	if (!pBest)
	{
		Msg("steve_mob_test_arena: no area found\n");
		return;
	}
	// Stand at one end, looking along its long side.
	const bool bAlongX = pBest->GetSizeX() >= pBest->GetSizeY();
	Vector vecPos = pBest->GetCenter();
	if (bAlongX)
		vecPos.x = pBest->GetCorner(NORTH_WEST).x + 48.0f;
	else
		vecPos.y = pBest->GetCorner(NORTH_WEST).y + 48.0f;
	vecPos.z = pBest->GetZ(vecPos) + 2.0f;
	const QAngle ang(60.0f, bAlongX ? 0.0f : 90.0f, 0.0f);
	pPlayer->Teleport(&vecPos, &ang, &vec3_origin);
	pPlayer->SnapEyeAngles(ang);
	Msg("steve_mob_test_arena: area %d (%.0f x %.0f) at (%.0f %.0f %.0f)\n", pBest->GetID(), pBest->GetSizeX(), pBest->GetSizeY(), vecPos.x, vecPos.y, vecPos.z);
}

// Testing: look up or down without turning.
CON_COMMAND_F(steve_mob_test_pitch, "steve_mob_test_pitch <pitch>: look up or down, keeping your yaw.", FCVAR_CHEAT)
{
	CTFPlayer *pPlayer = ToTFPlayer(UTIL_GetCommandClient());
	if (!pPlayer || args.ArgC() < 2)
		return;
	QAngle ang = pPlayer->EyeAngles();
	ang.x = atof(args.Arg(1));
	pPlayer->SnapEyeAngles(ang);
}

// Testing: stand <blocks> to the side of the first mob, looking at it.
CON_COMMAND_F(steve_mob_test_view, "steve_mob_test_view <blocks>: look at the first mob from the side.", FCVAR_CHEAT)
{
	CTFPlayer *pPlayer = ToTFPlayer(UTIL_GetCommandClient());
	if (!pPlayer || ISteveMobAutoList::AutoList().Count() == 0)
		return;
	CSteveMob *pMob = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[0]);
	Vector vecFwd, vecRight;
	AngleVectors(pMob->GetAbsAngles(), &vecFwd, &vecRight, NULL);
	const float flDist = (args.ArgC() > 1 ? atof(args.Arg(1)) : 3.0f) * STEVE_BLOCK_HU;
	// In front and to the right, so its face and raised arms show.
	Vector vecPos = pMob->GetAbsOrigin() + (vecFwd + vecRight).Normalized() * flDist + Vector(0, 0, 4);
	const Vector vecLook = pMob->WorldSpaceCenter() - (vecPos + pPlayer->GetViewOffset());
	QAngle ang;
	VectorAngles(vecLook, ang);
	pPlayer->Teleport(&vecPos, &ang, &vec3_origin);
	pPlayer->SnapEyeAngles(ang);
}

void SteveServer_CollectMobs(CUtlVector<CBaseCombatCharacter *> *pMobs)
{
	for (int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i)
	{
		CSteveMob *pMob = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[i]);
		if (pMob->IsAlive() && !pMob->IsDying() && !pMob->IsMarkedForDeletion())
			pMobs->AddToTail(pMob);
	}
}

// Testing: stun the first ravager, as if an Ubercharged target had blocked its bite.
CON_COMMAND_F(steve_mob_test_stun, "Stun the first ravager (its roar follows).", FCVAR_CHEAT)
{
	for (int i = 0; i < ISteveMobAutoList::AutoList().Count(); ++i)
	{
		CSteveMob *pMob = static_cast<CSteveMob *>(ISteveMobAutoList::AutoList()[i]);
		if (pMob->GetMobType() == steve::MobType::Ravager && !pMob->IsDying())
		{
			pMob->DebugStun();
			Msg("steve_mob_test_stun: #%d stunned\n", pMob->entindex());
			return;
		}
	}
}
