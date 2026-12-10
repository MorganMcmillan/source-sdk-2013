//========= Steve (TF2 Realms) ================================================
//
// CSteveGrid, shared half: network table, custom collision, bounds.
//
//=============================================================================
#include "cbase.h"
#include "steve_grid.h"
#include "physics_shared.h"
#include "vphysics_interface.h"
#include "collisionutils.h"
#include "tf_shareddefs.h"
#include "steve/steve_hull.h"
#include "steve_entities.h"
#include "steve_mob.h"
#include "in_buttons.h"
#ifdef CLIENT_DLL
#include "c_tf_player.h"
#else
#include "tf_player.h"
#endif

#include "tier0/valve_minmax_off.h"
#include "steve/world.h"
#include "tier0/valve_minmax_on.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

CSteveGrid *CSteveGrid::s_pGrid = NULL;

//-----------------------------------------------------------------------------
// Steve's hull (steve_hull.h)
//-----------------------------------------------------------------------------
bool Steve_PlayerHull(const CBaseEntity *pEnt, bool bDucked, Vector &mins, Vector &maxs)
{
	CTFPlayer *pPlayer = ToTFPlayer(const_cast<CBaseEntity *>(pEnt));
	if (!pPlayer || !pPlayer->IsPlayerClass(TF_CLASS_STEVE))
		return false;
	const float flHalfWidth = 0.3f * STEVE_BLOCK_HU; // 0.6 blocks wide
	mins.Init(-flHalfWidth, -flHalfWidth, 0.0f);
	maxs.Init(flHalfWidth, flHalfWidth, (bDucked ? 1.5f : 1.8f) * STEVE_BLOCK_HU);
	return true;
}

Vector Steve_HullMin(const CBaseEntity *pEnt, bool bDucked)
{
	Vector mins, maxs;
	if (Steve_PlayerHull(pEnt, bDucked, mins, maxs))
		return mins;
	return bDucked ? VEC_DUCK_HULL_MIN : VEC_HULL_MIN;
}

Vector Steve_HullMax(const CBaseEntity *pEnt, bool bDucked)
{
	Vector mins, maxs;
	if (Steve_PlayerHull(pEnt, bDucked, mins, maxs))
		return maxs;
	return bDucked ? VEC_DUCK_HULL_MAX : VEC_HULL_MAX;
}

Vector Steve_ForceSize(const CBaseEntity *pEnt)
{
	Vector mins, maxs;
	if (!Steve_PlayerHull(pEnt, false, mins, maxs))
		return pEnt->WorldAlignSize();
	return (pEnt->GetFlags() & FL_DUCKING) ? VEC_DUCK_HULL_MAX - VEC_DUCK_HULL_MIN : VEC_HULL_MAX - VEC_HULL_MIN;
}

Vector Steve_DuckView(const CBaseEntity *pEnt, const Vector &vecDefault)
{
	Vector mins, maxs;
	if (Steve_PlayerHull(pEnt, true, mins, maxs))
		return Vector(0, 0, 1.27f * STEVE_BLOCK_HU);
	return vecDefault;
}

// Metal costs (design doc prototype values; TBD). Replicated for the HUD's item counts.
// Replicated: the local rider's client runs its own cart with it (steve_entities.cpp).
ConVar steve_cart_speed("steve_cart_speed", "0.8333", FCVAR_REPLICATED | FCVAR_NOTIFY, "Speed rails push a minecart to, blocks/tick (0.8333 = 800 u/s; a rider goes 3/4 of that). Max 0.9.");
ConVar steve_crit_airtime("steve_crit_airtime", "0.2", FCVAR_REPLICATED | FCVAR_NOTIFY, "Seconds Steve must be in the air before a sword swing is a crit. -1 lets him crit on the ground too.");
ConVar steve_cost_wool("steve_cost_wool", "2", FCVAR_REPLICATED | FCVAR_NOTIFY, "Metal per wool block.");
ConVar steve_cost_rail("steve_cost_rail", "2", FCVAR_REPLICATED | FCVAR_NOTIFY, "Metal per rail.");
ConVar steve_cost_ladder("steve_cost_ladder", "2", FCVAR_REPLICATED | FCVAR_NOTIFY, "Metal per ladder.");
ConVar steve_cost_tnt("steve_cost_tnt", "40", FCVAR_REPLICATED | FCVAR_NOTIFY, "Metal per TNT.");
ConVar steve_cost_ice("steve_cost_ice", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "Metal per ice block.");
ConVar steve_cost_planks("steve_cost_planks", "4", FCVAR_REPLICATED | FCVAR_NOTIFY, "Metal per planks block (crimson for RED, warped for BLU).");
ConVar steve_cost_end_stone("steve_cost_end_stone", "20", FCVAR_REPLICATED | FCVAR_NOTIFY, "Metal per end stone block.");
ConVar steve_cost_obsidian("steve_cost_obsidian", "100", FCVAR_REPLICATED | FCVAR_NOTIFY, "Metal per obsidian block.");

// Replicated so the Crafter's client agrees whether a spot is off limits (no-build zones, respawn rooms and setup).
ConVar steve_ignore_nobuild("steve_ignore_nobuild", "0", FCVAR_REPLICATED | FCVAR_CHEAT, "Testing: allow building in no-build zones and respawn rooms.");

ConVar steve_pearl_damage_scale("steve_pearl_damage_scale", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "Scale on the fall damage an ender pearl teleport deals (Minecraft's 5 half-hearts, scaled like Steve's hearts).");

// The melee swing's reach and the mace's wind burst: his client works out his own swings and smashes (steve_shots.h).
ConVar steve_sword_reach("steve_sword_reach", "3", FCVAR_REPLICATED | FCVAR_NOTIFY, "Sword reach in blocks.");
ConVar steve_mace_wind_burst_level("steve_mace_wind_burst_level", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "The wind burst a mace smash sets off at Steve's feet, bouncing him up and pushing enemies away: level 1-3 (Minecraft's enchantment), 0 for none.");

// Where a spawn egg puts a mob. Replicated: the Crafter's client shows the mob there at once (steve_shots.h SteveMobSpawnSite).
ConVar steve_mob_max_hull_height("steve_mob_max_hull_height", "2.5", FCVAR_REPLICATED | FCVAR_NOTIFY, "Tallest a mob's movement hull gets, in blocks (the ghast is 4 tall, the wither 3.5). Its hitbox stays full size.");
ConVar steve_mob_max_hull("steve_mob_max_hull", "1.25", FCVAR_REPLICATED | FCVAR_NOTIFY, "Widest a mob's movement hull gets, in blocks, so big mobs (the ravager is 1.95 wide) fit through TF2's doors. Its hitbox stays full size.");
ConVar steve_mob_spawn_reach("steve_mob_spawn_reach", "5", FCVAR_REPLICATED | FCVAR_NOTIFY, "How far away (in blocks) Steve can place a mob with a spawn egg.");

// How many of each mob one Steve can have alive at once; another is refused (SteveServer_UseSpawnEgg). Replicated: his HUD shows
// a count at its cap in yellow and his menu won't pick it.
ConVar steve_mob_cap_zombie("steve_mob_cap_zombie", "10", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most zombies one Steve can have alive at once.");
ConVar steve_mob_cap_skeleton("steve_mob_cap_skeleton", "6", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most skeletons one Steve can have alive at once.");
ConVar steve_mob_cap_wither_skeleton("steve_mob_cap_wither_skeleton", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most wither skeletons one Steve can have alive at once.");
ConVar steve_mob_cap_creeper("steve_mob_cap_creeper", "4", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most creepers one Steve can have alive at once.");
ConVar steve_mob_cap_vindicator("steve_mob_cap_vindicator", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most vindicators one Steve can have alive at once.");
ConVar steve_mob_cap_ravager("steve_mob_cap_ravager", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most ravagers one Steve can have alive at once (not offered by the Spawn Egg Chicken).");
ConVar steve_mob_cap_ghast("steve_mob_cap_ghast", "2", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most ghasts one Steve can have alive at once.");
ConVar steve_mob_cap_wither("steve_mob_cap_wither", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most withers one Steve can have alive at once (not offered by the Spawn Egg Chicken).");
ConVar steve_mob_cap_enderman("steve_mob_cap_enderman", "2", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most endermen one Steve can have alive at once.");
ConVar steve_mob_cap_magma_cube("steve_mob_cap_magma_cube", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most magma cubes one Steve can have alive at once (the pieces one splits into don't count).");
ConVar steve_mob_cap_piglin_brute("steve_mob_cap_piglin_brute", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "Most piglin brutes one Steve can have alive at once.");
ConVar *const g_pSteveMobCaps[] = {
	// steve::MobType order
	&steve_mob_cap_zombie,
	&steve_mob_cap_skeleton,
	&steve_mob_cap_wither_skeleton,
	&steve_mob_cap_creeper,
	&steve_mob_cap_vindicator,
	&steve_mob_cap_ravager,
	&steve_mob_cap_ghast,
	&steve_mob_cap_wither,
	&steve_mob_cap_enderman,
	&steve_mob_cap_magma_cube,
	&steve_mob_cap_piglin_brute,
};
COMPILE_TIME_ASSERT(ARRAYSIZE(g_pSteveMobCaps) == (int)steve::MobType::Count);

// What a shot's blast does to Steve himself. Replicated: the shooter's client works out the push as the server will
// (steve_shots.h SteveShotBurst), so he's moved the moment his shot lands.
ConVar steve_wind_speed("steve_wind_speed", "500", FCVAR_REPLICATED | FCVAR_NOTIFY, "Hammer units per second of push for each block per tick of Minecraft knockback (wind charges, the mace's wind burst and smash). Minecraft's own is 960; TF2's gravity is weaker.");
ConVar steve_wind_charge_knockback_scale("steve_wind_charge_knockback_scale", "1", FCVAR_REPLICATED | FCVAR_NOTIFY, "Scale on the push a wind charge's burst gives Steve and his enemies.");
ConVar steve_fireball_damage_scale("steve_fireball_damage_scale", "2", FCVAR_REPLICATED | FCVAR_NOTIFY, "Scale on the ghast fireball's blast damage (Minecraft's 6 half-hearts, scaled like Steve's hearts).");
// A Soldier rocket's TF_ROCKET_RADIUS.
ConVar steve_fireball_radius("steve_fireball_radius", "146", FCVAR_REPLICATED | FCVAR_NOTIFY, "Ghast fireball blast radius in Hammer units (a Soldier rocket's).");

IMPLEMENT_NETWORKCLASS_ALIASED(SteveGrid, DT_SteveGrid)

BEGIN_NETWORK_TABLE(CSteveGrid, DT_SteveGrid)
END_NETWORK_TABLE()

LINK_ENTITY_TO_CLASS(steve_grid, CSteveGrid);

const char *SteveMaterialName(steve::Texture texture, steve::DyeColor color)
{
	static const char *s_Wool[16] = {
		"steve/blocks/white_wool",
		"steve/blocks/orange_wool",
		"steve/blocks/magenta_wool",
		"steve/blocks/light_blue_wool",
		"steve/blocks/yellow_wool",
		"steve/blocks/lime_wool",
		"steve/blocks/pink_wool",
		"steve/blocks/gray_wool",
		"steve/blocks/light_gray_wool",
		"steve/blocks/cyan_wool",
		"steve/blocks/purple_wool",
		"steve/blocks/blue_wool",
		"steve/blocks/brown_wool",
		"steve/blocks/green_wool",
		"steve/blocks/red_wool",
		"steve/blocks/black_wool",
	};
	switch (texture)
	{
	case steve::Texture::Wool:
		return s_Wool[(int)color & 15];
	case steve::Texture::TntSide:
		return color == steve::DyeColor::Blue ? "steve/blocks/tnt_side_blu" : "steve/blocks/tnt_side";
	case steve::Texture::TntTop:
		return color == steve::DyeColor::Blue ? "steve/blocks/tnt_top_blu" : "steve/blocks/tnt_top";
	case steve::Texture::TntBottom:
		return color == steve::DyeColor::Blue ? "steve/blocks/tnt_bottom_blu" : "steve/blocks/tnt_bottom";
	case steve::Texture::Rail:
		return "steve/blocks/rail";
	case steve::Texture::RailCorner:
		return "steve/blocks/rail_corner";
	case steve::Texture::Ladder:
		return "steve/blocks/ladder";
	case steve::Texture::Ice:
		return "steve/blocks/ice";
	case steve::Texture::CrimsonPlanks:
		return "steve/blocks/crimson_planks";
	case steve::Texture::WarpedPlanks:
		return "steve/blocks/warped_planks";
	case steve::Texture::EndStone:
		return "steve/blocks/end_stone";
	case steve::Texture::Obsidian:
		return "steve/blocks/obsidian";
	// Flint and steel fire is drawn in its team's colour (tools/extract_minecraft_assets.py).
	case steve::Texture::Fire0:
		return color == steve::DyeColor::Blue ? "steve/blocks/fire_0_blu" : color == steve::DyeColor::Red ? "steve/blocks/fire_0_red"
																										  : "steve/blocks/fire_0";
	case steve::Texture::Fire1:
		return color == steve::DyeColor::Blue ? "steve/blocks/fire_1_blu" : color == steve::DyeColor::Red ? "steve/blocks/fire_1_red"
																										  : "steve/blocks/fire_1";
	case steve::Texture::Minecart:
		return "steve/blocks/minecart";
	case steve::Texture::Steve:
		return "steve/blocks/steve";
	case steve::Texture::Arrow:
		return "steve/blocks/arrow";
	case steve::Texture::ItemSword:
		return "steve/items/sword";
	case steve::Texture::ItemBow:
		return "steve/items/bow";
	case steve::Texture::ItemBowPulling0:
		return "steve/items/bow_pulling_0";
	case steve::Texture::ItemBowPulling1:
		return "steve/items/bow_pulling_1";
	case steve::Texture::ItemBowPulling2:
		return "steve/items/bow_pulling_2";
	case steve::Texture::ItemCrossbow:
		return "steve/items/crossbow";
	case steve::Texture::ItemCrossbowPulling0:
		return "steve/items/crossbow_pulling_0";
	case steve::Texture::ItemCrossbowPulling1:
		return "steve/items/crossbow_pulling_1";
	case steve::Texture::ItemCrossbowPulling2:
		return "steve/items/crossbow_pulling_2";
	case steve::Texture::ItemCrossbowArrow:
		return "steve/items/crossbow_arrow";
	case steve::Texture::ItemMinecart:
		return "steve/items/minecart";
	case steve::Texture::ItemFlintAndSteel:
		return "steve/items/flint_and_steel";
	case steve::Texture::ItemEnderPearl:
		return "steve/items/ender_pearl";
	case steve::Texture::ItemFireChargeRed:
		return "steve/items/fire_charge_red";
	case steve::Texture::ItemFireChargeBlu:
		return "steve/items/fire_charge_blu";
	// Mobs: each team's recolour (tools/recolor_team_assets.py).
	case steve::Texture::Zombie:
		return color == steve::DyeColor::Blue ? "steve/mobs/zombie_blu" : "steve/mobs/zombie_red";
	case steve::Texture::ItemZombieSpawnEgg:
		return "steve/items/zombie_spawn_egg";
	case steve::Texture::Ravager:
		return color == steve::DyeColor::Blue ? "steve/mobs/ravager_blu" : "steve/mobs/ravager_red";
	case steve::Texture::ItemRavagerSpawnEgg:
		return "steve/items/ravager_spawn_egg";
	case steve::Texture::Skeleton:
		return color == steve::DyeColor::Blue ? "steve/mobs/skeleton_blu" : "steve/mobs/skeleton_red";
	case steve::Texture::WitherSkeleton:
		return color == steve::DyeColor::Blue ? "steve/mobs/wither_skeleton_blu" : "steve/mobs/wither_skeleton_red";
	case steve::Texture::Creeper:
		return color == steve::DyeColor::Blue ? "steve/mobs/creeper_blu" : "steve/mobs/creeper_red";
	case steve::Texture::Vindicator:
		return color == steve::DyeColor::Blue ? "steve/mobs/vindicator_blu" : "steve/mobs/vindicator_red";
	case steve::Texture::Enderman:
		return color == steve::DyeColor::Blue ? "steve/mobs/enderman_blu" : "steve/mobs/enderman_red";
	case steve::Texture::MagmaCube:
		return color == steve::DyeColor::Blue ? "steve/mobs/magma_cube_blu" : "steve/mobs/magma_cube_red";
	case steve::Texture::PiglinBrute:
		return color == steve::DyeColor::Blue ? "steve/mobs/piglin_brute_blu" : "steve/mobs/piglin_brute_red";
	case steve::Texture::ItemEndermanSpawnEgg:
		return "steve/items/enderman_spawn_egg";
	case steve::Texture::ItemMagmaCubeSpawnEgg:
		return "steve/items/magma_cube_spawn_egg";
	case steve::Texture::ItemPiglinBruteSpawnEgg:
		return "steve/items/piglin_brute_spawn_egg";
	case steve::Texture::ItemGoldenAxe:
		return "steve/items/golden_axe";
	case steve::Texture::ItemSkeletonSpawnEgg:
		return "steve/items/skeleton_spawn_egg";
	case steve::Texture::ItemWitherSkeletonSpawnEgg:
		return "steve/items/wither_skeleton_spawn_egg";
	case steve::Texture::ItemCreeperSpawnEgg:
		return "steve/items/creeper_spawn_egg";
	case steve::Texture::ItemVindicatorSpawnEgg:
		return "steve/items/vindicator_spawn_egg";
	case steve::Texture::ItemStoneSword:
		return "steve/items/stone_sword";
	case steve::Texture::ItemIronAxe:
		return "steve/items/iron_axe";
	case steve::Texture::ItemDiamondAxe:
		return "steve/items/diamond_axe";
	case steve::Texture::ItemDiamondPickaxe:
		return "steve/items/diamond_pickaxe";
	case steve::Texture::ItemNetheriteHoe:
		return "steve/items/netherite_hoe";
	case steve::Texture::ItemMace:
		return "steve/items/mace";
	case steve::Texture::ItemWindCharge:
		return "steve/items/wind_charge";
	case steve::Texture::Ghast:
		return color == steve::DyeColor::Blue ? "steve/mobs/ghast_blu" : "steve/mobs/ghast_red";
	case steve::Texture::GhastShooting:
		return color == steve::DyeColor::Blue ? "steve/mobs/ghast_shooting_blu" : "steve/mobs/ghast_shooting_red";
	case steve::Texture::Wither:
		return color == steve::DyeColor::Blue ? "steve/mobs/wither_blu" : "steve/mobs/wither_red";
	case steve::Texture::WitherInvulnerable:
		return color == steve::DyeColor::Blue ? "steve/mobs/wither_invulnerable_blu" : "steve/mobs/wither_invulnerable_red";
	case steve::Texture::WindCharge:
		return "steve/projectiles/wind_charge";
	case steve::Texture::WitherArmor:
		return color == steve::DyeColor::Blue ? "steve/mobs/wither_armor_blu" : "steve/mobs/wither_armor_red";
	case steve::Texture::ItemGhastSpawnEgg:
		return "steve/items/ghast_spawn_egg";
	case steve::Texture::ItemWitherSummon:
		return "steve/items/wither_summon";
	case steve::Texture::Chicken:
		return color == steve::DyeColor::Blue ? "steve/mobs/chicken_blu" : "steve/mobs/chicken_red";
	case steve::Texture::ItemGoatHorn:
		return "steve/items/goat_horn";
	// Leather armour on players with their own skin: the base is dyed per team by the importer, the overlay is not.
	case steve::Texture::ArmorLeather1:
		return color == steve::DyeColor::Blue ? "steve/armor/leather_1_blu" : "steve/armor/leather_1_red";
	case steve::Texture::ArmorLeather1Overlay:
		return "steve/armor/leather_1_overlay";
	case steve::Texture::ArmorLeather2:
		return color == steve::DyeColor::Blue ? "steve/armor/leather_2_blu" : "steve/armor/leather_2_red";
	case steve::Texture::ArmorLeather2Overlay:
		return "steve/armor/leather_2_overlay";
	case steve::Texture::CriticalHit:
		return "steve/items/critical_hit";
	default:
		break;
	}
	if (texture >= steve::Texture::Gust0 && texture <= steve::Texture::Gust11)
	{
		static char s_Gust[12][40];
		char *psz = s_Gust[(int)texture - (int)steve::Texture::Gust0];
		V_snprintf(psz, 40, "steve/items/gust_%d", (int)texture - (int)steve::Texture::Gust0);
		return psz;
	}
	if (texture >= steve::Texture::Explosion0 && texture <= steve::Texture::Explosion15)
	{
		static char s_Explosion[16][40];
		char *psz = s_Explosion[(int)texture - (int)steve::Texture::Explosion0];
		V_snprintf(psz, 40, "steve/items/explosion_%d", (int)texture - (int)steve::Texture::Explosion0);
		return psz;
	}
	return "debug/debugempty";
}

steve::DyeColor SteveTeamColor(int iTeam)
{
	if (iTeam == TF_TEAM_RED)
		return steve::DyeColor::Red;
	if (iTeam == TF_TEAM_BLUE)
		return steve::DyeColor::Blue;
	return steve::DyeColor::White;
}

#ifdef CLIENT_DLL
// The client's world runs the local rider's minecart, which collides with Steve's blocks alone
// (Minecart::moveMinecartOnRail passes includeWorld = false), and flies the projectiles (c_steve_grid.cpp
// SteveProjOrigin), which stop at map brushes too (worldClip, as the server's). It needs no players: a hit on one is
// the server's, and removes the projectile.
extern bool SteveClientMobClip(const Vector &start, const Vector &delta, int ignoreIndex, float &flBest, int &iHit); // c_steve_mob.cpp

class CSteveClientHooks : public steve::WorldHooks
{
public:
	// The map's floors, walls and brushes, as the server's, for what the client works out ahead (a flint and steel fire
	// that can survive on a surface, steve_grid.cpp SteveClientLightFire).
	virtual bool worldSupportsFloor(const steve::BlockPos &cell) const OVERRIDE { return Steve_WorldSupportsFloor(cell); }
	virtual bool worldSupportsWall(const steve::BlockPos &wallCell, steve::Direction face) const OVERRIDE { return Steve_WorldSupportsWall(wallCell, face); }
	virtual bool cellInsideWorldGeometry(const steve::BlockPos &cell) const OVERRIDE
	{
		const Vector c = SteveCellCenter(cell);
		const float e = STEVE_BLOCK_HU * 0.5f - 0.5f;
		CTraceFilterWorldAndPropsOnly filter;
		trace_t tr;
		UTIL_TraceHull(c, c, Vector(-e, -e, -e), Vector(e, e, e), MASK_PLAYERSOLID_BRUSHONLY, &filter, &tr);
		return tr.startsolid;
	}
	virtual double worldCollide(steve::Axis, const steve::AABB &, double distance) const OVERRIDE { return distance; }
	virtual steve::Vec3d worldPushOut(const steve::AABB &, double) const OVERRIDE { return steve::Vec3d(); }
	virtual steve::Optional<steve::WorldTraceHit> worldClip(const steve::Vec3d &from, const steve::Vec3d &to) const OVERRIDE
	{
		CTraceFilterWorldAndPropsOnly filter;
		trace_t tr;
		const Vector start = SteveToSource(from), end = SteveToSource(to);
		UTIL_TraceLine(start, end, MASK_SOLID_BRUSHONLY, &filter, &tr);
		// As the server's: a ray that starts on a surface and leaves it doesn't hit it.
		if (tr.startsolid && (tr.allsolid || tr.fractionleftsolid * (end - start).Length() > 0.5f))
			return steve::WorldTraceHit{from, steve::Direction::Up};
		if (tr.fraction >= 1.0f)
			return steve::none;
		return steve::WorldTraceHit{SourceToSteve(tr.endpos), SourceNormalToSteve(tr.plane.normal)};
	}
	// Players and mobs as this client sees them, by their boxes: a projectile this client flies stops where the server's
	// will, as far as it can tell (the server's playerClip is the authority).
	virtual steve::Optional<steve::PlayerTraceHit> playerClip(const steve::Vec3d &from, const steve::Vec3d &to, int ignorePlayerId) const OVERRIDE
	{
		const Vector start = SteveToSource(from), delta = SteveToSource(to) - start;
		float best = 1.0f;
		steve::Optional<steve::PlayerTraceHit> hit;
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			C_BasePlayer *pPlayer = UTIL_PlayerByIndex(i);
			if (!pPlayer || !pPlayer->IsAlive() || pPlayer->IsDormant() || i == ignorePlayerId)
				continue;
			CBaseTrace tr;
			if (IntersectRayWithBox(start, delta, pPlayer->GetAbsOrigin() + pPlayer->WorldAlignMins(), pPlayer->GetAbsOrigin() + pPlayer->WorldAlignMaxs(), 0.0f, &tr) && tr.fraction < best)
			{
				best = tr.fraction;
				hit = steve::PlayerTraceHit{i, SourceToSteve(start + delta * tr.fraction)};
			}
		}
		int iMob = 0;
		if (SteveClientMobClip(start, delta, ignorePlayerId, best, iMob))
			hit = steve::PlayerTraceHit{iMob, SourceToSteve(start + delta * best)};
		return hit;
	}
	virtual void onExplosion(const steve::SteveWorld &, const steve::Explosion &) OVERRIDE {}
};
static CSteveClientHooks s_ClientHooks;
#endif

CSteveGrid::CSteveGrid()
{
#ifdef GAME_DLL
	m_pWorld = NULL;
	m_pHooks = NULL;
	m_flTickAccumulator = 0.0f;
	m_flLastThink = 0.0f;
#else
	m_bFireDirty = false;
	m_pClientWorld = new steve::SteveWorld(s_ClientHooks);
#endif
	s_pGrid = this;
}

CSteveGrid::~CSteveGrid()
{
	m_Collides.Purge();
#ifdef CLIENT_DLL
	delete m_pClientWorld;
#endif
	if (s_pGrid == this)
		s_pGrid = NULL;
}

#ifdef CLIENT_DLL
steve::BlockGrid &CSteveGrid::Grid()
{
	return m_pClientWorld->grid();
}
#endif

void CSteveGrid::Spawn()
{
#ifdef GAME_DLL
	InitServerWorld();
#endif
	BaseClass::Spawn();
	SetMoveType(MOVETYPE_NONE);
	SetSolid(SOLID_CUSTOM);
	AddSolidFlags(FSOLID_CUSTOMRAYTEST | FSOLID_CUSTOMBOXTEST);
	CollisionProp()->SetSurroundingBoundsType(USE_GAME_CODE);
	SetAbsOrigin(vec3_origin);
	SetAbsAngles(vec3_angle);
	RecomputeBounds();
}

void CSteveGrid::RebuildSections(const steve::BlockPos *pSections, int nCount)
{
	for (int s = 0; s < nCount; ++s)
	{
		const steve::BlockPos &pos = pSections[s];

		// Drop the old collide for this section.
		for (int i = m_Collides.Count() - 1; i >= 0; --i)
		{
			if (m_Collides[i].pos == pos)
				m_Collides.FastRemove(i);
		}

		std::vector<steve::AABB> boxes = steve::buildSectionCollision(Grid(), pos);
		const int nSolid = (int)boxes.size();
		if (const steve::ChunkSection *pSection = Grid().section(pos))
			for (int y = 0; y < 16; ++y)
				for (int z = 0; z < 16; ++z)
					for (int x = 0; x < 16; ++x)
					{
						const steve::BlockState state = pSection->getBlockState(x, y, z);
						if (state.isRail())
							boxes.push_back(state.outlineShape().box->move({pos.x * 16 + x, pos.y * 16 + y, pos.z * 16 + z}));
					}
		const int nShot = (int)boxes.size();
		std::vector<Vector> ladderNormal;
		if (const steve::ChunkSection *pSection = Grid().section(pos))
			for (int y = 0; y < 16; ++y)
				for (int z = 0; z < 16; ++z)
					for (int x = 0; x < 16; ++x)
					{
						const steve::BlockState state = pSection->getBlockState(x, y, z);
						if (!state.isLadder())
							continue;
						// A player climbs from anywhere in a ladder's cell, as in Minecraft (LivingEntity.isOnLadder),
						// so the probe sees the whole cell, not the thin slab.
						const steve::BlockPos cell{pos.x * 16 + x, pos.y * 16 + y, pos.z * 16 + z};
						boxes.push_back(steve::AABB{0, 0, 0, 1, 1, 1}.move(cell));
						const steve::Direction f = state.facing();
						ladderNormal.push_back(Vector((float)steve::stepX(f), -(float)steve::stepZ(f), 0));
					}
		if (boxes.empty())
			continue;

		SectionCollide_t sc;
		sc.pos = pos;
		sc.nSolid = nSolid;
		sc.nShot = nShot;
		sc.ladderNormal = ladderNormal;
		sc.mins.Init(FLT_MAX, FLT_MAX, FLT_MAX);
		sc.maxs.Init(-FLT_MAX, -FLT_MAX, -FLT_MAX);
		for (size_t b = 0; b < boxes.size(); ++b)
		{
			Vector mins, maxs;
			SteveBoxToSource(boxes[b], mins, maxs);
			sc.boxMins.push_back(mins);
			sc.boxMaxs.push_back(maxs);
			sc.mins = sc.mins.Min(mins);
			sc.maxs = sc.maxs.Max(maxs);
		}
		m_Collides.AddToTail(sc);
	}
	RecomputeBounds();
}

void CSteveGrid::RecomputeBounds()
{
	Vector mins(FLT_MAX, FLT_MAX, FLT_MAX), maxs(-FLT_MAX, -FLT_MAX, -FLT_MAX);
	for (int i = 0; i < m_Collides.Count(); ++i)
	{
		mins = mins.Min(m_Collides[i].mins);
		maxs = maxs.Max(m_Collides[i].maxs);
	}
	if (!m_Collides.Count())
	{
		mins.Init(-1, -1, -1);
		maxs.Init(1, 1, 1);
	}
	SetCollisionBounds(mins, maxs);
	// The partition entry was made at spawn with tiny bounds; refresh it so engine traces find the entity.
	CollisionProp()->MarkSurroundingBoundsDirty();
	CollisionProp()->MarkPartitionHandleDirty();
}

void CSteveGrid::ComputeWorldSpaceSurroundingBox(Vector *pWorldMins, Vector *pWorldMaxs)
{
	// The collision bounds are already in world space (the entity sits at the origin, unrotated).
	*pWorldMins = CollisionProp()->OBBMins() + GetAbsOrigin();
	*pWorldMaxs = CollisionProp()->OBBMaxs() + GetAbsOrigin();
}

// Steve's blocks are all axis-aligned boxes, so a swept box (or ray) against them is the classic
// slab test on each block expanded by the swept box's half-size. This replaces vphysics' TraceBox,
// whose tolerance reports a box resting against a block as "started inside" and makes the engine's
// stuck-resolution shove the player around.
static const float kStevePlaneEpsilon = 0.03125f; // Source's DIST_EPSILON

bool CSteveGrid::TestCollision(const Ray_t &ray, unsigned int fContentsMask, trace_t &tr)
{
	if (!(fContentsMask & CONTENTS_SOLID))
		return false;

	const Vector vecCenter = ray.m_Start; // the swept box's centre
	const Vector vecDelta = ray.m_Delta;
	const Vector vecExt = ray.m_Extents;
	const Vector vecStartPos = ray.m_Start + ray.m_StartOffset; // where the caller's trace starts

	// The swept box, to skip sections it can't touch.
	const Vector sweepMins = vecCenter.Min(vecCenter + vecDelta) - vecExt;
	const Vector sweepMaxs = vecCenter.Max(vecCenter + vecDelta) + vecExt;

	// Rails have no collision for movement, but bullets (MASK_SHOT has CONTENTS_HITBOX) hit them.
	const bool bShot = ray.m_IsRay && (fContentsMask & CONTENTS_HITBOX);

	bool bStartSolid = false;
	float flBest = 2.0f;
	int iBestAxis = 0;
	float flBestSign = 1.0f, flBestFace = 0.0f;

	for (int i = 0; i < m_Collides.Count() && !bStartSolid; ++i)
	{
		const SectionCollide_t &sc = m_Collides[i];
		if (!IsBoxIntersectingBox(sweepMins, sweepMaxs, sc.mins, sc.maxs))
			continue;
		for (int b = 0; b < (int)sc.boxMins.size(); ++b)
		{
			if (b >= sc.nShot || (b >= sc.nSolid && !bShot))
				break;
			const Vector bmin = sc.boxMins[b] - vecExt, bmax = sc.boxMaxs[b] + vecExt;
			if (!IsBoxIntersectingBox(sweepMins, sweepMaxs, bmin, bmax))
				continue;

			float tEnter = -FLT_MAX, tExit = FLT_MAX;
			int enterAxis = 0;
			float enterSign = 1.0f, enterFace = 0.0f;
			bool bMiss = false;
			for (int k = 0; k < 3 && !bMiss; ++k)
			{
				const float c = vecCenter[k], d = vecDelta[k];
				if (fabsf(d) < 1e-6f)
				{
					// Not moving on this axis: must already be within the slab (a hair of slack, like a touching face).
					if (c < bmin[k] - kStevePlaneEpsilon * 0.0f || c > bmax[k])
						bMiss = true;
					continue;
				}
				float t1 = (bmin[k] - c) / d, t2 = (bmax[k] - c) / d;
				float sign = -1.0f, face = sc.boxMins[b][k]; // entering through the min face: normal points -axis
				if (t1 > t2)
				{
					const float tmp = t1;
					t1 = t2;
					t2 = tmp;
					sign = 1.0f;
					face = sc.boxMaxs[b][k];
				}
				if (t1 > tEnter)
				{
					tEnter = t1;
					enterAxis = k;
					enterSign = sign;
					enterFace = face;
				}
				if (t2 < tExit)
					tExit = t2;
				if (tEnter > tExit)
					bMiss = true;
			}
			if (bMiss || tExit <= 0.0f || tEnter >= 1.0f)
				continue;

			if (tEnter < 0.0f)
			{
				// The centre starts inside the expanded box: either genuinely overlapping, or touching a face.
				// Depth = distance to the nearest face; deeper than the epsilon is "stuck", otherwise the
				// player is resting on the surface and only collides if moving into it.
				float flDepth = FLT_MAX;
				int depthAxis = 0;
				float depthSign = 1.0f;
				for (int k = 0; k < 3; ++k)
				{
					const float lo = vecCenter[k] - bmin[k], hi = bmax[k] - vecCenter[k];
					if (lo < flDepth)
					{
						flDepth = lo;
						depthAxis = k;
						depthSign = -1.0f;
					}
					if (hi < flDepth)
					{
						flDepth = hi;
						depthAxis = k;
						depthSign = 1.0f;
					}
				}
				if (flDepth > kStevePlaneEpsilon)
				{
					bStartSolid = true;
					break;
				}
				if (vecDelta[depthAxis] * depthSign < 0.0f && flBest > 0.0f)
				{
					flBest = 0.0f;
					iBestAxis = depthAxis;
					flBestSign = depthSign;
					flBestFace = depthSign < 0.0f ? sc.boxMins[b][depthAxis] : sc.boxMaxs[b][depthAxis];
				}
				continue;
			}
			if (tEnter < flBest)
			{
				flBest = tEnter;
				iBestAxis = enterAxis;
				flBestSign = enterSign;
				flBestFace = enterFace;
			}
		}
	}

	// The climbing probe (CTFGameMovement::LadderMask) also sees ladder cells; one it touches before any
	// solid answers with CONTENTS_LADDER and the way the ladder faces, whichever side it was approached from.
	float flLadder = 2.0f;
	Vector vecLadderNormal = vec3_origin;
	if ((fContentsMask & CONTENTS_LADDER) && !bStartSolid)
	{
		for (int i = 0; i < m_Collides.Count(); ++i)
		{
			const SectionCollide_t &sc = m_Collides[i];
			if (sc.nShot >= (int)sc.boxMins.size() || !IsBoxIntersectingBox(sweepMins, sweepMaxs, sc.mins, sc.maxs))
				continue;
			for (int b = sc.nShot; b < (int)sc.boxMins.size(); ++b)
			{
				const Vector bmin = sc.boxMins[b] - vecExt, bmax = sc.boxMaxs[b] + vecExt;
				float tEnter = 0.0f, tExit = 1.0f;
				for (int k = 0; k < 3 && tEnter <= tExit; ++k)
				{
					const float c = vecCenter[k], d = vecDelta[k];
					if (fabsf(d) < 1e-6f)
					{
						if (c < bmin[k] || c > bmax[k])
							tEnter = 2.0f;
						continue;
					}
					float t1 = (bmin[k] - c) / d, t2 = (bmax[k] - c) / d;
					if (t1 > t2)
					{
						const float tmp = t1;
						t1 = t2;
						t2 = tmp;
					}
					tEnter = MAX(tEnter, t1);
					tExit = MIN(tExit, t2);
				}
				if (tEnter <= tExit && tEnter < flLadder)
				{
					flLadder = tEnter;
					vecLadderNormal = sc.ladderNormal[b - sc.nShot];
				}
			}
		}
	}
	if (flLadder < 1.0f && flLadder <= flBest)
	{
		tr.startsolid = tr.allsolid = false;
		tr.startpos = vecStartPos;
		tr.fraction = flLadder;
		tr.endpos = vecStartPos + vecDelta * flLadder;
		tr.plane.normal = vecLadderNormal;
		tr.plane.type = 3;
		tr.plane.signbits = 0;
		tr.plane.dist = 0.0f;
		tr.fractionleftsolid = 0.0f;
		tr.contents = CONTENTS_LADDER;
		tr.m_pEnt = this;
		tr.hitgroup = 0;
		tr.physicsbone = 0;
		tr.surface.name = "**studio**";
		tr.surface.flags = 0;
		tr.surface.surfaceProps = 0;
		return true;
	}

	if (!bStartSolid && flBest >= 1.0f)
		return false;

	tr.startsolid = tr.allsolid = bStartSolid;
	tr.startpos = vecStartPos;
	tr.plane.normal = vec3_origin;
	tr.plane.type = 3;
	tr.plane.signbits = 0;
	tr.plane.dist = 0.0f;
	tr.fractionleftsolid = 0.0f;
	if (bStartSolid)
	{
		tr.fraction = 0.0f;
		tr.endpos = vecStartPos;
	}
	else
	{
		tr.plane.normal[iBestAxis] = flBestSign;
		tr.plane.type = (byte)iBestAxis;
		tr.plane.dist = flBestSign * flBestFace;
		// Stop a hair short of the surface (Source's DIST_EPSILON) so the box never ends up touching.
		float flFraction = flBest;
		const float flApproach = fabsf(vecDelta[iBestAxis]);
		if (flApproach > 0.001f)
			flFraction = MAX(0.0f, flFraction - kStevePlaneEpsilon / flApproach);
		tr.fraction = flFraction;
		tr.endpos = vecStartPos + vecDelta * flFraction;
	}
	tr.contents = CONTENTS_SOLID;
	tr.m_pEnt = this;
	tr.hitgroup = 0;
	tr.physicsbone = 0;
	tr.surface.name = "**studio**";
	tr.surface.flags = 0;
	tr.surface.surfaceProps = 0;
	// Standing on ice: the engine's "ice" surface has a low friction, which the ground movement
	// (CGameMovement::CategorizeGroundSurface) turns into sliding. Like Minecraft, only the block under
	// the middle of the player counts (a top face is found by its up-pointing normal).
	if (!bStartSolid && iBestAxis == 2 && flBestSign > 0.0f && physprops)
	{
		static int s_iIceSurface = -2;
		if (s_iIceSurface == -2)
			s_iIceSurface = physprops->GetSurfaceIndex("ice");
		const steve::BlockPos below = steve::BlockPos::containing(SourceToSteve(Vector(tr.endpos.x, tr.endpos.y, flBestFace - 1.0f)));
		if (s_iIceSurface >= 0 && Grid().getBlockState(below).is(steve::BlockType::Ice))
			tr.surface.surfaceProps = s_iIceSurface;
	}
	return true;
}

steve::BlockHitResult CSteveGrid::TraceBlocks(const Vector &vecStart, const Vector &vecEnd) const
{
	return steve::clip(Grid(), SourceToSteve(vecStart), SourceToSteve(vecEnd));
}

void CSteveGrid::DebugCollision(const Vector &vecStart, const Vector &vecDir)
{
#ifdef GAME_DLL
	const char *pszSide = "server";
#else
	const char *pszSide = "client";
#endif
	const Vector &obbMins = CollisionProp()->OBBMins(), &obbMaxs = CollisionProp()->OBBMaxs();
	Msg("steve %s: %d section collides, solid type %d flags %d, bounds %.0f %.0f %.0f to %.0f %.0f %.0f\n", pszSide,
		m_Collides.Count(), (int)GetSolid(), (int)GetSolidFlags(), obbMins.x, obbMins.y, obbMins.z, obbMaxs.x, obbMaxs.y, obbMaxs.z);

	Vector wsMins, wsMaxs;
	CollisionProp()->WorldSpaceSurroundingBounds(&wsMins, &wsMaxs);
	Msg("steve %s: partition handle valid=%d, world bounds %.0f %.0f %.0f to %.0f %.0f %.0f\n", pszSide,
		(int)(CollisionProp()->GetPartitionHandle() != PARTITION_INVALID_HANDLE), wsMins.x, wsMins.y, wsMins.z, wsMaxs.x, wsMaxs.y, wsMaxs.z);
	const Vector hullMins(-24, -24, 0), hullMaxs(24, 24, 82);
	const Vector vecEnd = vecStart + vecDir * 480.0f;

	Ray_t ray;
	ray.Init(vecStart, vecEnd, hullMins, hullMaxs);
	trace_t direct;
	direct.fraction = 1.0f;
	const bool bDirect = TestCollision(ray, MASK_PLAYERSOLID, direct);
	Msg("steve %s: TestCollision hit=%d fraction=%.3f startsolid=%d\n", pszSide, (int)bDirect, direct.fraction, (int)direct.startsolid);

	trace_t tr;
	UTIL_TraceHull(vecStart, vecEnd, hullMins, hullMaxs, MASK_PLAYERSOLID, NULL, COLLISION_GROUP_NONE, &tr);
	Msg("steve %s: engine hull trace fraction=%.3f hit entity=%s\n", pszSide, tr.fraction,
		tr.m_pEnt ? tr.m_pEnt->GetClassname() : "none");

	// Where the grid itself says the first block along this line is.
	const steve::BlockHitResult hit = TraceBlocks(vecStart + Vector(0, 0, 36), vecEnd + Vector(0, 0, 36));
	Msg("steve %s: grid ray hit=%d at block %d %d %d\n", pszSide, (int)!hit.miss, hit.blockPos.x, hit.blockPos.y, hit.blockPos.z);
}

#ifdef GAME_DLL
CON_COMMAND(steve_sv_trace, "Server collision self-check: sweeps a player hull along your view direction.")
{
	CBasePlayer *pPlayer = UTIL_GetCommandClient();
	if (!pPlayer || !CSteveGrid::Get())
		return;
	Vector fwd;
	AngleVectors(pPlayer->EyeAngles(), &fwd);
	fwd.z = 0;
	fwd.NormalizeInPlace();
	CSteveGrid::Get()->DebugCollision(pPlayer->GetAbsOrigin(), fwd);
}
#else
CON_COMMAND(steve_trace, "Client collision self-check: sweeps a player hull along your view direction.")
{
	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
	if (!pPlayer || !CSteveGrid::Get())
		return;
	Vector fwd;
	AngleVectors(pPlayer->EyeAngles(), &fwd);
	fwd.z = 0;
	fwd.NormalizeInPlace();
	CSteveGrid::Get()->DebugCollision(pPlayer->GetAbsOrigin(), fwd);
}
#endif

//-----------------------------------------------------------------------------
// Merges the grid into a player-movement trace: whichever is nearer wins.
//-----------------------------------------------------------------------------
void SteveGrid_MergeTrace(const Ray_t &ray, unsigned int fMask, trace_t &pm)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pGrid)
		return;
	trace_t gridTrace;
	if (pGrid->TestCollision(ray, fMask, gridTrace) && (gridTrace.startsolid || gridTrace.fraction < pm.fraction))
		pm = gridTrace;
}

//-----------------------------------------------------------------------------
// Placement, shared by the server and the client's placement preview (steve_grid.h).
//-----------------------------------------------------------------------------
ConVar steve_reach("steve_reach", "7", FCVAR_REPLICATED | FCVAR_NOTIFY, "Placement reach in blocks.");
ConVar steve_rail_range("steve_rail_range", "4", FCVAR_REPLICATED | FCVAR_NOTIFY | FCVAR_CHEAT,
						"How many rails of a run a rail aimed at the track walks along to place past its end.", true, 1, false, 0);

int Steve_CostOf(steve::BlockState state)
{
	switch (state.type())
	{
	case steve::BlockType::Wool:
		return steve_cost_wool.GetInt();
	case steve::BlockType::Rail:
		return steve_cost_rail.GetInt();
	case steve::BlockType::Ladder:
		return steve_cost_ladder.GetInt();
	case steve::BlockType::Tnt:
		return steve_cost_tnt.GetInt();
	case steve::BlockType::Ice:
		return steve_cost_ice.GetInt();
	case steve::BlockType::Planks:
		return steve_cost_planks.GetInt();
	case steve::BlockType::EndStone:
		return steve_cost_end_stone.GetInt();
	case steve::BlockType::Obsidian:
		return steve_cost_obsidian.GetInt();
	default:
		return 0;
	}
}

bool Steve_PointedAt(CBasePlayer *pPlayer, steve::PlacementHit &hit)
{
	CSteveGrid *pGrid = CSteveGrid::Get();
	if (!pPlayer || !pGrid)
		return false;
	Vector vecForward;
	AngleVectors(pPlayer->EyeAngles(), &vecForward);
	const Vector eye = pPlayer->EyePosition();
	const Vector end = eye + vecForward * steve_reach.GetFloat() * STEVE_BLOCK_HU;

	const steve::BlockHitResult gridHit = pGrid->TraceBlocks(eye, end);
	CTraceFilterWorldAndPropsOnly filter;
	trace_t tr;
	UTIL_TraceLine(eye, end, MASK_SOLID_BRUSHONLY, &filter, &tr);
	const bool bWorld = tr.fraction < 1.0f && !tr.startsolid;
	if (gridHit.miss && !bWorld)
		return false;
	const float gridDist = gridHit.miss ? FLT_MAX : (SteveToSource(gridHit.location) - eye).Length();
	const float worldDist = bWorld ? (tr.endpos - eye).Length() : FLT_MAX;
	if (gridDist <= worldDist)
	{
		hit.layer = steve::PlacementHit::Layer::Grid;
		hit.location = gridHit.location;
		hit.face = gridHit.direction;
		hit.gridPos = gridHit.blockPos;
	}
	else
	{
		hit.layer = steve::PlacementHit::Layer::World;
		hit.location = SourceToSteve(tr.endpos);
		hit.face = SourceNormalToSteve(tr.plane.normal);
	}
	return true;
}

steve::Direction Steve_FacingDirection(CBasePlayer *pPlayer)
{
	Vector vecForward;
	AngleVectors(QAngle(0, pPlayer->EyeAngles().y, 0), &vecForward);
	return SourceNormalToSteve(vecForward);
}

steve::PlaceResult Steve_FindPlacement(const steve::PlacementWorld &world, CBasePlayer *pPlayer, steve::BlockState state,
									   steve::PlacementHit &used, steve::BlockPos *pCell, bool *pbSilent,
									   steve::RailSlope slope, steve::BlockState *pResolved)
{
	if (pbSilent)
		*pbSilent = false;
	steve::PlacementHit hit;
	if (!Steve_PointedAt(pPlayer, hit))
	{
		if (pbSilent)
			*pbSilent = true;
		return steve::PlaceResult::CellOccupied;
	}
	hit.look = Steve_FacingDirection(pPlayer); // a ladder faces back at him
	steve::PlacementHit attempts[2];
	const bool bCrouching = (pPlayer->m_nButtons & IN_DUCK) != 0;
	const int n = steve::placementAttempts(CSteveGrid::Get()->Grid(), hit, state, Steve_FacingDirection(pPlayer), bCrouching, attempts, slope,
										   steve_rail_range.GetInt());
	steve::PlaceResult first = steve::PlaceResult::Placed;
	for (int i = 0; i < n; ++i)
	{
		steve::BlockState resolved = state;
		const steve::PlaceResult r = steve::validatePlacement(CSteveGrid::Get()->Grid(), world, attempts[i], state, pCell, &resolved);
		if (r == steve::PlaceResult::Placed)
		{
			if (pResolved)
				*pResolved = resolved;
			used = attempts[i];
			return r;
		}
		if (i == 0)
			first = r;
	}
	// Extending a rail with nowhere to go does nothing, quietly.
	if (pbSilent && n > 1)
		*pbSilent = true;
	return first;
}

// Ignores players and Steve's own entities: "is there map geometry or a building here?"
class CSteveSolidFilter : public CTraceFilterSimple
{
public:
	CSteveSolidFilter() : CTraceFilterSimple(NULL, COLLISION_GROUP_NONE) {}
	virtual bool ShouldHitEntity(IHandleEntity *pHandleEntity, int contentsMask) OVERRIDE
	{
		CBaseEntity *pEntity = EntityFromEntityHandle(pHandleEntity);
		if (pEntity && (pEntity->IsPlayer() || pEntity == CSteveGrid::Get() || dynamic_cast<CSteveTntEntity *>(pEntity) ||
						dynamic_cast<CSteveCartEntity *>(pEntity)))
			return false;
		return CTraceFilterSimple::ShouldHitEntity(pHandleEntity, contentsMask);
	}
};

bool Steve_IntersectsWorldGeometry(const steve::AABB &box)
{
	Vector mins, maxs;
	SteveBoxToSource(box, mins, maxs);
	const Vector c = (mins + maxs) * 0.5f;
	const Vector ext = (maxs - mins) * 0.5f - Vector(0.5f, 0.5f, 0.5f);
	CSteveSolidFilter filter;
	trace_t tr;
	UTIL_TraceHull(c, c, -ext, ext, MASK_SOLID, &filter, &tr);
	return tr.startsolid || tr.allsolid;
}

bool Steve_WorldSupportsFloor(const steve::BlockPos &cell)
{
	const Vector bottom = SteveToSource(cell.x + 0.5f, (float)cell.y, cell.z + 0.5f);
	const float h = STEVE_BLOCK_HU * 0.25f;
	CTraceFilterWorldAndPropsOnly filter;
	trace_t tr;
	// A block may sink up to half a cell into a floor that is off the lattice, so look for the floor from inside the cell.
	UTIL_TraceHull(bottom + Vector(0, 0, STEVE_BLOCK_HU * 0.5f + 2), bottom - Vector(0, 0, 4), Vector(-h, -h, 0), Vector(h, h, 1),
				   MASK_PLAYERSOLID_BRUSHONLY, &filter, &tr);
	return tr.DidHit() && !tr.startsolid && tr.plane.normal.z > 0.7f;
}

bool Steve_WorldSupportsWall(const steve::BlockPos &wallCell, steve::Direction face)
{
	// Like the floor test: look for the wall from inside the cell in front of it, since a map's walls are rarely on the lattice.
	const Vector from = SteveCellCenter(wallCell.relative(face));
	const Vector dir((float)steve::stepX(face), -(float)steve::stepZ(face), 0);
	const float h = STEVE_BLOCK_HU * 0.25f;
	const Vector ext(fabsf(dir.x) > 0.5f ? 1.0f : h, fabsf(dir.y) > 0.5f ? 1.0f : h, h);
	CTraceFilterWorldAndPropsOnly filter;
	trace_t tr;
	UTIL_TraceHull(from, from - dir * STEVE_BLOCK_HU, -ext, ext, MASK_PLAYERSOLID_BRUSHONLY, &filter, &tr);
	return tr.DidHit() && !tr.startsolid && tr.plane.normal.Dot(dir) > 0.7f;
}

bool Steve_PlayerInBox(const steve::AABB &box)
{
	Vector mins, maxs;
	SteveBoxToSource(box, mins, maxs);
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		CBasePlayer *pPlayer = UTIL_PlayerByIndex(i);
		if (!pPlayer || !pPlayer->IsAlive())
			continue;
#ifdef CLIENT_DLL
		if (pPlayer->IsDormant())
			continue;
#endif
		const Vector pMins = pPlayer->GetAbsOrigin() + pPlayer->WorldAlignMins();
		const Vector pMaxs = pPlayer->GetAbsOrigin() + pPlayer->WorldAlignMaxs();
		if (IsBoxIntersectingBox(mins, maxs, pMins, pMaxs))
			return true;
	}
	return false;
}
