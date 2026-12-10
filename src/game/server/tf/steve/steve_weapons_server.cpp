//========= Steve (TF2 Realms) ================================================
//
// Steve's weapons and hotbar (steve/steve_loadout.h): 1 ranged (bow, crossbow or ender pearls), 2 sword,
// 3 secondary (TNT or ghast fireballs), 4 flint and steel, 5 wool, 6-8 rails, 9 goat horn.
// The maths is steve_core's weapons.h (BowItem, CrossbowItem, AbstractArrowEntity,
// PlayerEntity.attack); this file turns it into Source
// entities, traces and TF damage.
//
//   steve_select <1-6>              the client tells the server which hotbar slot is held
//   IN_ATTACK / IN_ATTACK2 in the usercmd  left / right click (SteveServer_RunCommand, called per usercmd from CTFPlayer::PostThink)
//
// Controls follow Minecraft:
//   left click   hold to break the block you're looking at (as if holding shears or an iron
//                pickaxe); with the sword it swings instead (cooldown scales damage, swings in the air are full crits)
//   right click  TNT, wool and rails are placed (held, it repeats); flint and steel lights the TNT or block face you aim at; bow: hold to draw, release to shoot
//                (a full draw is a crit arrow); crossbow: hold 25 ticks then release to load it, right click again for three arrows
//                (it stays loaded while another slot is held);
//                ender pearl: throw it and teleport where it lands (1 s cooldown, 5 half-hearts of fall damage);
//                ghast fireball: an accelerating fireball that explodes on contact (1 s cooldown). Only a
//                Pyro's airblast reflects it.
//
//=============================================================================
#include "cbase.h"
#include "steve/steve_grid.h"
#include "steve/steve_entities.h"
#include "steve/steve_loadout.h"
#include "steve/steve_items.h"
#include "steve/steve_shots.h"
#include "steve/tf_weapon_steve.h"
#include "steve/steve_mob.h"
#include "tf_player.h"
#include "tf_item_inventory.h"
#include "tf_gamerules.h"
#include "tf_obj.h"
#include "tf_weapon_flamethrower.h"
#include "tf_weaponbase_rocket.h"
#include "soundent.h"
#include "particle_parse.h"
#include "func_respawnroom.h"
#include "igamesystem.h"
#include "in_buttons.h"
#include "engine/IEngineSound.h"
#include "ilagcompensationmanager.h"

#include "tier0/valve_minmax_off.h"
#include "steve/world.h"
#include "steve/weapons.h"
#include "steve/hud.h"
#include "tier0/valve_minmax_on.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern void SteveServer_SetMiner(CBasePlayer *pPlayer, const steve::BlockPos &cell);
extern bool SteveServer_Place(CTFPlayer *pPlayer, const char *pszType);
extern bool SteveServer_Ignite(CTFPlayer *pPlayer);
extern bool SteveServer_RideRail(CTFPlayer *pPlayer);
extern bool SteveServer_AimedBlock(CTFPlayer *pPlayer, steve::BlockPos &cell, steve::BlockState &state);
extern void SteveServer_BreakBlock(CTFPlayer *pPlayer, const steve::BlockPos &cell);
extern bool SteveHullFits(CBasePlayer *pPlayer, const Vector &pos);
ConVar steve_arrow_damage_scale("steve_arrow_damage_scale", "1", FCVAR_NOTIFY, "Scale on Steve's arrow damage (Minecraft's half-hearts, scaled like Steve's hearts).");
ConVar steve_sword_damage_scale("steve_sword_damage_scale", "1", FCVAR_NOTIFY, "Scale on the sword's damage at full swing (the iron sword's 6 half-hearts, scaled like Steve's hearts).");
extern ConVar steve_crit_airtime; // steve_grid.cpp: shared, so the client's crit indicator agrees
ConVar steve_pickaxe_boost_time("steve_pickaxe_boost_time", "3", FCVAR_NOTIFY, "Seconds of TF2 speed boost a diamond pickaxe kill grants.");
ConVar steve_hoe_heal_fraction("steve_hoe_heal_fraction", "0.2", FCVAR_NOTIFY, "Fraction of his maximum health a netherite hoe jump-crit heals.");
ConVar steve_hoe_charged_heal_fraction("steve_hoe_charged_heal_fraction", "0.1", FCVAR_NOTIFY, "Fraction of his maximum health a netherite hoe hit with a full attack meter (but no crit) heals.");
extern ConVar steve_sword_reach, steve_mace_wind_burst_level; // steve_grid.cpp: shared, so his client can work out his own smash
ConVar steve_wind_charge_cooldown("steve_wind_charge_cooldown", "0.5", FCVAR_NOTIFY, "Seconds between wind charge throws (Minecraft: 10 ticks).");
extern ConVar steve_wind_speed, steve_wind_charge_knockback_scale, steve_fireball_damage_scale, steve_fireball_radius; // steve_grid.cpp: shared, so the client can work out the shooter's push
ConVar steve_mace_smash_scale("steve_mace_smash_scale", "1", FCVAR_NOTIFY, "Scale on the mace's fall-distance bonus damage (Minecraft's half-hearts, scaled like Steve's hearts).");
ConVar steve_mace_knockback_scale("steve_mace_knockback_scale", "0.5", FCVAR_NOTIFY, "Scale on the push a mace smash gives enemies near the one it hits.");
extern ConVar steve_pearl_damage_scale; // steve_grid.cpp: shared, so the client can show the fall damage
ConVar steve_pearl_cooldown("steve_pearl_cooldown", "1", FCVAR_NOTIFY, "Seconds between ender pearl throws (Minecraft: 20 ticks).");
ConVar steve_fireball_cooldown("steve_fireball_cooldown", "1", FCVAR_NOTIFY, "Seconds between ghast fireballs.");

// Minecraft half-hearts to TF2 damage, like Steve's hearts and the mobs (mobs.h mobTf2Scale).
static float SteveTfScale(void)
{
	return steve::mobTf2Scale(GetPlayerClassData(TF_CLASS_STEVE)->m_nMaxHealth);
}

//-----------------------------------------------------------------------------
// A shot's burst on its own shooter (steve_shots.h SteveSelfEffect_t). When the shooter's client predicts his shots, it
// has flown this one and worked out the same burst, so the effect (a push, a pearl's teleport) waits for the command at
// whose end the client applies it, and is applied there; the client is told which command that is, in case the server
// is late (the burst can come after that command ran). Without prediction it's applied at once, as it always was.
//-----------------------------------------------------------------------------
static CUtlVector<SteveSelfEffect_t> s_SelfEffects[MAX_PLAYERS + 1];

static void SteveSendSelfEffect(CBasePlayer *pOwner, const SteveSelfEffect_t &e);

static bool SteveScheduleSelfEffect(CBasePlayer *pOwner, int nShotCmd, int nTicks, int iKind, const Vector &vecStart, const Vector &vecA, const Vector &vecB)
{
	if (!pOwner || !nShotCmd || !pOwner->IsPredictingWeapons() || !SteveBurstIsPredicted(iKind, vecStart, vecA))
		return false;
	SteveSelfEffect_t e;
	e.id = nShotCmd;
	e.kind = iKind;
	e.vecA = vecA;
	e.vecB = vecB;
	e.applyCmd = MAX(SteveBurstCommand(nShotCmd, nTicks), pOwner->GetLastUserCommand()->command_number + 1);
	s_SelfEffects[pOwner->entindex()].AddToTail(e);
	SteveSendSelfEffect(pOwner, e);
	return true;
}

// Takes back a queued effect that hasn't landed yet (its shot didn't burst where it was foreseen): his client drops it too.
static void SteveCancelSelfEffect(CBasePlayer *pOwner, int id)
{
	if (!pOwner || !id)
		return;
	CUtlVector<SteveSelfEffect_t> &effects = s_SelfEffects[pOwner->entindex()];
	for (int i = effects.Count() - 1; i >= 0; --i)
		if (effects[i].id == id)
			effects.Remove(i);
	SteveSelfEffect_t e;
	e.id = id;
	e.kind = STEVE_EFFECT_NONE;
	SteveSendSelfEffect(pOwner, e);
}

// The burst of a shot (pearl or fireball sim) as it happens: whether its effect on the shooter is queued for the command his
// client applies it at. It usually is already, foreseen when the shot was fired (SteveForesee*), so it's never late; if the
// shot burst somewhere else (a player stepped in, a block changed), that's taken back and this burst queued instead.
template <class Sim>
static bool SteveBurstQueued(CBasePlayer *pOwner, Sim *pSim, int iKind, const Vector &vecA, const Vector &vecB, bool bHitPlayer)
{
	if (pSim->nForeseenTicks)
	{
		if (!bHitPlayer && pSim->nTicks == pSim->nForeseenTicks && (vecA - pSim->vecForeseen).Length() < 2.0f)
			return true;
		SteveCancelSelfEffect(pOwner, pSim->nShotCmd);
		pSim->nForeseenTicks = 0;
	}
	if (bHitPlayer)
		return false;
	return SteveScheduleSelfEffect(pOwner, pSim->nShotCmd, pSim->nTicks, iKind, pSim->vecStart, vecA, vecB);
}

// Tells his client an effect of his, and the command it lands at (the "SteveSelfEffect" message, c_steve_grid.cpp).
static void SteveSendSelfEffect(CBasePlayer *pOwner, const SteveSelfEffect_t &e)
{
	CSingleUserRecipientFilter filter(pOwner);
	filter.MakeReliable();
	UserMessageBegin(filter, "SteveSelfEffect");
	WRITE_LONG(e.id);
	WRITE_LONG(e.applyCmd);
	WRITE_BYTE(e.kind);
	WRITE_FLOAT(e.vecA.x);
	WRITE_FLOAT(e.vecA.y);
	WRITE_FLOAT(e.vecA.z);
	WRITE_FLOAT(e.vecB.x);
	WRITE_FLOAT(e.vecB.y);
	WRITE_FLOAT(e.vecB.z);
	MessageEnd();
}

// Spawn eggs: unlimited uses, with a cooldown per mob that grows with how strong the mob is.
ConVar steve_egg_cooldown_zombie("steve_egg_cooldown_zombie", "10", FCVAR_NOTIFY, "Seconds between zombies from the zombie spawn egg.");
ConVar steve_egg_cooldown_skeleton("steve_egg_cooldown_skeleton", "18", FCVAR_NOTIFY, "Seconds between skeletons from the skeleton spawn egg.");
ConVar steve_egg_cooldown_wither_skeleton("steve_egg_cooldown_wither_skeleton", "45", FCVAR_NOTIFY, "Seconds between wither skeletons from the wither skeleton spawn egg.");
ConVar steve_egg_cooldown_creeper("steve_egg_cooldown_creeper", "30", FCVAR_NOTIFY, "Seconds between creepers from the creeper spawn egg.");
ConVar steve_egg_cooldown_vindicator("steve_egg_cooldown_vindicator", "70", FCVAR_NOTIFY, "Seconds between vindicators from the vindicator spawn egg.");
ConVar steve_egg_cooldown_ravager("steve_egg_cooldown_ravager", "200", FCVAR_NOTIFY, "Seconds between ravagers from the ravager spawn egg.");
ConVar steve_egg_cooldown_ghast("steve_egg_cooldown_ghast", "55", FCVAR_NOTIFY, "Seconds between ghasts from the ghast spawn egg.");
// Spawning a Wither should have the same significance as an Ubercharge
ConVar steve_egg_cooldown_wither("steve_egg_cooldown_wither", "300", FCVAR_NOTIFY, "Seconds between withers from the soul sand and skulls.");
ConVar steve_egg_cooldown_enderman("steve_egg_cooldown_enderman", "60", FCVAR_NOTIFY, "Seconds between endermen from the enderman spawn egg.");
ConVar steve_egg_cooldown_magma_cube("steve_egg_cooldown_magma_cube", "60", FCVAR_NOTIFY, "Seconds between magma cubes from the magma cube spawn egg.");
ConVar steve_egg_cooldown_piglin_brute("steve_egg_cooldown_piglin_brute", "140", FCVAR_NOTIFY, "Seconds between piglin brutes from the piglin brute spawn egg.");
static ConVar *const s_pEggCooldowns[] = {
	// steve::MobType order
	&steve_egg_cooldown_zombie,
	&steve_egg_cooldown_skeleton,
	&steve_egg_cooldown_wither_skeleton,
	&steve_egg_cooldown_creeper,
	&steve_egg_cooldown_vindicator,
	&steve_egg_cooldown_ravager,
	&steve_egg_cooldown_ghast,
	&steve_egg_cooldown_wither,
	&steve_egg_cooldown_enderman,
	&steve_egg_cooldown_magma_cube,
	&steve_egg_cooldown_piglin_brute,
};
COMPILE_TIME_ASSERT(ARRAYSIZE(s_pEggCooldowns) == (int)steve::MobType::Count);
COMPILE_TIME_ASSERT(3 + (int)steve::MobType::Count + 1 == STEVE_COOLDOWN_COUNT); // tf_shareddefs.h (the +1 is the horn)

// Goat horn: Minecraft's horns all share one 7 s cooldown (Instruments: useDuration 7), and the chosen mode lands
// steve_horn_delay after the toot.
ConVar steve_horn_cooldown("steve_horn_cooldown", "7", FCVAR_NOTIFY, "Seconds between goat horn toots (Minecraft: 7).");
ConVar steve_horn_delay("steve_horn_delay", "0.5", FCVAR_NOTIFY, "Seconds from the goat horn toot until the mobs obey it.");
extern bool SteveServer_UseSpawnEgg(CTFPlayer *pPlayer, steve::MobType type);
extern int SteveServer_CountMobs(CTFPlayer *pPlayer, int iMob);
extern int SteveServer_LowMobHealth(CTFPlayer *pPlayer, int iMob);
extern bool SteveServer_SpawnSite(CTFPlayer *pPlayer, steve::MobType type, Vector &vecPos);

// What the held hotbar slot does, given this life's loadout.
enum SteveHeld_t
{
	STEVE_HELD_NONE,
	STEVE_HELD_BOW,
	STEVE_HELD_CROSSBOW,
	STEVE_HELD_SWORD,
	STEVE_HELD_BLOCK,
	STEVE_HELD_TNT,
	STEVE_HELD_FLINT,
	STEVE_HELD_RAIL,
	STEVE_HELD_RAIL_UP,
	STEVE_HELD_RAIL_DOWN,
	STEVE_HELD_PEARL,
	STEVE_HELD_FIREBALL,
	STEVE_HELD_WIND_CHARGE,
	STEVE_HELD_EGG,
	STEVE_HELD_HORN,
	STEVE_HELD_LADDER
};

// Ammo pools: the bow's arrows and the crossbow's bolts are primary and secondary ammo; ender pearls and
// fireballs have pools of their own (steve.txt's grenade slots) so a loadout never shares one.
#define STEVE_AMMO_PEARLS TF_AMMO_GRENADES1
#define STEVE_AMMO_FIREBALLS TF_AMMO_GRENADES2

// iSlot is the 1-based SteveHotbarSlot_t from steve_select (not the key). The ranged, melee and secondary
// slots hold whatever TF2 weapon the loadout gave (tf_weapon_steve.h); the rest are the builder's modes,
// and a slot the loadout doesn't have (flint and steel without TNT) holds the secondary.
static SteveHeld_t SteveHeldItem(CTFPlayer *pPlayer, int iSlot)
{
	switch (SteveHotbarResolve(pPlayer, iSlot - 1))
	{
	case STEVE_HOTBAR_RANGED:
	case STEVE_HOTBAR_MELEE:
	case STEVE_HOTBAR_SECONDARY:
		switch (SteveHotbarKind(pPlayer, SteveHotbarResolve(pPlayer, iSlot - 1)))
		{
		case STEVE_ITEM_BOW:
			return STEVE_HELD_BOW;
		case STEVE_ITEM_CROSSBOW:
			return STEVE_HELD_CROSSBOW;
		case STEVE_ITEM_ENDER_PEARL:
			return STEVE_HELD_PEARL;
		case STEVE_ITEM_TNT:
			return STEVE_HELD_TNT;
		case STEVE_ITEM_RAIL:
			return STEVE_HELD_RAIL;
		case STEVE_ITEM_LADDER:
			return STEVE_HELD_LADDER;
		case STEVE_ITEM_FIRE_CHARGE:
			return STEVE_HELD_FIREBALL;
		case STEVE_ITEM_WIND_CHARGE:
			return STEVE_HELD_WIND_CHARGE;
		case STEVE_ITEM_SWORD:
		case STEVE_ITEM_AXE:
		case STEVE_ITEM_PICKAXE:
		case STEVE_ITEM_HOE:
		case STEVE_ITEM_MACE:
			return STEVE_HELD_SWORD; // every melee item swings (SteveSwordSwing) with its own SteveMeleeTool
		case STEVE_ITEM_SPAWN_EGG:
			return STEVE_HELD_EGG;
		default:
			return STEVE_HELD_NONE;
		}
	case STEVE_HOTBAR_BLOCK:
		return STEVE_HELD_BLOCK;
	case STEVE_HOTBAR_FLINT:
		return STEVE_HELD_FLINT;
	case STEVE_HOTBAR_RAIL_UP:
		return STEVE_HELD_RAIL_UP;
	case STEVE_HOTBAR_RAIL_DOWN:
		return STEVE_HELD_RAIL_DOWN;
	case STEVE_HOTBAR_HORN:
		return STEVE_HELD_HORN;
	default:
		return STEVE_HELD_NONE;
	}
}

static bool SteveHeldIsRail(SteveHeld_t held)
{
	return held == STEVE_HELD_RAIL || held == STEVE_HELD_RAIL_UP || held == STEVE_HELD_RAIL_DOWN;
}

static bool SteveHeldIsPlaced(SteveHeld_t held)
{
	return held == STEVE_HELD_BLOCK || held == STEVE_HELD_TNT || held == STEVE_HELD_LADDER || SteveHeldIsRail(held);
}

//-----------------------------------------------------------------------------
// Coordinates: Minecraft's yaw 0 faces south (+Z) and Source's 0 faces +X, so
// mc = -90 - source. Pitch is positive downwards in both.
//-----------------------------------------------------------------------------
static inline Vector SteveDeltaToSource(const steve::Vec3d &v)
{
	return Vector((float)v.x, (float)-v.z, (float)v.y) * STEVE_BLOCK_HU;
}

// Hands the client a projectile's exact state (STEVE_PROJECTILE_NETVARS in steve_entities.h) so it can fly it
// smoothly by itself. m_flSimTime is the projectile's own clock, which runs one tick (STEVE_TICK_INTERVAL) per sim
// tick from its launch and so stays regular however the server's frames fall.
template <class T>
static void SteveSyncProjectile(T *pEnt, const steve::Vec3d &pos, const steve::Vec3d &delta, bool bStopped)
{
	pEnt->m_vecSimPos = Vector((float)pos.x, (float)pos.y, (float)pos.z);
	pEnt->m_vecSimDelta = Vector((float)delta.x, (float)delta.y, (float)delta.z);
	pEnt->m_bSimStopped = bStopped;
}

//-----------------------------------------------------------------------------
// The arrow: CSteveArrowEntity (steve_entities.h) steered by steve::SteveWorld::tickArrow.
//-----------------------------------------------------------------------------
struct SteveArrowSim_t
{
	steve::ArrowState state;
	float flBornTime;
	float flStuckTime;
	steve::Vec3d prevPos;		  // position one tick ago, for smooth motion between ticks
	float flAcc;				  // time since the last tick
	CHandle<CBasePlayer> hCredit; // who the damage is credited to (the shooter, or a skeleton's owner)
	EHANDLE hInflictor;			  // a mob that shot it (the kill feed names the mob, as it does a sentry), else NULL
	float flDamageScale;		  // TF2 damage per half-heart; 0 = steve_arrow_damage_scale
	bool bPredicted = false;	  // his client flies its own copy of it and plays its landing itself
	bool bRandomCrit = false;	  // TF's random crit roll hit: full crit damage, not a mini-crit
};

CSteveArrowEntity::~CSteveArrowEntity()
{
	delete m_pSim;
}

CSteveArrowEntity *CSteveArrowEntity::Launch(CBasePlayer *pOwner, double x, double y, double z, double dx, double dy, double dz, bool bCrit, double flBaseDamage)
{
	return Launch(pOwner, pOwner, x, y, z, dx, dy, dz, bCrit, flBaseDamage, 0.0f);
}

CSteveArrowEntity *CSteveArrowEntity::Launch(CBaseEntity *pOwner, CBasePlayer *pCredit, double x, double y, double z, double dx, double dy, double dz,
											 bool bCrit, double flBaseDamage, float flDamageScale)
{
	CSteveArrowEntity *pArrow = (CSteveArrowEntity *)CreateEntityByName("steve_arrow");
	if (!pArrow)
		return NULL;
	pArrow->m_pSim = new SteveArrowSim_t;
	steve::ArrowState &st = pArrow->m_pSim->state;
	st.pos = steve::Vec3d{x, y, z};
	st.delta = steve::Vec3d{dx, dy, dz};
	st.baseDamage = flBaseDamage;
	st.crit = bCrit;
	st.ownerId = pOwner->entindex();
	pArrow->m_pSim->flBornTime = gpGlobals->curtime;
	pArrow->m_pSim->flStuckTime = 0.0f;
	pArrow->m_pSim->hCredit = pCredit;
	pArrow->m_pSim->hInflictor = pOwner && !pOwner->IsPlayer() ? pOwner : NULL;
	{
		CBasePlayer *pShooter = ToBasePlayer(pOwner);
		pArrow->m_pSim->bPredicted = pShooter && pShooter->GetCurrentCommand() && pShooter->IsPredictingWeapons();
	}
	pArrow->m_pSim->flDamageScale = flDamageScale;
	pArrow->SetOwnerEntity(pOwner);
	pArrow->ChangeTeam(pOwner->GetTeamNumber());
	pArrow->SetAbsOrigin(SteveToSource(st.pos));
	DispatchSpawn(pArrow);
	pArrow->m_pSim->prevPos = st.pos;
	pArrow->m_pSim->flAcc = 0.0f;
	pArrow->SetThink(&CSteveArrowEntity::ArrowFrame);
	pArrow->SetNextThink(gpGlobals->curtime + gpGlobals->interval_per_tick);
	pArrow->m_flSimTime = gpGlobals->curtime; // the launch is its first tick
	pArrow->ArrowThink();					  // orient it before the first network update
	return pArrow;
}

void CSteveArrowEntity::ArrowThink()
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid || !m_pSim || gpGlobals->curtime - m_pSim->flBornTime > 20.0f)
	{
		UTIL_Remove(this);
		return;
	}
	steve::ArrowState &state = m_pSim->state;
	if (state.inGround)
	{
		if (m_pSim->flStuckTime == 0.0f)
			m_pSim->flStuckTime = gpGlobals->curtime;
		if (gpGlobals->curtime - m_pSim->flStuckTime > 5.0f)
		{
			UTIL_Remove(this);
			return;
		}
	}

	const steve::ArrowTickResult result = pGrid->World().tickArrow(state);
	SetAbsOrigin(SteveToSource(state.pos));
	SteveSyncProjectile(this, state.pos, state.delta, state.inGround || result.kind != steve::ArrowTickResult::Kind::Flying);
	if (!state.inGround)
	{
		// ArrowRenderer's yaw and pitch, from the motion.
		const double horizontal = sqrt(state.delta.x * state.delta.x + state.delta.z * state.delta.z);
		m_flArrowYaw = (float)(atan2(state.delta.x, state.delta.z) * 180.0 / M_PI);
		m_flArrowPitch = (float)(atan2(state.delta.y, horizontal) * 180.0 / M_PI);
	}

	CBasePlayer *pOwner = m_pSim->hCredit.Get();
	if (result.kind == steve::ArrowTickResult::Kind::HitPlayer)
	{
		// A player, or (index above maxClients) any other entity a bullet would hit: an Engineer
		// building, a door or setup gate, the payload cart, a prop. Damage goes through like a
		// bullet's; entities that ignore bullets (doors, the cart) just stop the arrow.
		CBaseEntity *pVictim = UTIL_EntityByIndex(result.playerId);
		const bool bVictimAlive = pVictim && (pVictim->IsBaseObject() ? !static_cast<CBaseObject *>(pVictim)->IsDying() : pVictim->IsAlive());
		if (pVictim && !pVictim->IsPlayer())
			EmitSound("Steve.entity.arrow.hit");
		if (bVictimAlive && pVictim->GetTeamNumber() != GetTeamNumber())
		{
			CBaseEntity *pInflictor = m_pSim->hInflictor.Get() ? m_pSim->hInflictor.Get() : (CBaseEntity *)this;
			CTakeDamageInfo info(pInflictor, pOwner ? (CBaseEntity *)pOwner : (CBaseEntity *)this, (float)result.damage * (m_pSim->flDamageScale > 0.0f ? m_pSim->flDamageScale : SteveTfScale() * steve_arrow_damage_scale.GetFloat()),
								 DMG_BULLET | DMG_PREVENT_PHYSICS_FORCE, TF_DMG_CUSTOM_NONE);
			info.SetDamagePosition(SteveToSource(result.location));
			info.SetDamageForce(SteveDeltaToSource(state.delta));
			if (m_pSim->bRandomCrit)
			{
				info.AddDamageType(DMG_CRITICAL); // 3x, as the sword's jump crit (CRIT_FULL alone does nothing)
				info.SetCritType(CTakeDamageInfo::CRIT_FULL);
			}
			else if (state.crit)
				info.SetCritType(CTakeDamageInfo::CRIT_MINI);
			pVictim->TakeDamage(info);
			Steve_SendHit(pVictim, m_pSim->bRandomCrit);
			if (pVictim->IsPlayer())
				EmitSound("Steve.entity.arrow.hit");
		}
		UTIL_Remove(this);
		return;
	}
	if (result.kind == steve::ArrowTickResult::Kind::HitBlock || result.kind == steve::ArrowTickResult::Kind::HitWorld)
	{
		if (result.kind == steve::ArrowTickResult::Kind::HitBlock)
			pGrid->World().damageBlock(result.block, 10.5f, GetTeamNumber()); // fixed: it was 3 half-hearts * 7 * 0.5 before arrow damage followed Steve's health
		CPASAttenuationFilter filter(this, "Steve.entity.arrow.hit");
		if (m_pSim->bPredicted && pOwner)
			filter.RemoveRecipient(pOwner); // his client has flown the same arrow and plays its landing itself
		EmitSound(filter, entindex(), "Steve.entity.arrow.hit");
	}
}

// Runs every server frame: the arrow is simulated at Minecraft's 20 ticks a second, but is moved between ticks so
// it flies smoothly (one tick behind the simulation).
void CSteveArrowEntity::ArrowFrame()
{
	if (!m_pSim)
	{
		UTIL_Remove(this);
		return;
	}
	m_pSim->flAcc += gpGlobals->frametime;
	int nSteps = 0;
	while (m_pSim->flAcc >= STEVE_TICK_INTERVAL && nSteps++ < 4)
	{
		m_pSim->flAcc -= STEVE_TICK_INTERVAL;
		m_pSim->prevPos = m_pSim->state.pos;
		m_flSimTime = m_flSimTime + STEVE_TICK_INTERVAL;
		ArrowThink();
		if (GetEFlags() & EFL_KILLME)
			return;
	}
	const float f = clamp(m_pSim->flAcc / STEVE_TICK_INTERVAL, 0.0f, 1.0f);
	const steve::Vec3d &a = m_pSim->prevPos, &b = m_pSim->state.pos;
	SetAbsOrigin(SteveToSource(steve::Vec3d{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f}));
	SetSimulationTime(gpGlobals->curtime);
	SetNextThink(gpGlobals->curtime + gpGlobals->interval_per_tick);
}

static inline steve::Vec3d SourceDirToSteve(const Vector &v)
{
	return steve::Vec3d{v.x, v.z, -v.y};
}

// Shooter velocity in blocks per tick, grid axes.
static steve::Vec3d SteveShooterVelocity(CBasePlayer *pPlayer)
{
	const Vector vel = pPlayer->GetAbsVelocity();
	return steve::Vec3d{vel.x / STEVE_BLOCK_HU * STEVE_TICK_INTERVAL, vel.z / STEVE_BLOCK_HU * STEVE_TICK_INTERVAL,
						-vel.y / STEVE_BLOCK_HU * STEVE_TICK_INTERVAL};
}

// Smooth motion between 20 Hz ticks, one tick behind the simulation (as ArrowFrame).
static void SteveLerpProjectile(CBaseEntity *pEntity, const steve::Vec3d &a, const steve::Vec3d &b, float flAcc)
{
	const float f = clamp(flAcc / STEVE_TICK_INTERVAL, 0.0f, 1.0f);
	pEntity->SetAbsOrigin(SteveToSource(steve::Vec3d{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f}));
	pEntity->SetSimulationTime(gpGlobals->curtime);
	pEntity->SetNextThink(gpGlobals->curtime + gpGlobals->interval_per_tick);
}

//-----------------------------------------------------------------------------
// The ender pearl: CSteveEnderPearlEntity steered by steve::SteveWorld::tickPearl.
//-----------------------------------------------------------------------------
struct StevePearlSim_t
{
	steve::PearlState state;
	float flBornTime;
	steve::Vec3d prevPos;
	float flAcc;
	// What the thrower's client needs to land with it (see SteveScheduleSelfEffect): the command that threw it, its
	// sim ticks so far and where it started. Zero command: nobody predicts it.
	int nShotCmd = 0;
	int nTicks = 0;
	Vector vecStart = vec3_origin;
	// Where it was foreseen to burst when it was fired (SteveForeseePearl), with its effect already queued: 0 ticks for none.
	int nForeseenTicks = 0;
	Vector vecForeseen = vec3_origin;
};

CSteveEnderPearlEntity::~CSteveEnderPearlEntity()
{
	delete m_pSim;
}

// The server's sim runs on its own clock, which trails the thrower's commands a little, so the burst it finds would often
// land a command or two after the one his client applies it at, and his client would be corrected back and forth until
// the server caught up. So the flight is run ahead on a copy as it's thrown (ticks are deterministic), and the effect of
// where it will land is queued then, for that command. SteveBurstQueued checks the real burst against it.
static void SteveForeseePearl(CBasePlayer *pOwner, StevePearlSim_t *pSim)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid || !pSim->nShotCmd)
		return;
	steve::PearlState copy = pSim->state;
	for (int k = 1; k <= 400; ++k) // its 20 seconds
	{
		const steve::Vec3d delta = copy.delta;
		const steve::ProjectileTickResult r = pGrid->World().tickPearl(copy);
		if (r.kind == steve::ProjectileTickResult::Kind::Flying)
			continue;
		if (r.kind != steve::ProjectileTickResult::Kind::HitPlayer &&
			SteveScheduleSelfEffect(pOwner, pSim->nShotCmd, k, STEVE_EFFECT_PEARL, pSim->vecStart, SteveToSource(r.location), SteveDeltaToSource(delta)))
		{
			pSim->nForeseenTicks = k;
			pSim->vecForeseen = SteveToSource(r.location);
		}
		return;
	}
}

CSteveEnderPearlEntity *CSteveEnderPearlEntity::Throw(CBasePlayer *pOwner)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid)
		return NULL;
	CSteveEnderPearlEntity *pPearl = (CSteveEnderPearlEntity *)CreateEntityByName("steve_ender_pearl");
	if (!pPearl)
		return NULL;
	pPearl->m_pSim = new StevePearlSim_t;
	steve::PearlState &st = pPearl->m_pSim->state;
	int64_t seed;
	steve::JavaRandom shotRng(SteveShotSeed(seed) ? seed : pGrid->World().random().nextLong());
	SteveShotPearl(SteveShotOf(pOwner), shotRng, st.pos, st.delta); // as the thrower's client works it out
	st.ownerId = pOwner->entindex();
	if (pOwner->GetCurrentCommand() && pOwner->IsPredictingWeapons())
		pPearl->m_pSim->nShotCmd = pOwner->CurrentCommandNumber();
	pPearl->m_pSim->vecStart = SteveToSource(st.pos);
	SteveForeseePearl(pOwner, pPearl->m_pSim);
	pPearl->m_pSim->flBornTime = gpGlobals->curtime;
	pPearl->m_pSim->prevPos = st.pos;
	pPearl->m_pSim->flAcc = 0.0f;
	pPearl->SetOwnerEntity(pOwner);
	pPearl->ChangeTeam(pOwner->GetTeamNumber());
	pPearl->SetAbsOrigin(SteveToSource(st.pos));
	SteveSyncProjectile(pPearl, st.pos, st.delta, false);
	pPearl->m_flSimTime = gpGlobals->curtime;
	DispatchSpawn(pPearl);
	pPearl->SetThink(&CSteveEnderPearlEntity::PearlFrame);
	pPearl->SetNextThink(gpGlobals->curtime + gpGlobals->interval_per_tick);
	return pPearl;
}

// Where the thrower lands: the hit point backed off along the flight, then the nearest spot around it
// (close first) that the player's hull fits in. A pearl into a ceiling puts their head under it.
static bool SteveFindPearlLanding(CBasePlayer *pPlayer, const Vector &vecHit, const Vector &vecFlight, Vector &vecOut)
{
	Vector dir = vecFlight;
	if (VectorNormalize(dir) < 0.001f)
		dir = vec3_origin;
	const Vector base = vecHit - dir * 20.0f;
	const float flTall = pPlayer->CollisionProp()->OBBMaxs().z;
	const float flHeights[] = {0.0f, 8.0f, -flTall * 0.5f, -flTall, 18.0f, 36.0f, 54.0f};
	static const float s_Radii[] = {0.0f, 16.0f, 32.0f, 48.0f};
	for (int r = 0; r < ARRAYSIZE(s_Radii); ++r)
	{
		for (int h = 0; h < ARRAYSIZE(flHeights); ++h)
		{
			const int nAngles = s_Radii[r] > 0.0f ? 8 : 1;
			for (int a = 0; a < nAngles; ++a)
			{
				const float ang = DEG2RAD(a * 360.0f / nAngles);
				const Vector pos = base + Vector(cosf(ang) * s_Radii[r], sinf(ang) * s_Radii[r], flHeights[h]);
				if (SteveHullFits(pPlayer, pos))
				{
					vecOut = pos;
					return true;
				}
			}
		}
	}
	return false;
}

void CSteveEnderPearlEntity::PearlThink()
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid || !m_pSim || gpGlobals->curtime - m_pSim->flBornTime > 20.0f)
	{
		UTIL_Remove(this);
		return;
	}
	steve::PearlState &state = m_pSim->state;
	const steve::Vec3d delta = state.delta;
	const steve::ProjectileTickResult result = pGrid->World().tickPearl(state);
	++m_pSim->nTicks;
	SteveSyncProjectile(this, state.pos, state.delta, result.kind != steve::ProjectileTickResult::Kind::Flying);
	if (result.kind == steve::ProjectileTickResult::Kind::Flying)
		return;

	// EnderPearlEntity.onHit: the thrower (if still alive) lands there and takes 5 half-hearts of fall damage.
	CTFPlayer *pOwner = ToTFPlayer(GetOwnerEntity());
	// Against a block or the map, his client has flown the same pearl and lands him in his own run of the command
	// this lands at (SteveServer_RunCommand queues the rest of it).
	if (pOwner && pOwner->IsAlive() &&
		SteveBurstQueued(pOwner, m_pSim, STEVE_EFFECT_PEARL, SteveToSource(result.location), SteveDeltaToSource(delta), result.kind == steve::ProjectileTickResult::Kind::HitPlayer))
	{
		UTIL_Remove(this);
		return;
	}
	Vector vecLand;
	if (pOwner && pOwner->IsAlive() &&
		SteveFindPearlLanding(pOwner, SteveToSource(result.location), SteveDeltaToSource(delta), vecLand))
	{
		pOwner->SetGroundEntity(NULL);
		pOwner->Teleport(&vecLand, NULL, &vec3_origin);
		pOwner->m_Local.m_flFallVelocity = 0.0f; // fallDistance = 0
		CBaseEntity *pWorld = GetContainingEntity(INDEXENT(0));
		CTakeDamageInfo info(pWorld, pWorld, steve::kPearlFallDamage * SteveTfScale() * steve_pearl_damage_scale.GetFloat(), DMG_FALL);
		pOwner->TakeDamage(info);
		pOwner->EmitSound("Steve.entity.enderman.teleport");
	}
	UTIL_Remove(this);
}

void CSteveEnderPearlEntity::PearlFrame()
{
	if (!m_pSim)
	{
		UTIL_Remove(this);
		return;
	}
	m_pSim->flAcc += gpGlobals->frametime;
	int nSteps = 0;
	while (m_pSim->flAcc >= STEVE_TICK_INTERVAL && nSteps++ < 4)
	{
		m_pSim->flAcc -= STEVE_TICK_INTERVAL;
		m_pSim->prevPos = m_pSim->state.pos;
		m_flSimTime = m_flSimTime + STEVE_TICK_INTERVAL;
		PearlThink();
		if (GetEFlags() & EFL_KILLME)
			return;
	}
	SteveLerpProjectile(this, m_pSim->prevPos, m_pSim->state.pos, m_pSim->flAcc);
}

//-----------------------------------------------------------------------------
// The ghast fireball: CSteveFireballEntity steered by steve::SteveWorld::tickFireball.
//-----------------------------------------------------------------------------
struct SteveFireballSim_t
{
	steve::FireballState state;
	float flBornTime;
	steve::Vec3d prevPos;
	float flAcc;
	int nShotCmd = 0; // as StevePearlSim_t
	int nTicks = 0;
	Vector vecStart = vec3_origin;
	int nForeseenTicks = 0;
	Vector vecForeseen = vec3_origin;
	// A mob's: the mob (the inflictor, so the kill feed names it), its Steve (credited) and the damage scale.
	EHANDLE hShooter;
	CHandle<CBasePlayer> hCredit;
	float flDamageScale = 0.0f;
};

CSteveFireballEntity::~CSteveFireballEntity()
{
	delete m_pSim;
}

// SteveForeseePearl for a wind charge or Steve's fireball: their bursts are worked out as WindBurst and FireballThink do.
static void SteveForeseeFireball(CBasePlayer *pOwner, SteveFireballSim_t *pSim, int iKind)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid || !pSim->nShotCmd)
		return;
	steve::FireballState copy = pSim->state;
	for (int k = 1; k <= 200; ++k) // its 10 seconds
	{
		const steve::ProjectileTickResult r = pGrid->World().tickFireball(copy);
		if (r.kind == steve::ProjectileTickResult::Kind::Flying)
			continue;
		if (r.kind == steve::ProjectileTickResult::Kind::HitPlayer)
			return;
		Vector vecA, vecB = vec3_origin;
		if (iKind == STEVE_EFFECT_WIND)
			SteveWindBurstSite(copy.pos, copy.delta, r, vecA, vecB);
		else
			vecA = SteveFireballBlastSite(copy.delta, r);
		if (SteveScheduleSelfEffect(pOwner, pSim->nShotCmd, k, iKind, pSim->vecStart, vecA, vecB))
		{
			pSim->nForeseenTicks = k;
			pSim->vecForeseen = vecA;
		}
		return;
	}
}

// A fireball's whole flight state, for the client's own sim (SteveSyncProjectile, and its acceleration).
static void SteveSyncFireball(CSteveFireballEntity *pBall, bool bStopped)
{
	const steve::FireballState &st = pBall->m_pSim->state;
	SteveSyncProjectile(pBall, st.pos, st.delta, bStopped);
	pBall->m_vecSimPower = Vector((float)st.power.x, (float)st.power.y, (float)st.power.z);
	pBall->m_flSimInertia = st.inertia;
}

//-----------------------------------------------------------------------------
// Wind: the wind charge's burst and the mace's wind burst are Pyro airblasts (SteveAirblast), which never move the
// Pyro himself. What they do to Steve is this: steve::windKnockback along vecDir, which steve_wind_speed turns from
// blocks per tick into Hammer units per second. On the ground he's hopped off it as an airblast does. (His own client
// applies the same push in its run of the command when it flew the charge too: SteveScheduleSelfEffect.)
//-----------------------------------------------------------------------------
static void SteveWindPushSelf(CBasePlayer *pSelf, const Vector &vecCenter, float flRadius, float flMultiplier, const Vector &vecDir)
{
	if (!pSelf || !pSelf->IsAlive())
		return;
	const float flDist = (pSelf->GetAbsOrigin() - vecCenter).Length() / STEVE_BLOCK_HU;
	const float flKnock = steve::windKnockback(flDist, flRadius, flMultiplier);
	if (flKnock <= 0.0f)
		return;
	Vector vecImpulse = vecDir * (flKnock * steve_wind_speed.GetFloat());
	if ((pSelf->GetFlags() & FL_ONGROUND) && vecImpulse.z < 268.3f)
		vecImpulse.z = 268.3f;
	pSelf->RemoveFlag(FL_ONGROUND);
	pSelf->ApplyAbsVelocityImpulse(vecImpulse);
}

// Set while Steve's airblast runs, so CSteveFireballEntity::Deflected takes it for a flamethrower's.
static bool g_bSteveAirblast = false;

// A real Pyro airblast (CTFWeaponBase::DeflectProjectiles) from vecOrigin along vecDir, by Steve: it reflects projectiles,
// puts out burning teammates and throws enemies as a flamethrower's does. The weapon is a transient flamethrower
// nobody holds; the blocks (fire, primed TNT) get the same blast.
static void SteveAirblast(CBasePlayer *pOwner, const Vector &vecOrigin, const Vector &vecDir)
{
	CTFPlayer *pTF = ToTFPlayer(pOwner);
	if (!pTF || !pTF->IsAlive() || pTF->GetPlayerClass()->GetClassIndex() != TF_CLASS_STEVE)
		return;
	CTFFlameThrower *pProxy = dynamic_cast<CTFFlameThrower *>(CreateEntityByName("tf_weapon_flamethrower"));
	if (pProxy)
	{
		pProxy->SetOwner(pTF);
		pProxy->SetAirblastSource(vecOrigin, vecDir);
		g_bSteveAirblast = true;
		pProxy->DeflectProjectiles();
		g_bSteveAirblast = false;
		UTIL_Remove(pProxy);
	}
	Steve_AirblastBlocks(vecOrigin, vecDir, pTF->entindex(), pTF->GetTeamNumber());
}

// The wind charge: from Steve's eye along his view, in a straight line (steve::windChargeLaunch).
CSteveFireballEntity *CSteveFireballEntity::LaunchWindCharge(CBasePlayer *pOwner)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	CSteveFireballEntity *pBall = pGrid ? (CSteveFireballEntity *)CreateEntityByName("steve_fireball") : NULL;
	if (!pBall)
		return NULL;
	pBall->m_pSim = new SteveFireballSim_t;
	steve::FireballState &st = pBall->m_pSim->state;
	int64_t seed;
	steve::JavaRandom shotRng(SteveShotSeed(seed) ? seed : pGrid->World().random().nextLong());
	st = SteveShotWindCharge(SteveShotOf(pOwner), shotRng);
	pBall->m_iKind = STEVE_FIREBALL_WIND_CHARGE;
	if (pOwner->GetCurrentCommand() && pOwner->IsPredictingWeapons())
		pBall->m_pSim->nShotCmd = pOwner->CurrentCommandNumber();
	pBall->m_pSim->vecStart = SteveToSource(st.pos);
	SteveForeseeFireball(pOwner, pBall->m_pSim, STEVE_EFFECT_WIND);
	pBall->m_pSim->flBornTime = gpGlobals->curtime;
	pBall->m_pSim->prevPos = st.pos;
	pBall->m_pSim->flAcc = 0.0f;
	pBall->SetOwnerEntity(pOwner);
	pBall->ChangeTeam(pOwner->GetTeamNumber());
	pBall->SetAbsOrigin(SteveToSource(st.pos));
	SteveSyncFireball(pBall, false);
	pBall->m_flSimTime = gpGlobals->curtime;
	DispatchSpawn(pBall);
	pBall->SetThink(&CSteveFireballEntity::FireballFrame);
	pBall->SetNextThink(gpGlobals->curtime + gpGlobals->interval_per_tick);
	return pBall;
}

// A wind charge lands (AbstractWindCharge.onHitBlock / onHitEntity, WindCharge.explode): a player it strikes takes
// half a heart, then it bursts 0.25 blocks off the surface, pushing Steve and his enemies along that surface's
// normal (the way a Pyro's airblast would send them). A hit on a player pushes along the flight instead.
void CSteveFireballEntity::WindBurst(const steve::ArrowTickResult &result)
{
	const steve::FireballState &state = m_pSim->state;
	CBasePlayer *pOwner = ToBasePlayer(GetOwnerEntity());
	if (result.kind == steve::ProjectileTickResult::Kind::HitPlayer)
	{
		CBaseEntity *pVictim = UTIL_EntityByIndex(result.playerId);
		if (pVictim && pVictim->IsAlive() && pVictim->GetTeamNumber() != GetTeamNumber() && pOwner)
		{
			CTakeDamageInfo info(this, pOwner, steve::kWindChargeDirectDamage * SteveTfScale(), DMG_BLAST, TF_DMG_CUSTOM_NONE);
			info.SetDamageForce(vec3_origin); // the burst does the pushing
			info.SetDamagePosition(SteveToSource(result.location));
			pVictim->TakeDamage(info);
		}
	}

	Vector vecCenter, vecNormal;
	SteveWindBurstSite(state.pos, state.delta, result, vecCenter, vecNormal);
	SetAbsOrigin(vecCenter);

	// Against a block or the map, the thrower's client has flown the same charge: it plays the burst and pushes him
	// itself, in its run of the command this lands at.
	const bool bPredicted = pOwner && pOwner->IsAlive() &&
							SteveBurstQueued(pOwner, m_pSim, STEVE_EFFECT_WIND, vecCenter, vecNormal, result.kind == steve::ProjectileTickResult::Kind::HitPlayer);
	{
		CPASAttenuationFilter filter(this, "Steve.entity.wind_charge.wind_burst");
		if (bPredicted)
			filter.RemoveRecipient(pOwner);
		EmitSound(filter, entindex(), "Steve.entity.wind_charge.wind_burst");
	}
	Steve_SendExplosion(vecCenter, steve::kWindChargeRadius, true, bPredicted ? pOwner : NULL);
	SteveAirblast(pOwner, vecCenter, vecNormal);
	if (!bPredicted)
		SteveWindPushSelf(pOwner, vecCenter, steve::kWindChargeRadius, steve::kWindChargeKnockback * steve_wind_charge_knockback_scale.GetFloat(), vecNormal);
}

CSteveFireballEntity *CSteveFireballEntity::Launch(CBasePlayer *pOwner)
{
	CSteveFireballEntity *pBall = (CSteveFireballEntity *)CreateEntityByName("steve_fireball");
	if (!pBall)
		return NULL;
	pBall->m_pSim = new SteveFireballSim_t;
	steve::FireballState &st = pBall->m_pSim->state;
	st = SteveShotFireball(SteveShotOf(pOwner));
	if (pOwner->GetCurrentCommand() && pOwner->IsPredictingWeapons())
		pBall->m_pSim->nShotCmd = pOwner->CurrentCommandNumber();
	pBall->m_pSim->vecStart = SteveToSource(st.pos);
	SteveForeseeFireball(pOwner, pBall->m_pSim, STEVE_EFFECT_FIREBALL);
	pBall->m_pSim->flBornTime = gpGlobals->curtime;
	pBall->m_pSim->prevPos = st.pos;
	pBall->m_pSim->flAcc = 0.0f;
	pBall->SetOwnerEntity(pOwner);
	pBall->ChangeTeam(pOwner->GetTeamNumber());
	pBall->SetAbsOrigin(SteveToSource(st.pos));
	SteveSyncFireball(pBall, false);
	pBall->m_flSimTime = gpGlobals->curtime;
	DispatchSpawn(pBall);
	pBall->SetThink(&CSteveFireballEntity::FireballFrame);
	pBall->SetNextThink(gpGlobals->curtime + gpGlobals->interval_per_tick);
	return pBall;
}

// Airblast, as CTFProjectile_Rocket::Deflected: the fireball turns toward where the Pyro aims at its current
// speed and becomes the Pyro's (team, owner, explosion credit). Only a Pyro's airblast does this; any other
// deflection (e.g. a bat with a deflect attribute) is ignored.
CSteveFireballEntity *CSteveFireballEntity::LaunchMob(CBaseEntity *pShooter, CBasePlayer *pCredit, int iKind, const Vector &vecFrom,
													  const Vector &vecToward, float flDamageScale)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	CSteveFireballEntity *pBall = pGrid ? (CSteveFireballEntity *)CreateEntityByName("steve_fireball") : NULL;
	if (!pBall)
		return NULL;
	pBall->m_pSim = new SteveFireballSim_t;
	steve::FireballState &st = pBall->m_pSim->state;
	const int iTeam = pShooter->GetTeamNumber();
	st = steve::mobFireballLaunch(SourceToSteve(vecFrom), SourceDirToSteve(vecToward), pShooter->entindex(),
								  steve::BlockOwner{pCredit ? pCredit->entindex() : -1, iTeam}, pGrid->World().random());
	if (iKind == STEVE_FIREBALL_SKULL_DANGEROUS)
		st.inertia = 0.73f; // WitherSkullEntity.getInertia
	pBall->m_iKind = iKind;
	pBall->m_pSim->flBornTime = gpGlobals->curtime;
	pBall->m_pSim->prevPos = st.pos;
	pBall->m_pSim->flAcc = 0.0f;
	pBall->m_pSim->hShooter = pShooter;
	pBall->m_pSim->hCredit = pCredit;
	pBall->m_pSim->flDamageScale = flDamageScale;
	pBall->SetOwnerEntity(pShooter);
	pBall->ChangeTeam(iTeam);
	pBall->SetAbsOrigin(SteveToSource(st.pos));
	SteveSyncFireball(pBall, false);
	pBall->m_flSimTime = gpGlobals->curtime;
	DispatchSpawn(pBall);
	pBall->SetThink(&CSteveFireballEntity::FireballFrame);
	pBall->SetNextThink(gpGlobals->curtime + gpGlobals->interval_per_tick);
	return pBall;
}

// A mob's projectile lands (FireballEntity.onHit / WitherSkullEntity.onHit): whatever it struck takes the direct
// hit (6, or a skull's 8 and Wither), then it explodes with radius 1, breaking blocks. Both are credited to the
// mob's Steve and name the mob in the kill feed.
void CSteveFireballEntity::MobImpact(const steve::ProjectileTickResult &result)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	CBaseEntity *pShooter = m_pSim->hShooter.Get();
	CBasePlayer *pCredit = m_pSim->hCredit.Get();
	CBaseEntity *pInflictor = pShooter ? pShooter : (CBaseEntity *)this;
	CBaseEntity *pAttacker = pCredit ? (CBaseEntity *)pCredit : pInflictor;
	const bool bSkull = m_iKind == STEVE_FIREBALL_SKULL || m_iKind == STEVE_FIREBALL_SKULL_DANGEROUS;
	const float flScale = m_pSim->flDamageScale;
	if (result.kind == steve::ProjectileTickResult::Kind::HitPlayer)
	{
		CBaseEntity *pVictim = UTIL_EntityByIndex(result.playerId);
		if (pVictim && pVictim->IsAlive() && pVictim->GetTeamNumber() != GetTeamNumber())
		{
			const float flHit = (bSkull ? steve::WitherBrain::kSkullDamage : (float)steve::SteveWorld::kFireballImpactDamage) * flScale;
			CTakeDamageInfo info(pInflictor, pAttacker, flHit, DMG_BLAST);
			info.SetDamagePosition(SteveToSource(result.location));
			pVictim->TakeDamage(info);
			CTFPlayer *pVictimPlayer = ToTFPlayer(pVictim);
			if (bSkull && pVictimPlayer && pVictimPlayer->IsAlive() && ToTFPlayer(pCredit))
			{
				// Wither II: a half-heart a second. As TF2's bleed (a tick every 0.5 s), for 5 seconds like the
				// wither skeleton's.
				pVictimPlayer->m_Shared.MakeBleed(ToTFPlayer(pCredit), NULL, 5.0f, MAX(1, (int)(flScale / 2.0f + 0.5f)));
			}
			// A skull that kills heals its wither.
			if (bSkull && pShooter && pShooter->IsAlive() && !pVictim->IsAlive())
				pShooter->TakeHealth(steve::WitherBrain::kSkullKillHeal * flScale, DMG_GENERIC);
		}
	}
	if (pGrid)
	{
		pGrid->World().explode(result.location, bSkull ? steve::WitherBrain::kSkullExplosionRadius : steve::SteveWorld::kFireballExplosionRadius,
							   m_pSim->state.owner, flScale, pShooter ? pShooter->entindex() : 0);
	}
}

void CSteveFireballEntity::Deflected(CBaseEntity *pDeflectedBy, Vector &vecDir)
{
	CTFPlayer *pPyro = ToTFPlayer(pDeflectedBy);
	if (!pPyro || !m_pSim || (!g_bSteveAirblast && !dynamic_cast<CTFFlameThrower *>(pPyro->GetActiveTFWeapon())))
		return;
	CBasePlayer *pShooter = ToBasePlayer(GetOwnerEntity()); // before it's the Pyro's
	steve::fireballRedirect(m_pSim->state, SourceDirToSteve(vecDir), pPyro->entindex(),
							steve::BlockOwner{pPyro->entindex(), pPyro->GetTeamNumber()});
	SteveSyncFireball(this, false); // its new heading, from the next tick on
	ChangeTeam(pPyro->GetTeamNumber());
	SetOwnerEntity(pPyro);
	if (m_pSim->nForeseenTicks)
		SteveCancelSelfEffect(pShooter, m_pSim->nShotCmd); // it won't burst where it was foreseen
	m_pSim->nForeseenTicks = 0;
	m_pSim->nShotCmd = 0; // no longer his shooter's: the shooter's client doesn't know where it'll go
	// A mob's, sent back: now the Pyro's (a reflected fireball kills a ghast outright).
	m_pSim->hCredit = pPyro;
	m_pSim->hShooter = NULL;
	if (pPyro->m_Shared.IsCritBoosted())
		m_bCrit = true;						 // a crit rocket, as CTFProjectile_Rocket::Deflected's SetCritical
	m_pSim->flBornTime = gpGlobals->curtime; // a fresh lifetime for the return trip
}

void CSteveFireballEntity::FireballThink()
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid || !m_pSim || gpGlobals->curtime - m_pSim->flBornTime > 10.0f)
	{
		UTIL_Remove(this);
		return;
	}
	steve::FireballState &state = m_pSim->state;
	const steve::ProjectileTickResult result = pGrid->World().tickFireball(state);
	++m_pSim->nTicks;
	SteveSyncFireball(this, result.kind != steve::ProjectileTickResult::Kind::Flying);
	if (m_iKind == STEVE_FIREBALL_SKULL || m_iKind == STEVE_FIREBALL_SKULL_DANGEROUS)
	{
		// ProjectileHelper.rotateTowardsMovement, for the skull's model.
		const double h = sqrt(state.delta.x * state.delta.x + state.delta.z * state.delta.z);
		if (h > 1.0e-6 || fabs(state.delta.y) > 1.0e-6)
		{
			m_flSkullYaw = (float)(atan2(state.delta.z, state.delta.x) * 180.0 / M_PI) + 90.0f;
			m_flSkullPitch = (float)(atan2(h, state.delta.y) * 180.0 / M_PI) - 90.0f;
		}
	}
	if (result.kind == steve::ProjectileTickResult::Kind::Flying)
		return;
	if (m_iKind == STEVE_FIREBALL_WIND_CHARGE)
	{
		WindBurst(result);
		UTIL_Remove(this);
		return;
	}
	if (m_iKind != STEVE_FIREBALL_STEVE)
	{
		MobImpact(result);
		UTIL_Remove(this);
		return;
	}

	// The fireball explodes like a Soldier's rocket (CTFBaseRocket::Explode): TF radius damage with the
	// rocket's damage, radius, falloff, distance ramp-up and rocket-jump self radius. There is no separate
	// direct-hit damage (rockets have none either); a direct hit is the blast at point blank. The same
	// radius damage reaches Steve's blocks and TNT through CSteveGrid::OnRadiusDamage.
	const Vector vecOrigin = SteveFireballBlastSite(state.delta, result); // pulled out of the wall a bit
	SetAbsOrigin(vecOrigin);

	// Against a block or the map, the shooter's client has flown the same fireball and lets him off at the same moment:
	// it plays the blast and moves him itself, in its run of the command this lands at.
	CTFPlayer *pShooter = ToTFPlayer(GetOwnerEntity());
	const bool bPredicted = pShooter && pShooter->IsAlive() && m_iKind == STEVE_FIREBALL_STEVE &&
							SteveBurstQueued(pShooter, m_pSim, STEVE_EFFECT_FIREBALL, vecOrigin, vec3_origin, result.kind == steve::ProjectileTickResult::Kind::HitPlayer);

	Steve_SendExplosion(vecOrigin, 1.0f, false, bPredicted ? pShooter : NULL); // the fireball's power
	{
		CPASAttenuationFilter filter(this, "Steve.entity.generic.explode");
		if (bPredicted)
			filter.RemoveRecipient(pShooter);
		EmitSound(filter, entindex(), "Steve.entity.generic.explode");
	}
	CSoundEnt::InsertSound(SOUND_COMBAT, vecOrigin, 1024, 3.0);

	CBaseEntity *pAttacker = GetOwnerEntity();
	if (pAttacker && TFGameRules()) // no attacker, no damage (as rockets): it could hurt teammates otherwise
	{
		int bitsDamage = g_aWeaponDamageTypes[TF_WEAPON_ROCKETLAUNCHER]; // DMG_BLAST | DMG_HALF_FALLOFF | DMG_USEDISTANCEMOD
		if (m_bCrit)
			bitsDamage |= DMG_CRITICAL;
		CTakeDamageInfo info(this, pAttacker, NULL, vec3_origin, vecOrigin, (float)steve::SteveWorld::kFireballImpactDamage * SteveTfScale() * steve_fireball_damage_scale.GetFloat(), bitsDamage, TF_DMG_CUSTOM_NONE);
		CTFRadiusDamageInfo radiusinfo(&info, vecOrigin, steve_fireball_radius.GetFloat(), NULL, TF_ROCKET_RADIUS_FOR_RJS);
		// His own blast still hurts him here, but its push is the scheduled effect's.
		const Vector vecShooterVelocity = bPredicted ? pShooter->GetAbsVelocity() : vec3_origin;
		TFGameRules()->RadiusDamage(radiusinfo);
		if (bPredicted)
			pShooter->SetAbsVelocity(vecShooterVelocity);
	}
	UTIL_Remove(this);
}

void CSteveFireballEntity::FireballFrame()
{
	if (!m_pSim)
	{
		UTIL_Remove(this);
		return;
	}
	m_pSim->flAcc += gpGlobals->frametime;
	int nSteps = 0;
	while (m_pSim->flAcc >= STEVE_TICK_INTERVAL && nSteps++ < 4)
	{
		m_pSim->flAcc -= STEVE_TICK_INTERVAL;
		m_pSim->prevPos = m_pSim->state.pos;
		m_flSimTime = m_flSimTime + STEVE_TICK_INTERVAL;
		FireballThink();
		if (GetEFlags() & EFL_KILLME)
			return;
	}
	SteveLerpProjectile(this, m_pSim->prevPos, m_pSim->state.pos, m_pSim->flAcc);
}

//-----------------------------------------------------------------------------
// Per-player weapon state
//-----------------------------------------------------------------------------
struct SteveWeaponState_t
{
	int iSlot;
	bool bPrimary, bSecondary;
	float flDrawStart;					   // bow draw / crossbow load start, 0 when not drawing
	bool bCrossbowLoaded;				   // CrossbowItem.isCharged: a bolt is in, the next right click fires
	bool bLoadStartPlayed, bLoadMidPlayed; // CrossbowItem.startSoundPlayed / midLoadSoundPlayed this charge
	float flLastSwing;
	float flLastGrounded; // last time he stood on something; the sword crit needs steve_crit_airtime since
	float flNextPearl;
	float flNextFireball;
	float flNextWindCharge;
	float flFallPeakZ;	 // the highest he has been since he last stood on something (the mace's fall distance)
	float flNextHorn;	 // the goat horn is ready again
	float flHornApplyAt; // when the tooted mode takes effect (0 = none pending)
	int iHornPending;
	Vector vecHornPending;						  // the aimed spot, for Target
	float flNextEgg[(int)steve::MobType::Count];  // each mob's egg has its own cooldown; it isn't reset by dying
	bool bEggCooling[(int)steve::MobType::Count]; // the egg was on cooldown last tick, so its recharge still needs announcing
	float flNextPlace;							  // right-click repeat
	float flNextFlint;							  // flint and steel's own cooldown, apart from placing's
	bool bAmmoGiven;							  // this life's arrows and bolts have been handed out
	int iEggPick;								  // the Spawn Egg Chicken's chosen mob + 1 (steve_egg_pick), 0 for none: the menu is up
	bool bWasDead;								  // not alive as Steve last tick: his next life starts every egg's cooldown
	// Mining
	bool bMining;
	steve::BlockPos mineCell;
	float flMineProgress;
	float flMineDelayUntil; // Minecraft waits 5 ticks after a block breaks
};
static SteveWeaponState_t s_Weapon[MAX_PLAYERS + 1];

static CTFPlayer *SteveWeaponPlayer()
{
	CTFPlayer *pPlayer = ToTFPlayer(UTIL_GetCommandClient());
	if (!pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass(TF_CLASS_STEVE))
		return NULL;
	return pPlayer;
}

CON_COMMAND(steve_items, "Print the TF2 items backing Steve's hotbar and his equipped loadout (server).")
{
	CTFPlayer *pPlayer = ToTFPlayer(UTIL_GetCommandClient());
	if (!pPlayer)
		return;
	CBaseCombatWeapon *pActive = pPlayer->GetActiveWeapon();
	Msg("steve_items: class %d, active weapon %s\n", pPlayer->GetPlayerClass()->GetClassIndex(), pActive ? pActive->GetClassname() : "none");
	for (int i = 0; i < STEVE_HOTBAR_COUNT; ++i)
	{
		CTFSteveWeapon *pWeapon = SteveHotbarWeapon(pPlayer, i);
		CEconItemView *pItem = pWeapon ? pWeapon->GetAttributeContainer()->GetItem() : NULL;
		Msg("  hotbar %d: %s def %d kind %d\n", i + 1, pWeapon ? pWeapon->GetClassname() : "(none)",
			pItem ? pItem->GetItemDefIndex() : -1, (int)SteveHotbarKind(pPlayer, i));
	}
	const int iSlots[] = {LOADOUT_POSITION_PRIMARY, LOADOUT_POSITION_SECONDARY, LOADOUT_POSITION_MELEE, LOADOUT_POSITION_BUILDING};
	for (int i = 0; i < ARRAYSIZE(iSlots); ++i)
	{
		CEconItemView *pItem = pPlayer->Inventory()->GetItemInLoadout(TF_CLASS_STEVE, iSlots[i]);
		Msg("  loadout slot %d: def %d id %llu%s\n", iSlots[i], pItem ? pItem->GetItemDefIndex() : -1,
			pItem ? pItem->GetItemID() : 0ull, pItem && IsSteveVirtualItemId(pItem->GetItemID()) ? " (virtual)" : "");
	}
}

// Keeps TF2's active weapon on the item in the held hotbar slot (tf_weapon_steve.h), so TF code that
// looks at the active weapon (the sword's kill credit, for one) sees what Steve is holding.
static void SteveSyncActiveWeapon(CTFPlayer *pPlayer, const SteveWeaponState_t &w)
{
	CTFSteveWeapon *pWeapon = SteveHotbarWeapon(pPlayer, w.iSlot - 1);
	if (pWeapon && pPlayer->GetActiveWeapon() != pWeapon)
		pPlayer->Weapon_Switch(pWeapon);
}

CON_COMMAND(steve_select, "steve_select <1-8>: the hotbar slot the client is holding.")
{
	CTFPlayer *pPlayer = SteveWeaponPlayer();
	if (!pPlayer || args.ArgC() < 2)
		return;
	SteveWeaponState_t &w = s_Weapon[pPlayer->entindex()];
	w.iSlot = clamp(atoi(args.Arg(1)), 1, (int)STEVE_HOTBAR_COUNT);
	w.flDrawStart = 0.0f;
	w.bMining = false;
	w.iEggPick = 0; // leaving the chicken (or pressing its key again) puts its menu back up
	SteveSyncActiveWeapon(pPlayer, w);
}

void SteveServer_Deny(CBasePlayer *pPlayer);
static void StevePitchedSound(CTFPlayer *pPlayer, const char *pszSound, float flPitch, bool bPredicted);

CON_COMMAND(steve_horn_toot, "steve_horn_toot <0-3> [x y z]: toot the held goat horn: 0 attack (ponder), 1 target (admire, at the point the client aimed), 2 stop (yearn), 3 return (seek). The client sends it (steve_horn).")
{
	CTFPlayer *pPlayer = SteveWeaponPlayer();
	if (!pPlayer || args.ArgC() < 2)
		return;
	SteveWeaponState_t &w = s_Weapon[pPlayer->entindex()];
	const int iMode = atoi(args.Arg(1));
	if (iMode < 0 || iMode > 3 || SteveHeldItem(pPlayer, w.iSlot) != STEVE_HELD_HORN)
		return;
	if (gpGlobals->curtime < w.flNextHorn)
	{
		SteveServer_Deny(pPlayer);
		return;
	}
	if (iMode == 1)
	{
		// Target: the spot his client showed the marker at, if it's a sane point (the mobs obey it after the delay).
		Vector vecAt(atof(args.Arg(2)), atof(args.Arg(3)), atof(args.Arg(4)));
		if (args.ArgC() >= 5 && IsFinite(vecAt.x) && IsFinite(vecAt.y) && IsFinite(vecAt.z) && vecAt.IsValid() && vecAt.Length() < MAX_COORD_FLOAT)
			w.vecHornPending = vecAt;
		else
		{
			// Otherwise where he's aiming now.
			Vector vecFwd;
			AngleVectors(pPlayer->EyeAngles(), &vecFwd);
			trace_t tr;
			CTraceFilterSimple filter(pPlayer, COLLISION_GROUP_NONE);
			UTIL_TraceLine(pPlayer->EyePosition(), pPlayer->EyePosition() + vecFwd * 8192.0f, MASK_SOLID, &filter, &tr);
			if (tr.fraction >= 1.0f)
			{
				SteveServer_Deny(pPlayer); // aiming at the sky
				return;
			}
			w.vecHornPending = tr.endpos + tr.plane.normal * 4.0f;
		}
	}
	// The instruments in Minecraft's order: ponder 0, seek 2, admire 4, yearn 6.
	static const char *const s_pszHorn[] = {"Steve.item.goat_horn.sound.0", "Steve.item.goat_horn.sound.4", "Steve.item.goat_horn.sound.6", "Steve.item.goat_horn.sound.2"};
	StevePitchedSound(pPlayer, s_pszHorn[iMode], 0.0f, false);
	w.flNextHorn = gpGlobals->curtime + steve_horn_cooldown.GetFloat();
	w.iHornPending = iMode;
	w.flHornApplyAt = gpGlobals->curtime + MAX(0.0f, steve_horn_delay.GetFloat());
	engine->ClientCommand(pPlayer->edict(), "steve_egg_done\n"); // back to the weapon he had, as the egg and the Engineer's PDA do (hud_steve.cpp)
}

CON_COMMAND(steve_egg_pick, "steve_egg_pick <mob>: the mob the held Spawn Egg Chicken places next (steve::MobType), or -1 to go back to its menu.")
{
	CTFPlayer *pPlayer = SteveWeaponPlayer();
	if (!pPlayer || args.ArgC() < 2)
		return;
	SteveWeaponState_t &w = s_Weapon[pPlayer->entindex()];
	const int iMob = atoi(args.Arg(1));
	if (iMob < 0 || (SteveMobPlayable(iMob) && SteveHeldItem(pPlayer, w.iSlot) == STEVE_HELD_EGG))
		w.iEggPick = iMob + 1; // -1 gives 0
}

// A Minecraft sound at a pitch (1 = as recorded), heard by everyone near the player.
// bPredicted: the shooter's client plays this itself (c_steve_grid.cpp SteveClient_RunCommand), so they're left out.
static void StevePitchedSound(CTFPlayer *pPlayer, const char *pszSound, float flPitch, bool bPredicted = false)
{
	CPASAttenuationFilter filter(pPlayer, pszSound);
	if (bPredicted)
		filter.UsePredictionRules();
	EmitSound_t ep;
	ep.m_pSoundName = pszSound;
	if (flPitch > 0.0f) // 0: the soundscript's own pitch
	{
		ep.m_nPitch = clamp((int)(flPitch * 100.0f + 0.5f), 1, 255);
		ep.m_nFlags |= SND_CHANGE_PITCH;
	}
	CBaseEntity::EmitSound(filter, pPlayer->entindex(), ep);
}

// TF's random crit roll (CTFWeaponBase::CalcIsAttackCritical) for the weapon backing a hotbar slot. Always false when
// the server has random crits off, as CalcIsAttackCritical only rolls when they're on.
static bool SteveRollRandomCrit(CTFPlayer *pPlayer, int iHotbarSlot)
{
	CTFSteveWeapon *pWeapon = SteveHotbarWeapon(pPlayer, iHotbarSlot);
	if (!pWeapon)
		return false;
	pWeapon->CalcIsAttackCritical();
	return pWeapon->IsCurrentAttackARandomCrit();
}

static void SteveShootArrows(CTFPlayer *pPlayer, float flVelocity, bool bCrit, double flBaseDamage, const float *pSpread, int nArrows, float flPower = -1.0f, bool bRandomCrit = false)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid)
		return;
	// What the arrows start as is worked out from the shooter's command, as his client does for its own copies.
	const SteveShot_t shot = SteveShotOf(pPlayer);
	const steve::Vec3d eye = SteveShotArrowPos(shot);
	int64_t seed;
	steve::JavaRandom shotRng(SteveShotSeed(seed) ? seed : pGrid->World().random().nextLong());
	for (int i = 0; i < nArrows; ++i)
	{
		const steve::Vec3d delta = SteveShotArrowDelta(shot, flVelocity, pSpread ? pSpread[i] : 0.0f, shotRng);
		CSteveArrowEntity *pArrow = CSteveArrowEntity::Launch(pPlayer, eye.x, eye.y, eye.z, delta.x, delta.y, delta.z, bCrit, flBaseDamage);
		if (pArrow)
			pArrow->m_pSim->bRandomCrit = bRandomCrit;
	}
	steve::JavaRandom &rand = pGrid->World().random();
	if (flPower < 0.0f)
	{
		// CrossbowItem.performShooting: one crossbow.shoot per arrow, the middle at pitch 1 and the sides
		// at getRandomShotPitch (1 / (random * 0.5 + 1.8) + 0.63 or 0.43, which side gets which is random).
		const bool bHigh = rand.nextBoolean();
		for (int i = 0; i < nArrows; ++i)
			StevePitchedSound(pPlayer, "Steve.item.crossbow.shoot",
							  i == 0 ? 1.0f : 1.0f / (rand.nextFloat() * 0.5f + 1.8f) + ((i == 1) == bHigh ? 0.63f : 0.43f), true);
		return;
	}
	// BowItem.releaseUsing: pitch 1 / (random * 0.4 + 1.2) + power * 0.5, so a fuller draw sounds higher.
	StevePitchedSound(pPlayer, "Steve.entity.arrow.shoot", 1.0f / (rand.nextFloat() * 0.4f + 1.2f) + flPower * 0.5f, true);
}

// The bow has its own arrows (primary ammo); the crossbow has its own bolts (secondary ammo),
// one per shot (a crossbow shot fires three arrows). Pearls and fireballs have their own pools too.
void SteveServer_Deny(CBasePlayer *pPlayer)
{
	CSingleUserRecipientFilter filter(pPlayer);
	CBaseEntity::EmitSound(filter, pPlayer->entindex(), "Player.DenyWeaponSelection");
}

static bool SteveSpendAmmo(CTFPlayer *pPlayer, int iAmmoType, const char *)
{
	if (pPlayer->GetAmmoCount(iAmmoType) < 1)
	{
		SteveServer_Deny(pPlayer);
		return false;
	}
	pPlayer->RemoveAmmo(1, iAmmoType);
	return true;
}

static bool SteveSpendArrows(CTFPlayer *pPlayer, int iAmmoType)
{
	return SteveSpendAmmo(pPlayer, iAmmoType, iAmmoType == TF_AMMO_PRIMARY ? "Out of arrows" : "Out of bolts");
}

// Ammo packs, dropped ammo and dispensers give primary, secondary and metal only. CTFPlayer::GiveAmmo calls
// this when they give Steve primary ammo: pearls and fireballs refill by the same fraction of their maximum
// (rounded up, as packs round). Returns how many were added.
int SteveServer_GiveProjectileAmmo(CTFPlayer *pPlayer, int iPrimaryCount)
{
	const int iMaxPrimary = pPlayer->GetMaxAmmo(TF_AMMO_PRIMARY);
	if (iMaxPrimary <= 0 || iPrimaryCount <= 0)
		return 0;
	const float flRatio = MIN(1.0f, (float)iPrimaryCount / (float)iMaxPrimary);
	int iAdded = 0;
	const int iPools[] = {STEVE_AMMO_PEARLS, STEVE_AMMO_FIREBALLS};
	for (int i = 0; i < ARRAYSIZE(iPools); ++i)
	{
		const int iCount = (int)ceilf(pPlayer->GetMaxAmmo(iPools[i]) * flRatio - 0.001f);
		iAdded += pPlayer->GiveAmmo(iCount, iPools[i], true, kAmmoSource_Pickup);
	}
	return iAdded;
}

// EnderPearlItem.use: throw a pearl, then a 20-tick cooldown.
static void StevePearlThrow(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	if (gpGlobals->curtime < w.flNextPearl || !SteveSpendAmmo(pPlayer, STEVE_AMMO_PEARLS, "Out of ender pearls"))
		return;
	w.flNextPearl = gpGlobals->curtime + steve_pearl_cooldown.GetFloat();
	StevePitchedSound(pPlayer, "Steve.entity.ender_pearl.throw", 0.0f, true);
	CSteveEnderPearlEntity::Throw(pPlayer);
}

// A ghast's shot (GhastEntity.FireballAttackGoal), from Steve's eye along his view.
static void SteveFireballShoot(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	if (gpGlobals->curtime < w.flNextFireball || !SteveSpendAmmo(pPlayer, STEVE_AMMO_FIREBALLS, "Out of fireballs"))
		return;
	w.flNextFireball = gpGlobals->curtime + steve_fireball_cooldown.GetFloat();
	StevePitchedSound(pPlayer, "Steve.entity.ghast.shoot", 0.0f, true);
	CSteveFireballEntity *pBall = CSteveFireballEntity::Launch(pPlayer);
	if (pBall && SteveRollRandomCrit(pPlayer, STEVE_HOTBAR_SECONDARY))
		pBall->m_bCrit = true; // its blast is DMG_CRITICAL, as a reflected crit rocket's
}

// WindChargeItem.use: throw a wind charge (the fire charge's ammo pool), then a 10-tick cooldown.
static void SteveWindChargeShoot(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	if (gpGlobals->curtime < w.flNextWindCharge || !SteveSpendAmmo(pPlayer, STEVE_AMMO_FIREBALLS, "Out of wind charges"))
		return;
	w.flNextWindCharge = gpGlobals->curtime + steve_wind_charge_cooldown.GetFloat();
	StevePitchedSound(pPlayer, "Steve.entity.wind_charge.throw", 0.0f, true);
	CSteveFireballEntity::LaunchWindCharge(pPlayer);
}

// SpawnEggItem.useOn: put the egg's mob on the surface Steve is aiming at (steve_mob_server.cpp).
// Unlimited uses; each mob has its own cooldown.
static void SteveEggUse(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	const int iMob = w.iEggPick - 1;
	if (!SteveMobPlayable(iMob) || gpGlobals->curtime < w.flNextEgg[iMob])
		return;
	if (SteveServer_CountMobs(pPlayer, iMob) >= SteveMobCap(iMob))
	{
		SteveServer_Deny(pPlayer); // at its cap (steve_mob_cap_*): refused, and the cooldown isn't spent
		return;
	}
	if (SteveServer_UseSpawnEgg(pPlayer, (steve::MobType)iMob))
	{
		w.flNextEgg[iMob] = gpGlobals->curtime + s_pEggCooldowns[iMob]->GetFloat();
		w.bEggCooling[iMob] = true;
		w.iEggPick = 0;
		engine->ClientCommand(pPlayer->edict(), "steve_egg_done egg\n"); // he goes back to the weapon he had (hud_steve.cpp); the server can't pick his slot
	}
}

// The cooldown on the item in hotbar slot iSlot (0-2) for the HUD's overlay: when it's ready and how long it is.
static void SteveSlotCooldown(CTFPlayer *pPlayer, const SteveWeaponState_t &w, int iSlot, float &flEnd, float &flLength)
{
	flEnd = flLength = 0.0f;
	switch (SteveHotbarKind(pPlayer, iSlot))
	{
	case STEVE_ITEM_ENDER_PEARL:
		flEnd = w.flNextPearl;
		flLength = steve_pearl_cooldown.GetFloat();
		break;
	// The sword's recharge, for the crosshair's attack indicator (the hotbar doesn't draw it on the sword).
	case STEVE_ITEM_SWORD:
	case STEVE_ITEM_AXE:
	case STEVE_ITEM_PICKAXE:
	case STEVE_ITEM_HOE:
	case STEVE_ITEM_MACE:
		flLength = steve::hud::meleeRechargeTicks(SteveMeleeTool(SteveHotbarKind(pPlayer, iSlot))->attackSpeed) * STEVE_TICK_INTERVAL;
		flEnd = w.flLastSwing + flLength;
		break;
	case STEVE_ITEM_FIRE_CHARGE:
		flEnd = w.flNextFireball;
		flLength = steve_fireball_cooldown.GetFloat();
		break;
	case STEVE_ITEM_WIND_CHARGE:
		flEnd = w.flNextWindCharge;
		flLength = steve_wind_charge_cooldown.GetFloat();
		break;
	case STEVE_ITEM_SPAWN_EGG:
	{
		const int iMob = w.iEggPick - 1;
		if (iMob >= 0 && iMob < (int)steve::MobType::Count)
		{
			flEnd = w.flNextEgg[iMob];
			flLength = s_pEggCooldowns[iMob]->GetFloat();
		}
		break;
	}
	default:
		break;
	}
}

// Moves other players back to where this player's client saw them, for the length of a scope. Only inside a
// usercmd (the commands in steve_weapons_server.cpp's SteveServer_RunCommand), where there's a command to compensate for.
struct SteveLagCompensation
{
	explicit SteveLagCompensation(CTFPlayer *p) : m_pPlayer(p->GetCurrentCommand() ? p : NULL)
	{
		if (m_pPlayer)
			lagcompensation->StartLagCompensation(m_pPlayer, m_pPlayer->GetCurrentCommand());
	}
	~SteveLagCompensation()
	{
		if (m_pPlayer)
			lagcompensation->FinishLagCompensation(m_pPlayer);
	}
	CTFPlayer *m_pPlayer;
};

// The melee item in the held slot (the sword if it somehow holds none).
static const steve::MeleeTool &SteveHeldMeleeTool(CTFPlayer *pPlayer, const SteveWeaponState_t &w)
{
	const steve::MeleeTool *pTool = SteveMeleeTool(SteveHotbarKind(pPlayer, SteveHotbarResolve(pPlayer, w.iSlot - 1)));
	return pTool ? *pTool : steve::kSword;
}

// How far he has fallen (blocks): from the highest point since he last stood on something. The mace's smash needs 1.5.
static float SteveFallDistance(CTFPlayer *pPlayer, const SteveWeaponState_t &w)
{
	return SteveFallDistanceFrom(pPlayer, w.flFallPeakZ);
}

// MaceItem.hurtEnemy and the Wind Burst enchantment, after a smash hit on pVictim: his fall stops (and starts over from
// here), enemies near the victim are thrown, and a burst at his feet bounces him up and pushes enemies off him.
static void SteveMaceSmash(CTFPlayer *pPlayer, SteveWeaponState_t &w, CBaseEntity *pVictim, float flFall)
{
	// What it does to him (his fall stops, the wind burst bounces him) is the shared effect, which his client applies in
	// its run of this same command when its own swing hit too. It's told this one happened, in case it didn't see it.
	const bool bPredicted = pPlayer->IsPredictingWeapons() && pPlayer->GetCurrentCommand();
	SteveSelfEffect_t e;
	e.id = bPredicted ? pPlayer->CurrentCommandNumber() : 0;
	e.applyCmd = e.id;
	e.kind = STEVE_EFFECT_MACE;
	e.vecA = pPlayer->GetAbsOrigin();
	e.vecB.x = (float)SteveMaceSmashSound(pVictim, flFall);
	SteveApplySelfEffect(pPlayer, e);
	w.flFallPeakZ = pPlayer->GetAbsOrigin().z;
	if (bPredicted)
		SteveSendSelfEffect(pPlayer, e);

	// His client plays the smash itself (when it saw it, or when it's told), so he's left out of these.
	const char *pszSmash = SteveMaceSmashSoundName((int)e.vecB.x);
	{
		CPASAttenuationFilter filter(pPlayer, pszSmash);
		if (bPredicted)
			filter.UsePredictionRules();
		pPlayer->EmitSound(filter, pPlayer->entindex(), pszSmash);
	}

	// MaceItem.knockback: other enemies within 3.5 blocks of the victim, away from it and 0.7 up.
	const Vector vecAt = pVictim->GetAbsOrigin();
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		CTFPlayer *pNear = ToTFPlayer(UTIL_PlayerByIndex(i));
		if (!pNear || !pNear->IsAlive() || pNear == pPlayer || pNear == pVictim || pNear->GetTeamNumber() == pPlayer->GetTeamNumber())
			continue;
		Vector vecOff = pNear->GetAbsOrigin() - vecAt;
		const float flDist = vecOff.Length() / STEVE_BLOCK_HU;
		const float flPower = steve::maceKnockback(flDist, flFall) * steve_mace_knockback_scale.GetFloat() * steve_wind_speed.GetFloat();
		if (flPower <= 0.0f)
			continue;
		vecOff.z = 0.0f;
		VectorNormalize(vecOff);
		pNear->ApplyGenericPushbackImpulse(vecOff * flPower + Vector(0, 0, steve::kMaceKnockbackPower * steve_wind_speed.GetFloat() * steve_mace_knockback_scale.GetFloat()), pPlayer);
	}

	const int iLevel = clamp(steve_mace_wind_burst_level.GetInt(), 0, 3);
	if (iLevel > 0)
	{
		CPASAttenuationFilter filter(pPlayer, "Steve.entity.wind_charge.wind_burst");
		if (bPredicted)
			filter.UsePredictionRules();
		pPlayer->EmitSound(filter, pPlayer->entindex(), "Steve.entity.wind_charge.wind_burst");
		Steve_SendExplosion(e.vecA, steve::kWindBurstRadius, true, bPredicted ? pPlayer : NULL);
		SteveAirblast(pPlayer, e.vecA, Vector(0, 0, 1)); // his own bounce was the effect's
	}
}

static void SteveSwordSwing(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	const steve::MeleeTool &tool = SteveHeldMeleeTool(pPlayer, w);
	const SteveItemKind_t eKind = SteveHotbarKind(pPlayer, SteveHotbarResolve(pPlayer, w.iSlot - 1));
	const int ticksSince = (int)((gpGlobals->curtime - w.flLastSwing) / STEVE_TICK_INTERVAL);
	const float strength = steve::attackStrengthScale(ticksSince, tool.attackSpeed);
	w.flLastSwing = gpGlobals->curtime;

	Vector fwd;
	AngleVectors(pPlayer->EyeAngles(), &fwd);
	const Vector start = pPlayer->EyePosition();
	const Vector end = start + fwd * steve_sword_reach.GetFloat() * STEVE_BLOCK_HU;
	const Vector ext(10, 10, 10);
	SteveLagCompensation lagComp(pPlayer); // the hit and its damage are decided against the targets as the swinger saw them
	trace_t tr;
	CTraceFilterSimple filter(pPlayer, COLLISION_GROUP_NONE);
	UTIL_TraceHull(start, end, -ext, ext, MASK_SOLID, &filter, &tr);
	{
		// The swinger's client plays this itself (c_steve_grid.cpp SteveClient_RunCommand); UsePredictionRules leaves them out.
		CPASAttenuationFilter swingFilter(pPlayer, "Steve.entity.player.attack.strong");
		swingFilter.UsePredictionRules();
		pPlayer->EmitSound(swingFilter, pPlayer->entindex(), "Steve.entity.player.attack.strong");
	}
	if (!tr.m_pEnt || tr.m_pEnt->IsWorld())
		return;

	steve::MeleeState ms;
	ms.attackStrength = strength;
	const bool bAir = pPlayer->GetGroundEntity() == NULL;
	ms.onGround = !bAir;
	ms.airSeconds = gpGlobals->curtime - w.flLastGrounded;
	const bool bJumpCrit = steve::isMeleeJumpCrit(ms, steve_crit_airtime.GetFloat());
	float flDamage = tool.damage * SteveTfScale() * steve_sword_damage_scale.GetFloat() * steve::meleeStrengthMultiplier(strength);
	// The mace: a fall of more than 1.5 blocks adds damage after the swing's strength scaling (Player.attack).
	const float flFall = SteveFallDistance(pPlayer, w);
	const bool bSmash = eKind == STEVE_ITEM_MACE && steve::maceCanSmash(flFall);
	if (bSmash)
		flDamage += steve::maceSmashBonus(flFall) * SteveTfScale() * steve_mace_smash_scale.GetFloat();

	CTakeDamageInfo info(pPlayer, pPlayer, flDamage, DMG_CLUB, TF_DMG_CUSTOM_NONE);
	CalculateMeleeDamageForce(&info, fwd, tr.endpos, 1.0f);
	info.SetDamagePosition(tr.endpos);
	if (bJumpCrit)
	{
		// design doc: hitting while in the air is a full TF2 crit. The 3x multiplier keys off DMG_CRITICAL
		// (CRIT_FULL alone does nothing; only CRIT_MINI is applied from the crit type). The mace's are mini-crits.
		if (eKind == STEVE_ITEM_MACE)
		{
			info.SetCritType(CTakeDamageInfo::CRIT_MINI);
		}
		else
		{
			info.AddDamageType(DMG_CRITICAL);
			info.SetCritType(CTakeDamageInfo::CRIT_FULL);
		}
	}
	if (tr.m_pEnt->IsPlayer() && tr.m_pEnt->GetTeamNumber() == pPlayer->GetTeamNumber())
		return;
	CBaseCombatCharacter *pVictim = tr.m_pEnt->MyCombatCharacterPointer();
	const bool bWasAlive = pVictim && pVictim->IsAlive();
	tr.m_pEnt->DispatchTraceAttack(info, fwd, &tr);
	ApplyMultiDamage();
	if (pVictim)
		Steve_SendHit(pVictim, bJumpCrit);
	if (bSmash)
		SteveMaceSmash(pPlayer, w, tr.m_pEnt, flFall);
	if (!pVictim)
		return;
	// Diamond pickaxe: a kill grants a speed boost. Netherite hoe: a jump-crit or full-meter hit heals a fraction of his health.
	if (eKind == STEVE_ITEM_PICKAXE && bWasAlive && !pVictim->IsAlive())
		pPlayer->m_Shared.AddCond(TF_COND_SPEED_BOOST, steve_pickaxe_boost_time.GetFloat());
	else if (eKind == STEVE_ITEM_HOE && (bJumpCrit || strength >= 1.0f))
		pPlayer->TakeHealth(pPlayer->GetMaxHealth() * (bJumpCrit ? steve_hoe_heal_fraction : steve_hoe_charged_heal_fraction).GetFloat(), DMG_GENERIC);
}

static void SteveBowDown(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	w.flDrawStart = gpGlobals->curtime;
}

static void SteveBowUp(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	if (w.flDrawStart <= 0.0f)
		return;
	const int ticks = (int)((gpGlobals->curtime - w.flDrawStart) / STEVE_TICK_INTERVAL);
	w.flDrawStart = 0.0f;
	const SteveHeld_t held = SteveHeldItem(pPlayer, w.iSlot);
	if (held == STEVE_HELD_BOW)
	{
		const float power = steve::bowPowerForTime(ticks);
		if (!steve::bowCanFire(power) || !SteveSpendArrows(pPlayer, TF_AMMO_PRIMARY))
			return;
		SteveShootArrows(pPlayer, steve::bowVelocity(power), steve::bowIsCrit(power), steve::kBowArrowBaseDamage, NULL, 1, power,
						 SteveRollRandomCrit(pPlayer, STEVE_HOTBAR_RANGED));
	}
	else if (held == STEVE_HELD_CROSSBOW)
	{
		// CrossbowItem.onPlayerStoppedUsing: a full charge loads it (and takes the ammo); firing is the next click.
		if (w.bCrossbowLoaded || steve::crossbowChargeForTime(ticks) < 1.0f || !SteveSpendArrows(pPlayer, TF_AMMO_SECONDARY))
			return;
		w.bCrossbowLoaded = true;
		// CrossbowItem.releaseUsing: pitch 1 / (random * 0.5 + 1) + 0.2.
		CSteveGrid *pGrid = CSteveGrid::Get();
		StevePitchedSound(pPlayer, "Steve.item.crossbow.loading_end", pGrid ? 1.0f / (pGrid->World().random().nextFloat() * 0.5f + 1.0f) + 0.2f : 1.0f, true);
	}
}

// CrossbowItem.onItemRightClick on a charged crossbow: fire, and it's empty again.
static void SteveCrossbowFire(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	w.bCrossbowLoaded = false;
	SteveShootArrows(pPlayer, steve::kCrossbowVelocity, true, 2.0, steve::kMultishotAngles.data(), 3, -1.0f, SteveRollRandomCrit(pPlayer, STEVE_HOTBAR_RANGED));
}

static void StevePlaceSlot(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	// Right-clicking a rail rides it unless rails are held (so a track can be laid
	// without boarding it); crouch to place something else on a rail instead.
	if (!SteveHeldIsRail(SteveHeldItem(pPlayer, w.iSlot)) && SteveServer_RideRail(pPlayer))
	{
		w.flNextPlace = gpGlobals->curtime + 0.2f;
		return;
	}
	switch (SteveHeldItem(pPlayer, w.iSlot))
	{
	case STEVE_HELD_BLOCK:
		SteveServer_Place(pPlayer, "block");
		break;
	case STEVE_HELD_TNT:
		SteveServer_Place(pPlayer, "tnt");
		break;
	case STEVE_HELD_LADDER:
		SteveServer_Place(pPlayer, "ladder");
		break;
	case STEVE_HELD_FLINT:
		if (gpGlobals->curtime >= w.flNextFlint)
		{
			SteveServer_Ignite(pPlayer);
			w.flNextFlint = gpGlobals->curtime + 0.4f;
		}
		return; // leaves the block placing cooldown alone
	case STEVE_HELD_RAIL:
		SteveServer_Place(pPlayer, "rail");
		break;
	case STEVE_HELD_RAIL_UP:
		SteveServer_Place(pPlayer, "rail_up");
		break;
	case STEVE_HELD_RAIL_DOWN:
		SteveServer_Place(pPlayer, "rail_down");
		break;
	default:
		break;
	}
	w.flNextPlace = gpGlobals->curtime + 0.1; // Minecraft repeats use every 4 ticks (0.2 s); Steve's buffed to about twice as fast
}

static void SteveSecondaryDown(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	const SteveHeld_t held = SteveHeldItem(pPlayer, w.iSlot);
	if (SteveHeldIsPlaced(held) || held == STEVE_HELD_FLINT)
		StevePlaceSlot(pPlayer, w);
	else if (SteveServer_RideRail(pPlayer))
		return;
	else if (held == STEVE_HELD_CROSSBOW && w.bCrossbowLoaded)
		SteveCrossbowFire(pPlayer, w);
	else if (held == STEVE_HELD_BOW || held == STEVE_HELD_CROSSBOW)
		SteveBowDown(pPlayer, w);
	else if (held == STEVE_HELD_PEARL)
		StevePearlThrow(pPlayer, w);
	else if (held == STEVE_HELD_FIREBALL)
		SteveFireballShoot(pPlayer, w);
	else if (held == STEVE_HELD_WIND_CHARGE)
		SteveWindChargeShoot(pPlayer, w);
	else if (held == STEVE_HELD_EGG)
		SteveEggUse(pPlayer, w);
}

static void SteveSecondaryUp(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	const SteveHeld_t held = SteveHeldItem(pPlayer, w.iSlot);
	if (held == STEVE_HELD_BOW || held == STEVE_HELD_CROSSBOW)
		SteveBowUp(pPlayer, w);
}

static void SteveMineStep(CTFPlayer *pPlayer, SteveWeaponState_t &w)
{
	steve::BlockPos cell;
	steve::BlockState state;
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid || !SteveServer_AimedBlock(pPlayer, cell, state))
	{
		w.bMining = false;
		return;
	}
	if (gpGlobals->curtime < w.flMineDelayUntil)
		return;
	w.bMining = true;
	w.mineCell = cell;
	// Mining deals damage like any other source, so progress is kept on the block when mining stops
	// (and carries over to other players' damage). A full mining job is one block's worth of health.
	const float flDamage = steve::miningProgressPerTick(state) * pGrid->World().maxHealthOf(cell);
	SteveServer_SetMiner(pPlayer, cell); // the miner's client plays the break sound itself
	const bool bBroken = pGrid->World().damageBlock(cell, flDamage, pPlayer->GetTeamNumber());
	SteveServer_SetMiner(NULL, cell);
	if (bBroken)
	{
		w.bMining = false;
		w.flMineDelayUntil = gpGlobals->curtime + 5 * STEVE_TICK_INTERVAL;
		// Mining a block gives its metal back (TNT excepted: it's the one block that can be set off for value).
		if (state.type() != steve::BlockType::Tnt)
			pPlayer->GiveAmmo(Steve_CostOf(state), TF_AMMO_METAL, true);
	}
}

static void SteveButton(CTFPlayer *pPlayer, bool bSecondary, bool bDown)
{
	SteveWeaponState_t &w = s_Weapon[pPlayer->entindex()];
	if (w.iSlot < 1)
		w.iSlot = 1;
	bool &bHeld = bSecondary ? w.bSecondary : w.bPrimary;
	if (bDown == bHeld)
		return;
	bHeld = bDown;
	// The third-person arm swings as the client's first-person one does (hud_steve.cpp): on every left click
	// (and on and on while it's held), and on a right click unless it draws a bow or an unloaded crossbow.
	const SteveHeld_t held = SteveHeldItem(pPlayer, w.iSlot);
	const bool bDrawn = held == STEVE_HELD_BOW || (held == STEVE_HELD_CROSSBOW && !w.bCrossbowLoaded);
	if (bDown && (!bSecondary || !bDrawn))
		pPlayer->SetSteveSwingStart(gpGlobals->curtime);
	if (!bSecondary)
		pPlayer->SetSteveMining(bDown);
	if (bSecondary)
	{
		if (bDown)
			SteveSecondaryDown(pPlayer, w);
		else
			SteveSecondaryUp(pPlayer, w);
	}
	else
	{
		if (bDown && SteveHeldItem(pPlayer, w.iSlot) == STEVE_HELD_SWORD)
			SteveSwordSwing(pPlayer, w);
		if (!bDown)
			w.bMining = false;
	}
}

// Steve's clicks are IN_ATTACK (left) and IN_ATTACK2 (right) in the usercmd, like every other class's, so they run
// in order with his movement at the tick the client pressed them, not whenever a console command arrives. Called
// from CTFPlayer::PostThink, which runs once per usercmd. Held repeats (the sword's swing, placing) run here too.
void SteveServer_RunCommand(CTFPlayer *pPlayer)
{
	if (!pPlayer->GetCurrentCommand() || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass(TF_CLASS_STEVE))
		return;
	SteveWeaponState_t &w = s_Weapon[pPlayer->entindex()];
	// The mace's fall distance counts from the highest he has been since he last stood on, or was held up by, something.
	// Per command, as his client keeps it, so the two agree on whether a swing smashes.
	SteveTrackFallPeak(pPlayer, w.flFallPeakZ);
	// Right click first: a left and right click in one command place before they swing, as the console commands did.
	// The losing team can't use items once the round is decided (same rule as CTFPlayer::CanAttack); reads as released buttons.
	const bool bLoser = TFGameRules() && TFGameRules()->State_Get() == GR_STATE_TEAM_WIN && TFGameRules()->GetWinningTeam() != pPlayer->GetTeamNumber();
	const bool bSecondary = !bLoser && (pPlayer->m_nButtons & IN_ATTACK2) != 0;
	const bool bPrimary = !bLoser && (pPlayer->m_nButtons & IN_ATTACK) != 0;
	if (bSecondary != w.bSecondary)
		SteveButton(pPlayer, true, bSecondary);
	if (bPrimary != w.bPrimary)
		SteveButton(pPlayer, false, bPrimary);

	const SteveHeld_t held = SteveHeldItem(pPlayer, w.iSlot);
	if (w.bPrimary && held == STEVE_HELD_SWORD && gpGlobals->curtime - w.flLastSwing >= 20.0f / SteveHeldMeleeTool(pPlayer, w).attackSpeed * STEVE_TICK_INTERVAL)
		SteveSwordSwing(pPlayer, w);
	if (w.bSecondary && (SteveHeldIsPlaced(held) || held == STEVE_HELD_FLINT) && gpGlobals->curtime >= (held == STEVE_HELD_FLINT ? w.flNextFlint : w.flNextPlace))
		StevePlaceSlot(pPlayer, w);

	// The bursts of his shots that land at the end of this command (his client applies them in its run of it, after its clicks).
	CUtlVector<SteveSelfEffect_t> &effects = s_SelfEffects[pPlayer->entindex()];
	for (int i = 0; i < effects.Count();)
	{
		if (effects[i].applyCmd > pPlayer->CurrentCommandNumber())
		{
			++i;
			continue;
		}
		if (SteveApplySelfEffect(pPlayer, effects[i]) && effects[i].kind == STEVE_EFFECT_PEARL)
		{
			// EnderPearlEntity.onHit: 5 half-hearts of fall damage; the teleport sound is his client's own.
			CBaseEntity *pWorld = GetContainingEntity(INDEXENT(0));
			CTakeDamageInfo info(pWorld, pWorld, steve::kPearlFallDamage * SteveTfScale() * steve_pearl_damage_scale.GetFloat(), DMG_FALL);
			pPlayer->TakeDamage(info);
			CPASAttenuationFilter filter(pPlayer, "Steve.entity.enderman.teleport");
			filter.UsePredictionRules();
			pPlayer->EmitSound(filter, pPlayer->entindex(), "Steve.entity.enderman.teleport");
		}
		effects.Remove(i);
	}
}

//-----------------------------------------------------------------------------
// Precache and reset state
//-----------------------------------------------------------------------------
class CSteveWeaponSystem : public CAutoGameSystemPerFrame, public CGameEventListener
{
public:
	CSteveWeaponSystem() : CAutoGameSystemPerFrame("CSteveWeaponSystem"), m_flNextTick(0.0f) { memset(m_bPrevAttack2, 0, sizeof(m_bPrevAttack2)); }
	virtual void LevelInitPreEntity() OVERRIDE
	{
		memset(s_Weapon, 0, sizeof(s_Weapon));
		for (int i = 0; i <= MAX_PLAYERS; ++i)
			s_SelfEffects[i].RemoveAll();
		m_flNextTick = 0.0f;
		CBaseEntity::PrecacheScriptSound("TFPlayer.ReCharged");
		ListenForGameEvent("teamplay_round_start");
	}
	virtual void LevelShutdownPostEntity() OVERRIDE
	{
		StopListeningForAllEvents();
	}
	// A round starting (its setup countdown, and every restart) hands everyone fresh cooldowns, as a respawn does: the next
	// tick starts them from now for a Steve who's alive, and he starts them when he respawns otherwise. The hotbar overlay follows.
	virtual void FireGameEvent(IGameEvent *event) OVERRIDE
	{
		if (!FStrEq(event->GetName(), "teamplay_round_start"))
			return;
		for (int i = 0; i <= MAX_PLAYERS; ++i)
		{
			s_Weapon[i].bWasDead = true;
		}
	}
	virtual void FrameUpdatePostEntityThink() OVERRIDE
	{
		// Every other class rides with its own right click, on the press (its weapon still fires too).
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			CTFPlayer *pPlayer = ToTFPlayer(UTIL_PlayerByIndex(i));
			const bool bDown = pPlayer && pPlayer->IsAlive() && !pPlayer->IsPlayerClass(TF_CLASS_STEVE) && (pPlayer->m_nButtons & IN_ATTACK2);
			if (bDown && !m_bPrevAttack2[i])
				SteveServer_RideRail(pPlayer);
			m_bPrevAttack2[i] = bDown;
			// Steve's crouch pose follows the duck button the frame it changes (c_steve_grid.cpp).
			if (pPlayer)
				pPlayer->SetSteveSneaking((pPlayer->m_nButtons & IN_DUCK) != 0);
		}
		if (gpGlobals->curtime < m_flNextTick)
			return;
		m_flNextTick = gpGlobals->curtime + STEVE_TICK_INTERVAL;
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			CTFPlayer *pPlayer = ToTFPlayer(UTIL_PlayerByIndex(i));
			if (!pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass(TF_CLASS_STEVE))
			{
				s_Weapon[i].bAmmoGiven = false;
				s_Weapon[i].bWasDead = true;
				s_Weapon[i].iEggPick = 0;
				s_Weapon[i].flHornApplyAt = 0.0f;
				if (pPlayer && !pPlayer->IsPlayerClass(TF_CLASS_STEVE))
					pPlayer->SetSteveHornMode(0); // his mobs are gone with the class
				s_SelfEffects[i].RemoveAll();	  // bursts of the shots of his last life
				// The client can't send "-steve_*" for a button released while Steve is dead, so don't
				// carry a held right or left click (or a half-drawn bow) into the next life.
				s_Weapon[i].bPrimary = s_Weapon[i].bSecondary = false;
				s_Weapon[i].bMining = false;
				if (pPlayer)
				{
					pPlayer->SetSteveMining(false);
					// The egg grid stays up while Steve waits to respawn, so keep its alive-mob counts current.
					for (int iMob = 0; iMob < (int)steve::MobType::Count; ++iMob)
					{
						pPlayer->SetSteveMobCount(iMob, SteveServer_CountMobs(pPlayer, iMob));
						pPlayer->SetSteveMobLowHealth(iMob, SteveServer_LowMobHealth(pPlayer, iMob));
						// The cooldowns wait for the respawn, so they show full until then.
						if (SteveMobPlayable(iMob))
							pPlayer->SetSteveCooldown(3 + iMob, gpGlobals->curtime + s_pEggCooldowns[iMob]->GetFloat(), s_pEggCooldowns[iMob]->GetFloat());
					}
				}
				s_Weapon[i].flDrawStart = 0.0f;
				s_Weapon[i].bCrossbowLoaded = false;
				continue;
			}
			SteveWeaponState_t &w = s_Weapon[i];
			if (w.bWasDead)
			{
				// Respawning starts every mob's cooldown (the time spent dead doesn't count down), with no "recharged" chime.
				w.bWasDead = false;
				for (int iMob = 0; iMob < (int)steve::MobType::Count; ++iMob)
				{
					w.flNextEgg[iMob] = SteveMobPlayable(iMob) ? gpGlobals->curtime + s_pEggCooldowns[iMob]->GetFloat() : 0.0f;
					w.bEggCooling[iMob] = false;
				}
			}
			if (pPlayer->GetGroundEntity() != NULL)
				w.flLastGrounded = gpGlobals->curtime;
			if (!w.bAmmoGiven)
			{
				w.bAmmoGiven = true;
				pPlayer->SetAmmoCount(pPlayer->GetMaxAmmo(TF_AMMO_PRIMARY), TF_AMMO_PRIMARY);
				pPlayer->SetAmmoCount(pPlayer->GetMaxAmmo(TF_AMMO_SECONDARY), TF_AMMO_SECONDARY);
				pPlayer->SetAmmoCount(pPlayer->GetMaxAmmo(STEVE_AMMO_PEARLS), STEVE_AMMO_PEARLS);
				pPlayer->SetAmmoCount(pPlayer->GetMaxAmmo(STEVE_AMMO_FIREBALLS), STEVE_AMMO_FIREBALLS);
			}
			if (w.iSlot < 1)
				w.iSlot = 1;
			SteveSyncActiveWeapon(pPlayer, w); // spawns and resupplies hand out fresh weapons
			// An egg coming off cooldown plays the jetpack's "gained a charge" sound (CTFRocketPack::OnResourceMeterFilled), to its owner only.
			for (int iMob = 0; iMob < (int)steve::MobType::Count; ++iMob)
			{
				if (w.bEggCooling[iMob] && gpGlobals->curtime >= w.flNextEgg[iMob])
				{
					w.bEggCooling[iMob] = false;
					CSingleUserRecipientFilter filter(pPlayer);
					CBaseEntity::EmitSound(filter, pPlayer->entindex(), "TFPlayer.ReCharged");
				}
			}
			if (w.flHornApplyAt > 0.0f && gpGlobals->curtime >= w.flHornApplyAt)
			{
				w.flHornApplyAt = 0.0f;
				pPlayer->SetSteveHornMode(w.iHornPending);
				if (w.iHornPending == 1)
					pPlayer->SetSteveHornTarget(w.vecHornPending);
			}
			pPlayer->SetSteveCooldown(STEVE_COOLDOWN_HORN, w.flNextHorn, steve_horn_cooldown.GetFloat());
			for (int iSlot = 0; iSlot < 3; ++iSlot)
			{
				float flEnd, flLength;
				SteveSlotCooldown(pPlayer, w, iSlot, flEnd, flLength);
				pPlayer->SetSteveCooldown(iSlot, flEnd, flLength);
			}
			// Every egg's cooldown, for the HUD's egg grid.
			for (int iMob = 0; iMob < (int)steve::MobType::Count; ++iMob)
				pPlayer->SetSteveCooldown(3 + iMob, w.flNextEgg[iMob], s_pEggCooldowns[iMob]->GetFloat());
			for (int iMob = 0; iMob < (int)steve::MobType::Count; ++iMob)
			{
				pPlayer->SetSteveMobCount(iMob, SteveServer_CountMobs(pPlayer, iMob));
				pPlayer->SetSteveMobLowHealth(iMob, SteveServer_LowMobHealth(pPlayer, iMob));
			}
			// Where the Spawn Egg Chicken's mob would go, if it can go there, for the client's see-through copy.
			Vector vecSite = vec3_origin;
			const int iPick = w.iEggPick - 1;
			const bool bSite = SteveMobPlayable(iPick) && SteveHeldItem(pPlayer, w.iSlot) == STEVE_HELD_EGG && SteveServer_SpawnSite(pPlayer, (steve::MobType)iPick, vecSite);
			pPlayer->SetSteveEggSite(bSite, vecSite);
			pPlayer->SetSteveCrossbowLoaded(w.bCrossbowLoaded);
			pPlayer->SetSteveDrawStart(w.flDrawStart);
			const SteveHeld_t held = SteveHeldItem(pPlayer, w.iSlot);
			if (w.bPrimary && held != STEVE_HELD_SWORD) // the sword's repeat runs per usercmd (SteveServer_RunCommand)
				SteveMineStep(pPlayer, w);
			// CrossbowItem.onUseTick: the string creaks back at 20% of the charge and clicks at 50%.
			if (held == STEVE_HELD_CROSSBOW && w.flDrawStart > 0.0f && !w.bCrossbowLoaded)
			{
				const float flCharge = (gpGlobals->curtime - w.flDrawStart) / STEVE_TICK_INTERVAL / steve::kCrossbowChargeTicks;
				if (flCharge < 0.2f)
					w.bLoadStartPlayed = w.bLoadMidPlayed = false;
				if (flCharge >= 0.2f && !w.bLoadStartPlayed)
				{
					w.bLoadStartPlayed = true;
					// His own client plays these as it predicts the charge (c_steve_grid.cpp).
					CPASAttenuationFilter filter(pPlayer, "Steve.item.crossbow.loading_start");
					if (pPlayer->IsPredictingWeapons())
						filter.RemoveRecipient(pPlayer);
					pPlayer->EmitSound(filter, pPlayer->entindex(), "Steve.item.crossbow.loading_start");
				}
				if (flCharge >= 0.5f && !w.bLoadMidPlayed)
				{
					w.bLoadMidPlayed = true;
					CPASAttenuationFilter filter(pPlayer, "Steve.item.crossbow.loading_middle");
					if (pPlayer->IsPredictingWeapons())
						filter.RemoveRecipient(pPlayer);
					pPlayer->EmitSound(filter, pPlayer->entindex(), "Steve.item.crossbow.loading_middle");
				}
			}
		}
	}

private:
	float m_flNextTick;
	bool m_bPrevAttack2[MAX_PLAYERS + 1];
};
static CSteveWeaponSystem s_SteveWeaponSystem;
