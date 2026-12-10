//========= Steve (TF2 Realms) ================================================
//
// Development aid: with "+steve_autotest 1" on the command line, drives a
// scripted session once the local player is in the game (join a team and
// class, build a layout, trigger TNT, ride a cart, light fire, take
// screenshots), then quits. Event-driven off the first in-game frame, so it
// doesn't depend on load times. Output goes to the console log (-condebug).
//
//=============================================================================
#include "cbase.h"
#include "c_baseplayer.h"
#include "cdll_int.h"
#include "igamesystem.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

ConVar steve_autotest( "steve_autotest", "0", FCVAR_NONE, "Run Steve's scripted self-test once in-game, then quit. 9 = target ID on mobs, 1 = building test, 2 = class select and Steve class, 3 = weapons and loadout items, 4 = the Spawn Egg Chicken placing a zombie, 5 = a ravager (steve_spawn_mob)." );

struct AutoStep_t
{
	float flTime;
	const char *pszCommand;
};

// Layout (grid coordinates relative to the player's feet cell; dz is south):
//   wool wall, 5x3, to the north-east at z-4
//   an 8-rail line with a slope at the end, to the south-east at z+3
//   two TNT to the west, lit with flint and steel
static const AutoStep_t s_Steps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class" },
	{ 9.0f, "sv_cheats 1" },
	{ 9.3f, "steve_ignore_nobuild 1" },
	{ 9.3f, "steve_hud 1" },
	{ 9.3f, "god" },
	{ 9.3f, "steve_reach 12" },
	{ 10.0f, "echo STEVE_AUTOTEST: layout" },
	{ 10.0f, "steve_setblock wool 3 0 -4 5" },
	{ 10.0f, "steve_setblock wool 3 1 -4 5" },
	{ 10.0f, "steve_setblock wool 3 2 -4 5" },
	{ 10.0f, "steve_setblock rail 0 0 3 8" },
	{ 10.0f, "steve_setblock wool 8 0 3" },
	{ 10.0f, "steve_setblock rail 8 1 3" },
	{ 10.0f, "steve_setblock rail 9 1 3" },
	{ 10.0f, "steve_setblock tnt -3 0 0" },
	{ 10.0f, "steve_setblock tnt -3 1 0" },
	{ 11.5f, "steve_status" },
	{ 11.5f, "steve_client_status" },

	// Screenshots of each structure.
	{ 9.5f, "hidepanel class" },
	{ 11.0f, "hidepanel class" },
	{ 11.7f, "steve_status" },
	{ 12.0f, "setang 12 39 0" },
	{ 12.8f, "jpeg" },
	{ 13.5f, "setang 18 -37 0" },
	{ 14.3f, "jpeg" },
	{ 15.0f, "setang 14 180 0" },
	{ 15.8f, "jpeg" },

	// Placement by aiming: wool on the floor, then on top of it.
	{ 16.5f, "echo STEVE_AUTOTEST: placement" },
	{ 16.5f, "setang 60 90 0" },
	{ 17.0f, "steve_place block" },
	{ 17.5f, "setang 40 90 0" },
	{ 18.0f, "steve_place block" },
	{ 18.5f, "steve_status" },

	// Fire on the wool wall.
	{ 19.0f, "echo STEVE_AUTOTEST: fire" },
	{ 19.0f, "setang 12 39 0" },
	{ 19.5f, "steve_ignite" },
	{ 20.5f, "steve_status" },
	{ 21.5f, "steve_status" },
	{ 22.5f, "steve_status" },
	{ 23.3f, "steve_status" },
	{ 24.0f, "jpeg" },
	{ 24.2f, "steve_status" },

	// TNT: stand beside it and light it with flint and steel.
	{ 24.5f, "echo STEVE_AUTOTEST: tnt" },
	{ 24.5f, "steve_tp -4 0" },
	{ 25.5f, "setang 20 0 0" },
	{ 25.6f, "steve_select 5" },
	{ 25.6f, "+attack2" },
	{ 25.65f, "-attack2" },
	{ 25.7f, "steve_status" },
	{ 26.5f, "jpeg" },
	{ 29.0f, "jpeg" },
	{ 30.0f, "steve_status" },

	// Minecart: spawn on the first rail (relative to where the player now stands), get in, push forward.
	{ 31.0f, "echo STEVE_AUTOTEST: cart" },
	{ 31.0f, "steve_tp 4 3" },
	{ 31.5f, "steve_spawncart 0 0 0" },
	{ 31.7f, "steve_ride" },
	{ 32.0f, "setang 0 0 0" },
	{ 32.2f, "+forward" },
	{ 34.0f, "jpeg" },
	{ 35.0f, "-forward" },
	{ 35.2f, "steve_status" },
	{ 35.5f, "steve_ride" },
	{ 36.0f, "steve_client_status" },

	{ 36.5f, "echo STEVE_AUTOTEST: done" },
	{ 37.0f, "quit" },
};

// Mode 2: class-select screen with Steve under Defense, then play as Steve.
static const AutoStep_t s_ClassSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: class mode start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 4.0f, "changeclass" },
	{ 6.0f, "jpeg" },
	{ 6.5f, "join_class steve" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class" },
	{ 8.5f, "god" },
	{ 8.5f, "steve_ignore_nobuild 1" },
	{ 13.0f, "setang 60 0 0" },
	{ 13.5f, "steve_use" },
	{ 14.0f, "steve_slot 4" },
	{ 14.3f, "setang 45 40 0" },
	{ 14.6f, "steve_use" },
	{ 15.0f, "steve_status" },
	{ 15.5f, "jpeg" },
	{ 16.0f, "thirdperson" },
	{ 16.5f, "setang 10 180 0" },
	{ 17.0f, "jpeg" },
	{ 18.0f, "echo STEVE_AUTOTEST: done" },
	{ 18.5f, "quit" },
};

// Mode 3: Steve's weapons against a wool wall to the east.
static const AutoStep_t s_WeaponSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: weapon mode start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 9.0f, "sv_cheats 1" },
	{ 9.2f, "hidepanel class_red" },
	{ 9.8f, "hidepanel class_red" },
	{ 9.3f, "god" },
	{ 9.5f, "steve_setblock wool 4 0 0 1" },
	{ 9.5f, "steve_setblock wool 4 0 1 1" },
	{ 9.5f, "steve_setblock wool 4 0 -1 1" },
	{ 9.5f, "steve_setblock wool 4 1 0 1" },
	{ 10.0f, "setang 5 0 0" },
	// Stock loadout: bow in key 1, sword in 2, wool in 3, TNT in 4, flint and steel in 5.
	{ 9.6f, "steve_equip 60000; steve_equip 60010" },
	{ 10.4f, "steve_cl_items; steve_items" },
	{ 10.5f, "steve_slot 1" },
	{ 11.0f, "+attack2" },
	{ 12.0f, "-attack2" },
	{ 12.6f, "jpeg" },
	// Alternates (crossbow), equipped as TF2 items; applied straight away while still in the spawn room.
	{ 12.7f, "steve_equip 60001" },
	{ 12.95f, "steve_cl_items; steve_items" },
	{ 13.0f, "steve_slot 1" },
	{ 13.3f, "+attack2" },
	{ 15.0f, "-attack2" },
	{ 15.5f, "jpeg" },
	{ 16.0f, "steve_slot 2" },
	{ 16.2f, "steve_tp 2 0" },
	{ 16.8f, "+attack" },
	{ 16.9f, "-attack" },
	{ 17.5f, "steve_status" },
	{ 17.6f, "jpeg" },
	{ 17.8f, "steve_slot 3" },
	{ 17.9f, "+attack" },
	{ 18.4f, "-attack" },
	{ 18.5f, "steve_slot 4" },
	{ 18.6f, "+attack2" },
	{ 18.7f, "-attack2" },
	// TF2's own loadout screen for Steve: his primary, secondary and melee items.
	{ 18.9f, "tf_show_preset_explanation_in_class_loadout 0" },
	{ 19.0f, "open_charinfo_direct" },
	{ 23.0f, "jpeg" },
	{ 23.5f, "echo STEVE_AUTOTEST: done" },
	{ 24.0f, "quit" },
};

// Mode 4: the Zombie spawn egg against a puppet Heavy on blu.
static const AutoStep_t s_MobSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: mob mode start" },
	{ 0.5f, "mp_teams_unbalance_limit 0" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; steve_mob_debug 1" },
	{ 8.5f, "bot -team blue -class Heavy -name Target" },
	{ 9.0f, "steve_equip 60020" },
	{ 9.6f, "steve_cl_items; steve_items" },
	// Out of the spawn room (eggs don't work there), into an open area, looking at the floor.
	{ 12.0f, "steve_mob_test_arena" },
	{ 10.2f, "steve_slot 4" },
	{ 10.3f, "steve_egg_choose 0" },
	// Place the zombie, then try again while it cools down (refused).
	{ 10.5f, "+attack2" },
	{ 10.6f, "-attack2" },
	{ 11.0f, "steve_mobs; steve_cl_mobs; steve_mob_test_pitch 15" },
	{ 11.4f, "jpeg" },
	{ 11.6f, "steve_mob_test_pitch 60; steve_slot 4; steve_egg_choose 0" },
	{ 11.7f, "+attack2" },
	{ 11.8f, "-attack2" },
	{ 12.0f, "steve_mobs; steve_mob_test_pitch 15" },
	// A target: the zombie should walk to it and hit it.
	{ 12.2f, "steve_mob_test_bring Target 6" },
	{ 13.0f, "steve_mobs; steve_cl_mobs" },
	{ 14.0f, "steve_mobs; steve_cl_mobs; jpeg" },
	{ 15.0f, "steve_mobs" },
	{ 15.8f, "steve_mob_test_view 3" },
	{ 16.0f, "steve_mobs; steve_cl_mobs; jpeg" },
	{ 17.0f, "steve_mobs" },
	{ 17.8f, "steve_mob_test_view 3" },
	{ 18.0f, "steve_mobs; steve_cl_mobs; jpeg" },
	// Hurt it (red flash), then kill it (topple).
	{ 18.9f, "steve_mob_test_view 3" },
	{ 19.0f, "steve_mob_test_hurt 40" },
	{ 19.1f, "jpeg" },
	{ 20.4f, "steve_mob_test_view 3" },
	{ 20.5f, "steve_mob_test_hurt 400" },
	{ 20.8f, "jpeg" },
	{ 21.0f, "steve_mobs" },
	{ 22.0f, "steve_mobs" },
	// Another one: your own TNT spares it, the world's hurts it.
	{ 22.5f, "steve_mob_test_pitch 60; steve_spawn_mob zombie" },
	{ 23.0f, "steve_mobs" },
	{ 23.2f, "steve_mob_test_tnt own" },
	{ 23.5f, "steve_mobs" },
	{ 23.6f, "steve_mob_test_tnt" },
	{ 23.9f, "steve_mobs" },
	// A third, then change team: it should go.
	{ 24.6f, "steve_mob_test_pitch 60; steve_spawn_mob zombie" },
	{ 25.0f, "steve_mobs" },
	{ 25.5f, "jointeam blue" },
	{ 26.5f, "steve_mobs" },
	{ 27.0f, "echo STEVE_AUTOTEST: done" },
	{ 27.5f, "quit" },
};

// Mode 9: target ID on your own mobs (a zombie, then a wither).
static const AutoStep_t s_IDSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: target id mode start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; notarget" },
	{ 9.0f, "steve_mob_test_arena" },
	{ 9.5f, "steve_mob_test_pitch 60; steve_spawn_mob zombie" },
	{ 10.5f, "steve_mob_test_view 3" },
	{ 11.0f, "steve_cl_mobs" },
	{ 11.2f, "jpeg" },
	{ 11.5f, "steve_mob_test_hurt 2000" },
	{ 13.0f, "steve_mob_test_pitch 60; steve_spawn_mob wither" },
	{ 14.0f, "steve_mob_test_view 6" },
	{ 14.5f, "steve_cl_mobs" },
	{ 14.7f, "jpeg" },
	{ 15.0f, "echo STEVE_AUTOTEST: done" },
	{ 15.5f, "quit" },
};

// Mode 10: the Wither's map-wide warning sound. You are on RED; a BLU wither is spawned, so you should hear its
// spawn sound at the blast (about 11 s later) and its death sound. It does not quit, so you can listen. snd_showstart logs each sound the client starts.
static const AutoStep_t s_WitherSoundSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: wither sound mode start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; notarget; snd_showstart 1" },
	{ 9.0f, "steve_mob_test_arena" },
	{ 9.5f, "echo STEVE_AUTOTEST: control sound; play steve/mob/wither/spawn.wav" },
	{ 14.0f, "steve_mob_test_pitch 60; echo STEVE_AUTOTEST: spawning a BLU wither; steve_spawn_mob wither blue" },
	{ 15.0f, "steve_mobs" },
	{ 16.0f, "steve_mob_test_pitch 60; steve_spawn_mob wither" },	// your own: its boss bar goes under the BLU one
	{ 18.0f, "jpeg" },
	{ 27.0f, "jpeg" },
	{ 29.0f, "echo STEVE_AUTOTEST: killing it; steve_mob_test_hurt 99999" },
	{ 36.0f, "echo STEVE_AUTOTEST: done" },
};

// Mode 11: steve_spawn_mob used repeatedly: each call should spawn, or say why it did not.
static const AutoStep_t s_SpawnMobSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: spawn mob mode start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; notarget" },
	{ 9.0f, "steve_mob_test_arena" },
	{ 9.5f, "steve_mob_test_pitch 60; echo STEVE_AUTOTEST: spawn 1; steve_spawn_mob zombie" },
	{ 10.0f, "steve_mob_test_view 3" },
	{ 10.5f, "echo STEVE_AUTOTEST: spawn 2 (aimed at the first mob); steve_spawn_mob zombie" },
	{ 11.5f, "echo STEVE_AUTOTEST: spawn 3; steve_spawn_mob zombie" },
	{ 12.5f, "echo STEVE_AUTOTEST: spawn 4 (blu wither); steve_spawn_mob wither blue" },
	{ 13.5f, "echo STEVE_AUTOTEST: spawn 5; steve_spawn_mob zombie" },
	{ 14.5f, "steve_mobs" },
	{ 15.0f, "echo STEVE_AUTOTEST: done" },
	{ 15.5f, "quit" },
};

// Mode 12: steve_skin_name. Joins as Crafter, picks another account's skin, then goes back to the default.
static const AutoStep_t s_SkinSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: skin mode start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1; god; notarget; firstperson; steve_show_item 0; steve_show_arm 1; steve_leather_armor 0" },
	{ 9.0f, "echo STEVE_AUTOTEST: before; steve_skin_status" },
	{ 10.0f, "steve_skin_name Dinnerbone" },
	{ 12.0f, "echo STEVE_AUTOTEST: Dinnerbone set; steve_skin_status" },
	{ 18.0f, "echo STEVE_AUTOTEST: Dinnerbone later; steve_skin_status; jpeg" },
	{ 19.0f, "steve_skin_name default" },
	{ 21.0f, "echo STEVE_AUTOTEST: default set; steve_skin_status; jpeg" },
	{ 22.0f, "steve_skin_name Notch" },
	{ 26.0f, "setang 12 0 0; thirdperson; cam_idealdist 100; cam_idealyaw 180; steve_skin_name MorganMcMiner" },
	{ 29.0f, "echo STEVE_AUTOTEST: front, armor off; steve_skin_status; jpeg" },
	{ 29.5f, "steve_leather_armor 1" },
	{ 30.5f, "echo STEVE_AUTOTEST: front, armor on; jpeg" },
	{ 31.0f, "echo STEVE_AUTOTEST: done" },
	{ 31.5f, "quit" },
};

// Mode 13: BLU's TNT is blue. Joins BLU, places TNT with steve_place and with steve_setblock, in third person.
static const AutoStep_t s_BluTntSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: blu tnt mode start" },
	{ 1.0f, "jointeam blue" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_blue" },
	{ 8.0f, "sv_cheats 1; god; notarget; steve_ignore_nobuild 1; steve_hud 1" },
	{ 8.5f, "hidepanel class_blue" },
	{ 9.0f, "setang 35 0 0" },
	{ 9.5f, "steve_place tnt" },
	{ 10.0f, "setang 35 40 0" },
	{ 10.5f, "steve_place tnt" },
	{ 11.0f, "setang 35 -40 0" },
	{ 11.5f, "steve_place tnt" },
	{ 12.0f, "steve_place block" },
	{ 13.0f, "setang 25 180 0; thirdperson; cam_idealdist 120; cam_idealyaw 180" },
	{ 15.0f, "echo STEVE_AUTOTEST: blu tnt; steve_status; jpeg" },
	{ 16.0f, "echo STEVE_AUTOTEST: done" },
	{ 16.5f, "quit" },
};

// Mode 5: the Ravager spawn egg against a puppet Heavy on blu: the chase and bites, a stun and its roar,
// then death.
static const AutoStep_t s_RavagerSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: ravager mode start" },
	{ 0.5f, "mp_teams_unbalance_limit 0" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; steve_mob_debug 1" },
	{ 8.5f, "bot -team blue -class Heavy -name Target" },
	{ 9.6f, "steve_cl_items; steve_items" },
	{ 9.8f, "steve_mob_test_arena" },
	{ 10.5f, "steve_spawn_mob ravager" },
	{ 11.0f, "steve_mobs; steve_cl_mobs" },
	{ 11.2f, "steve_mob_test_view 5" },
	{ 11.5f, "jpeg" },
	// A target 10 blocks off: it charges and bites.
	{ 12.0f, "steve_mob_test_bring Target 10 mob" },
	{ 12.5f, "steve_mobs" },
	{ 13.0f, "steve_mobs" },
	{ 13.5f, "steve_mobs" },
	{ 13.7f, "steve_mob_test_view 5" },
	{ 13.8f, "jpeg" },
	{ 14.5f, "steve_mobs" },
	{ 15.0f, "steve_mob_test_view 5" },
	{ 15.1f, "jpeg" },
	{ 16.0f, "steve_mobs" },
	// A stun (as if an Übercharge had blocked it): head down for 2 s, then the roar.
	{ 16.5f, "steve_mob_test_stun" },
	{ 17.0f, "steve_mob_test_view 5" },
	{ 17.2f, "jpeg; steve_mobs" },
	{ 18.0f, "steve_mob_test_bring Target 3 mob" },
	{ 18.6f, "steve_mobs" },
	{ 19.2f, "steve_mob_test_view 5" },
	{ 19.3f, "jpeg" },
	{ 19.6f, "steve_mobs" },
	{ 20.5f, "steve_mobs" },
	// Kill it: the topple.
	{ 21.0f, "steve_mob_test_view 5" },
	{ 21.1f, "steve_mob_test_hurt 2000" },
	{ 21.6f, "jpeg" },
	{ 22.5f, "steve_mobs" },
	{ 23.0f, "echo STEVE_AUTOTEST: done" },
	{ 23.5f, "quit" },
};

// Mode 6: the HUD and held bow, for comparing against a Minecraft screenshot (looking up at the sky).
static const AutoStep_t s_HudSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: hud mode start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; setang -55 0 0; steve_equip 60000; steve_hud_score 4" },
	{ 9.5f, "steve_slot 2; steve_slot 1; steve_hand_bob 0" },
	{ 9.9f, "screenshot" },
	{ 10.0f, "steve_slot 2" }, { 10.4f, "screenshot" },
	{ 10.5f, "steve_slot 3" }, { 10.9f, "screenshot" },
	{ 11.0f, "steve_slot 4" }, { 11.4f, "screenshot" },
	{ 11.5f, "steve_slot 5" }, { 11.9f, "screenshot" },
	{ 12.0f, "steve_slot 6" }, { 12.4f, "screenshot" },
	{ 13.5f, "steve_show_item 0; steve_show_arm 0" },
	{ 13.9f, "screenshot" },
	{ 14.0f, "steve_show_item 1; steve_show_arm 1; steve_hand_bob 1" },
	{ 14.5f, "echo STEVE_AUTOTEST: done" },
	{ 15.0f, "quit" },
};

// Mode 7: Steve kills a bot with the sword, to watch the round score (the experience bar's number) rise.
static const AutoStep_t s_ScoreSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: score mode start" },
	{ 0.5f, "mp_teams_unbalance_limit 0" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; setang 0 0 0" },
	{ 8.4f, "mp_waitingforplayers_cancel 1; mp_restartgame 1" },
	{ 9.0f, "bot -team blue -class Scout -name Target" },
	{ 10.5f, "bot -team blue -class Scout -name Other" },
	{ 9.1f, "steve_sword_damage_scale 1000" },
	{ 9.8f, "steve_mob_test_arena" },
	{ 12.2f, "steve_slot 2" },
	{ 12.5f, "steve_mob_test_bring Target 2" },
	{ 13.0f, "screenshot" },
	{ 13.2f, "+attack" },
	{ 13.25f, "-attack" },
	{ 13.4f, "screenshot" },
	{ 13.9f, "steve_mob_test_bring Other 2" },
	{ 14.2f, "+jump" },
	{ 14.3f, "-jump" },
	{ 14.55f, "screenshot" },
	{ 15.0f, "echo STEVE_AUTOTEST: done" },
	{ 15.5f, "quit" },
};

// Mode 8: the weapons mobs hold (skeleton's bow, wither skeleton's sword, vindicator's axe) and the item in
// Steve's own hand in the third-person view.
static const AutoStep_t s_HeldSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: held item mode start" },
	{ 0.5f, "mp_teams_unbalance_limit 0" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god" },
	{ 8.5f, "bot -team blue -class Heavy -name Target" },
	{ 9.8f, "steve_mob_test_arena" },
	{ 10.4f, "steve_mob_test_pitch 60; steve_spawn_mob skeleton" },
	{ 10.9f, "steve_mob_test_view 3" },
	{ 11.3f, "screenshot" },
	{ 11.5f, "steve_mob_test_hurt 400" },
	{ 12.6f, "steve_mob_test_pitch 60; steve_spawn_mob wither_skeleton" },
	{ 12.8f, "steve_mob_test_bring Target 6 mob" },
	{ 13.1f, "steve_mob_test_view 3" },
	{ 13.5f, "screenshot" },
	{ 13.7f, "steve_mob_test_hurt 400" },
	{ 14.8f, "steve_mob_test_pitch 60; steve_spawn_mob vindicator" },
	{ 15.0f, "steve_mob_test_bring Target 6 mob" },
	{ 15.3f, "steve_mob_test_view 3" },
	{ 15.7f, "screenshot" },
	{ 15.9f, "steve_mob_test_hurt 400" },
	{ 17.0f, "steve_mob_test_pitch 0; steve_slot 2; thirdperson; cam_idealdist 70; cam_idealyaw 70; cam_idealpitch 0" },
	{ 17.8f, "screenshot" },
	{ 18.0f, "steve_slot 1" },
	{ 18.6f, "screenshot" },
	{ 18.8f, "steve_slot 3" },
	{ 19.4f, "screenshot" },
	{ 19.6f, "echo STEVE_AUTOTEST: done" },
	{ 20.0f, "quit" },
};

// Mode 15: the Wither boss bars' cap and priority. You are on RED and invincible; ten BLU (enemy) and two RED (yours)
// Withers are spawned, all of them owned by you. Only the RED ones count as yours for priority, so with room for three
// Mode 16: tour of an exported map: look around from the spawn, walk, place wool.
static const AutoStep_t s_HornSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: horn mode start" },
	{ 0.5f, "mp_teams_unbalance_limit 0" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; steve_horn_cooldown 1; steve_horn_delay 0.3; snd_showstart 1" },
	{ 8.5f, "bot -team blue -class Heavy -name Target" },
	{ 12.0f, "steve_mob_test_arena" },
	{ 12.5f, "steve_spawn_mob zombie; steve_spawn_mob zombie" },
	{ 13.5f, "steve_horn target; echo STEVE_AUTOTEST: aiming" },
	{ 14.0f, "jpeg" },
	{ 14.5f, "+attack2" },
	{ 14.6f, "-attack2" },
	{ 15.5f, "echo STEVE_AUTOTEST: after target; steve_selected_slot; steve_mobs" },
	{ 16.0f, "jpeg" },
	{ 17.5f, "steve_mobs" },
	{ 18.0f, "steve_horn stop" },
	{ 19.5f, "echo STEVE_AUTOTEST: after stop; steve_selected_slot; steve_mobs" },
	{ 20.0f, "steve_horn return 1" },
	{ 21.0f, "echo STEVE_AUTOTEST: done" },
	{ 21.5f, "quit" },
};

static const AutoStep_t s_SpotSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: spots start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; noclip; steve_hud 0" },
	{ 10.0f, "setpos -1359.642212 515.355103 -690.208679; setang 18.546049 -177.707916 0" },
	{ 10.7f, "jpeg" },
	{ 11.5f, "setpos -536.081482 -2.155138 -354.208679; setang 24.451910 179.940720 0" },
	{ 12.2f, "jpeg" },
	{ 13.0f, "setpos -1907.520630 802.538452 -450.208679; setang 0 180 0" },
	{ 13.7f, "jpeg" },
	{ 14.5f, "setang 0 140 0" },
	{ 15.2f, "jpeg" },
	{ 16.0f, "setang 0 100 0" },
	{ 16.7f, "jpeg" },
	{ 18.5f, "echo STEVE_AUTOTEST: done" },
	{ 19.0f, "quit" },
};

static const AutoStep_t s_TourSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: tour start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; steve_ignore_nobuild 1; steve_hud 1; steve_reach 12" },
	{ 9.0f, "getpos" },
	{ 9.5f, "setang 10 0 0" },
	{ 10.0f, "jpeg" },
	{ 10.5f, "setang 10 90 0" },
	{ 11.0f, "jpeg" },
	{ 11.5f, "setang 10 180 0" },
	{ 12.0f, "jpeg" },
	{ 12.5f, "setang 10 270 0" },
	{ 13.0f, "jpeg" },
	{ 13.2f, "setang -80 0 0" },
	{ 13.4f, "jpeg" },
	{ 13.6f, "setang 80 0 0" },
	{ 13.8f, "jpeg" },
	{ 15.0f, "setang 0 0 0" },
	{ 15.1f, "+forward" },
	{ 17.1f, "-forward" },
	{ 17.2f, "getpos" },
	{ 17.5f, "jpeg" },
	{ 17.8f, "echo STEVE_AUTOTEST: place" },
	{ 17.9f, "setang 40 0 0" },
	{ 18.1f, "steve_place block" },
	{ 18.3f, "steve_status" },
	{ 18.5f, "setang 10 0 0" },
	{ 18.9f, "jpeg" },
	{ 19.5f, "thirdperson; cam_idealdist 150; cam_idealyaw 150; cam_idealpitch 10" },
	{ 20.5f, "jpeg" },
	{ 21.5f, "echo STEVE_AUTOTEST: done" },
	{ 22.0f, "quit" },
};

// bars the screenshots should show one BLU bar on top and both RED ones under it.
static const AutoStep_t s_BossBarSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: boss bar mode start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; notarget; buddha 1" },
	{ 9.0f, "steve_mob_test_arena" },
	{ 10.0f, "steve_mob_test_pitch 60; steve_spawn_mob wither blue" },
	{ 10.3f, "steve_spawn_mob wither blue" },
	{ 10.6f, "steve_spawn_mob wither blue" },
	{ 10.9f, "steve_spawn_mob wither blue" },
	{ 11.2f, "steve_spawn_mob wither blue" },
	{ 11.5f, "steve_spawn_mob wither blue" },
	{ 11.8f, "steve_spawn_mob wither blue" },
	{ 12.1f, "steve_spawn_mob wither blue" },
	{ 12.4f, "steve_spawn_mob wither blue" },
	{ 12.7f, "steve_spawn_mob wither blue" },
	{ 13.0f, "steve_spawn_mob wither red" },
	{ 13.3f, "steve_spawn_mob wither red" },
	{ 14.0f, "steve_mobs" },
	{ 15.0f, "jpeg" },
	{ 18.0f, "jpeg" },
	{ 19.0f, "echo STEVE_AUTOTEST: done; quit" },
};

// Mode 14: climbing a ladder. A wool wall to the north, ladders placed on it by aiming (steve_place ladder), then
// forward while looking up, in first and third person. getpos lines in the log show the height gained.
static const AutoStep_t s_LadderSteps[] = {
	{ 0.0f, "echo STEVE_AUTOTEST: ladder mode start" },
	{ 1.0f, "jointeam red" },
	{ 3.0f, "hidepanel info" },
	{ 3.5f, "joinclass steve" },
	{ 4.5f, "hidepanel class_red" },
	{ 8.0f, "sv_cheats 1" },
	{ 8.2f, "hidepanel class_red" },
	{ 8.3f, "god; steve_ignore_nobuild 1; steve_hud 1; steve_reach 12" },
	{ 9.0f, "steve_mob_test_arena" },
	{ 10.0f, "echo STEVE_AUTOTEST: wall" },
	{ 10.0f, "steve_setblock wool -1 0 -3 3" },
	{ 10.0f, "steve_setblock wool -1 1 -3 3" },
	{ 10.0f, "steve_setblock wool -1 2 -3 3" },
	{ 10.0f, "steve_setblock wool -1 3 -3 3" },
	{ 10.0f, "steve_setblock wool -1 4 -3 3" },
	{ 10.5f, "steve_equip 60013" },
	{ 10.9f, "steve_cl_items; steve_items" },
	{ 11.0f, "steve_slot 4" },
	{ 11.3f, "echo STEVE_AUTOTEST: place" },
	{ 11.3f, "setang 35 90 0" },
	{ 11.5f, "steve_place ladder" },
	{ 11.7f, "setang 10 90 0" },
	{ 11.9f, "steve_place ladder" },
	{ 12.1f, "setang -10 90 0" },
	{ 12.3f, "steve_place ladder" },
	{ 12.5f, "setang -25 90 0" },
	{ 12.7f, "steve_place ladder" },
	{ 12.9f, "steve_status" },
	{ 13.0f, "setang 5 90 0" },
	{ 13.3f, "jpeg" },
	{ 13.6f, "echo STEVE_AUTOTEST: climb" },
	{ 13.6f, "getpos" },
	{ 13.7f, "setang -40 90 0" },
	{ 13.8f, "+forward" },
	{ 14.6f, "getpos" },
	{ 15.0f, "getpos" },
	{ 15.4f, "jpeg" },
	{ 15.8f, "thirdperson; cam_idealdist 90; cam_idealyaw 150; cam_idealpitch 0" },
	{ 16.4f, "getpos" },
	{ 16.5f, "jpeg" },
	{ 17.5f, "-forward" },
	{ 17.6f, "getpos" },
	{ 18.0f, "echo STEVE_AUTOTEST: done" },
	{ 18.5f, "quit" },
};

class CSteveAutoTest : public CAutoGameSystemPerFrame
{
public:
	CSteveAutoTest() : CAutoGameSystemPerFrame( "CSteveAutoTest" ), m_flStart( -1.0f ), m_iNext( 0 ) {}

	virtual void LevelShutdownPostEntity() OVERRIDE
	{
		m_flStart = -1.0f;
		m_iNext = 0;
	}

	virtual void Update( float frametime ) OVERRIDE
	{
		if ( !steve_autotest.GetBool() || !engine->IsInGame() || !C_BasePlayer::GetLocalPlayer() )
			return;
		if ( m_flStart < 0.0f )
		{
			m_flStart = gpGlobals->realtime;
			// The game writes archived ConVars to config.cfg on exit, so remember the player's settings that tests change.
			for ( int i = 0; i < ARRAYSIZE( s_pszSaved ); ++i )
			{
				ConVarRef ref( s_pszSaved[i] );
				if ( ref.IsValid() )
					m_Saved[i] = ref.GetString();
			}
		}
		const float t = gpGlobals->realtime - m_flStart;
		const int iMode = steve_autotest.GetInt();
		const AutoStep_t *pSteps = iMode == 18 ? s_HornSteps : iMode == 17 ? s_SpotSteps : iMode == 16 ? s_TourSteps : iMode == 15 ? s_BossBarSteps : iMode == 14 ? s_LadderSteps : iMode == 13 ? s_BluTntSteps : iMode == 12 ? s_SkinSteps : iMode == 11 ? s_SpawnMobSteps : iMode == 10 ? s_WitherSoundSteps : iMode == 9 ? s_IDSteps : iMode == 8 ? s_HeldSteps : iMode == 7 ? s_ScoreSteps : iMode == 6 ? s_HudSteps : iMode == 5 ? s_RavagerSteps : iMode == 4 ? s_MobSteps : iMode == 3 ? s_WeaponSteps : iMode == 2 ? s_ClassSteps : s_Steps;
		const int nSteps = iMode == 18 ? ARRAYSIZE( s_HornSteps ) : iMode == 17 ? ARRAYSIZE( s_SpotSteps ) : iMode == 16 ? ARRAYSIZE( s_TourSteps ) : iMode == 15 ? ARRAYSIZE( s_BossBarSteps ) : iMode == 14 ? ARRAYSIZE( s_LadderSteps ) : iMode == 13 ? ARRAYSIZE( s_BluTntSteps ) : iMode == 12 ? ARRAYSIZE( s_SkinSteps ) : iMode == 11 ? ARRAYSIZE( s_SpawnMobSteps ) : iMode == 10 ? ARRAYSIZE( s_WitherSoundSteps ) : iMode == 9 ? ARRAYSIZE( s_IDSteps ) : iMode == 8 ? ARRAYSIZE( s_HeldSteps ) : iMode == 7 ? ARRAYSIZE( s_ScoreSteps ) : iMode == 6 ? ARRAYSIZE( s_HudSteps ) : iMode == 5 ? ARRAYSIZE( s_RavagerSteps ) : iMode == 4 ? ARRAYSIZE( s_MobSteps ) : iMode == 3 ? ARRAYSIZE( s_WeaponSteps ) : iMode == 2 ? ARRAYSIZE( s_ClassSteps ) : ARRAYSIZE( s_Steps );
		while ( m_iNext < nSteps && pSteps[ m_iNext ].flTime <= t )
		{
			if ( !V_strcmp( pSteps[ m_iNext ].pszCommand, "quit" ) )
				for ( int i = 0; i < ARRAYSIZE( s_pszSaved ); ++i )
					engine->ClientCmd_Unrestricted( VarArgs( "%s \"%s\"\n", s_pszSaved[i], m_Saved[i].Get() ) );
			engine->ClientCmd_Unrestricted( VarArgs( "%s\n", pSteps[ m_iNext ].pszCommand ) );
			++m_iNext;
		}
	}

private:
	// Archived settings a test may change; put back before it quits.
	static constexpr const char *s_pszSaved[] = { "steve_show_item", "steve_show_arm", "steve_leather_armor", "steve_leather_armor_team", "steve_leather_armor_enemy", "steve_skin_name", "steve_account_skins" };
	CUtlString m_Saved[ARRAYSIZE( s_pszSaved )];
	float m_flStart;
	int m_iNext;
};
constexpr const char *CSteveAutoTest::s_pszSaved[];	// C++14 needs this definition once the array is indexed
static CSteveAutoTest s_SteveAutoTest;
