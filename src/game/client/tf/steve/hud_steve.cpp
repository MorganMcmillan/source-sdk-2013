//========= Steve (TF2 Realms) ================================================
//
// Steve's HUD: Minecraft's hotbar with item counts (metal / cost) and the
// heart row, with overheal drawn as golden absorption hearts. Layout comes
// from steve::hud (IngameGui.renderHotbar, ForgeIngameGui.renderHealth),
// drawn at Minecraft's automatic GUI scale.
//
// The hotbar parallels the Engineer's slots (steve/steve_loadout.h):
//   1 primary   2 melee   3 secondary   4 wool   5 flint and steel   6-8 rails
// Slots 1-3 show the TF2 items the loadout gave Steve (steve/tf_weapon_steve.h).
//
// Client commands: steve_slot <1-8> picks a slot, steve_use places the
// selected item. steve_hud 1 shows the HUD.
//
//=============================================================================
#include "cbase.h"
#include "hudelement.h"
#include "iclientmode.h"
#include "c_tf_player.h"
#include "tf_shareddefs.h"
#include "vgui_controls/Panel.h"
#include "vgui/ISurface.h"
#include "vgui/IScheme.h"
#include "steve/steve_shared.h"
#include "steve/steve_loadout.h"
#include "steve/tf_weapon_steve.h"
#include "input.h"
#include "tf_item_inventory.h"
#include "econ_item_system.h"
#include "fmtstr.h"

#include "tier0/valve_minmax_off.h"
#include "steve/hud.h"
#include "steve/mobs.h"
#include "tier0/valve_minmax_on.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

ConVar steve_hud( "steve_hud", "0", FCVAR_ARCHIVE, "Show Steve's Minecraft hotbar and hearts." );
ConVar steve_selected_slot( "steve_selected_slot", "0", FCVAR_ARCHIVE, "Selected hotbar slot (0-5)." );
extern ConVar steve_cost_wool, steve_cost_rail, steve_cost_tnt;

// First-person swing animation (Minecraft's swingProgress), driven by the mouse buttons.
static bool s_bSteveLeftHeld = false;
static float s_flSteveSwingStart = -10.0f;
static const float kSteveSwingTime = 0.3f;	// Minecraft's 6-tick swing

// Bow / crossbow draw: the time the right button went down with either held, or -1.
static float s_flSteveDrawStart = -1.0f;

// Ticks the bow has been drawn for, or -1 when it is not being drawn.
int SteveDrawTicks()
{
	if ( s_flSteveDrawStart < 0.0f )
		return -1;
	return (int)( ( gpGlobals->curtime - s_flSteveDrawStart ) / STEVE_TICK_INTERVAL );
}

int SteveHeldSlot()
{
	return clamp( steve_selected_slot.GetInt(), 0, (int)STEVE_HOTBAR_COUNT - 1 );
}

// One egg sprite per mob (steve::HeldItem::SpawnEgg*, by steve::MobType).
static steve::HeldItem SteveEggItem( int iMob )
{
	switch ( iMob )
	{
	case (int)steve::MobType::Ravager:	return steve::HeldItem::SpawnEggRavager;
	case (int)steve::MobType::Skeleton:	return steve::HeldItem::SpawnEggSkeleton;
	case (int)steve::MobType::WitherSkeleton: return steve::HeldItem::SpawnEggWitherSkeleton;
	case (int)steve::MobType::Creeper:	return steve::HeldItem::SpawnEggCreeper;
	case (int)steve::MobType::Vindicator: return steve::HeldItem::SpawnEggVindicator;
	case (int)steve::MobType::Ghast:	return steve::HeldItem::SpawnEggGhast;
	case (int)steve::MobType::Wither:	return steve::HeldItem::WitherSummon;
	case (int)steve::MobType::Zombie:
	default:						return steve::HeldItem::SpawnEggZombie;
	}
}

// The item in a hotbar slot, from the weapons the local player was given.
steve::HeldItem SteveHotbarItem( int iSlot )
{
	switch ( iSlot )
	{
	case STEVE_HOTBAR_RANGED:
	case STEVE_HOTBAR_MELEE:
	case STEVE_HOTBAR_SECONDARY:
		switch ( SteveHotbarKind( C_TFPlayer::GetLocalTFPlayer(), iSlot ) )
		{
		case STEVE_ITEM_CROSSBOW:		return steve::HeldItem::Crossbow;
		case STEVE_ITEM_ENDER_PEARL:	return steve::HeldItem::EnderPearl;
		case STEVE_ITEM_TNT:			return steve::HeldItem::Tnt;
		case STEVE_ITEM_ROD:			return steve::HeldItem::Rod;
		case STEVE_ITEM_FIRE_CHARGE:	return steve::HeldItem::FireCharge;
		case STEVE_ITEM_SWORD:			return steve::HeldItem::Sword;
		case STEVE_ITEM_SPAWN_EGG:		return SteveEggItem( SteveHotbarMob( C_TFPlayer::GetLocalTFPlayer(), iSlot ) );
		case STEVE_ITEM_BOW:
		default:						return steve::HeldItem::Bow;
		}
	case STEVE_HOTBAR_WOOL:			return steve::HeldItem::Wool;
	case STEVE_HOTBAR_FLINT:		return steve::HeldItem::FlintAndSteel;
	case STEVE_HOTBAR_RAIL_UP:		return steve::HeldItem::RailUp;
	case STEVE_HOTBAR_RAIL_DOWN:	return steve::HeldItem::RailDown;
	case STEVE_HOTBAR_RAIL:
	default:						return steve::HeldItem::Rail;
	}
}

// The item in Steve's hand.
steve::HeldItem SteveHeldItem()
{
	return SteveHotbarItem( SteveHeldSlot() );
}

static bool SteveItemIsDrawn( steve::HeldItem item )
{
	return item == steve::HeldItem::Bow || item == steve::HeldItem::Crossbow;
}

bool SteveLeftHeld()
{
	return s_bSteveLeftHeld;
}

float SteveSwingProgress()
{
	const float t = ( gpGlobals->curtime - s_flSteveSwingStart ) / kSteveSwingTime;
	if ( s_bSteveLeftHeld )
		return t - floorf( t );			// keeps swinging while breaking blocks
	return t >= 0.0f && t < 1.0f ? t : 0.0f;
}

// Metal cost of an item, or 0 for the weapons.
static int SteveItemCost( steve::HeldItem item )
{
	switch ( item )
	{
	case steve::HeldItem::Wool: return steve_cost_wool.GetInt();
	case steve::HeldItem::Rail:
	case steve::HeldItem::RailUp:
	case steve::HeldItem::RailDown: return steve_cost_rail.GetInt();
	case steve::HeldItem::Tnt: return steve_cost_tnt.GetInt();
	default: return 0;
	}
}

CON_COMMAND( steve_slot, "Select Steve's hotbar slot: steve_slot <1-6>" )
{
	if ( args.ArgC() < 2 )
		return;
	steve_selected_slot.SetValue( clamp( atoi( args.Arg( 1 ) ) - 1, 0, (int)STEVE_HOTBAR_COUNT - 1 ) );
	s_flSteveDrawStart = -1.0f;
	engine->ClientCmd( VarArgs( "steve_select %d\n", steve_selected_slot.GetInt() + 1 ) );

	// Switch TF2's active weapon too (the server does the same), so prediction agrees.
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	C_TFSteveWeapon *pWeapon = SteveHotbarWeapon( pPlayer, steve_selected_slot.GetInt() );
	if ( pPlayer && pWeapon && pPlayer->GetActiveWeapon() != pWeapon )
		::input->MakeWeaponSelection( pWeapon );
}

//-----------------------------------------------------------------------------
// Loadout. Steve's items are TF2 items (steve/steve_items.h) chosen on TF2's loadout
// screen. The SDK has no game coordinator to apply a change straight away, so when the
// screen closes after a change (CClassLoadoutPanel::RespawnPlayer) Steve's primary,
// secondary and melee item IDs go to the server, which equips them and resupplies a
// Steve standing in his respawn room (steve_loadout_changed, steve_weapons_server.cpp).
//-----------------------------------------------------------------------------
void SteveSendLoadoutToServer()
{
	if ( !engine->IsInGame() )
		return;
	const int iSlots[] = { LOADOUT_POSITION_PRIMARY, LOADOUT_POSITION_SECONDARY, LOADOUT_POSITION_MELEE };
	itemid_t ulItemIDs[ ARRAYSIZE( iSlots ) ];
	for ( int i = 0; i < ARRAYSIZE( iSlots ); ++i )
	{
		CEconItemView *pItem = TFInventoryManager()->GetItemInLoadoutForClass( TF_CLASS_STEVE, iSlots[i] );
		ulItemIDs[i] = ( pItem && pItem->IsValid() ) ? pItem->GetItemID() : 0;
	}
	engine->ClientCmd( CFmtStr( "steve_loadout_changed %llu %llu %llu\n", ulItemIDs[0], ulItemIDs[1], ulItemIDs[2] ) );
}

// Equips one of Steve's items as the loadout screen would, then tells the server. A stock item
// clears its slot back to the base item. Used by the autotest.
CON_COMMAND( steve_equip, "steve_equip <item definition index>: equip one of Steve's items (60000 bow, 60001 crossbow, 60002 ender pearl, 60010 TNT, 60011 fishing rod, 60012 fire charge)." )
{
	if ( args.ArgC() < 2 )
		return;
	const int iDefIndex = atoi( args.Arg( 1 ) );
	CTFItemDefinition *pDef = SteveFindItem( iDefIndex ) ? ItemSystem()->GetStaticDataForItemByDefIndex( iDefIndex ) : NULL;
	if ( !pDef )
	{
		Msg( "steve_equip: %d isn't one of Steve's items\n", iDefIndex );
		return;
	}
	const int iSlot = pDef->GetLoadoutSlot( TF_CLASS_STEVE );
	itemid_t ulItemID = SteveVirtualItemId( iDefIndex );
	if ( !TFInventoryManager()->GetLocalTFInventory() || !TFInventoryManager()->GetLocalTFInventory()->GetInventoryItemByItemID( ulItemID ) )
		ulItemID = INVALID_ITEM_ID;	// a stock item (or the inventory hasn't loaded): the base item
	// (Clearing a slot that already holds the stock item reports failure; that's fine.)
	if ( !TFInventoryManager()->EquipItemInLoadout( TF_CLASS_STEVE, iSlot, ulItemID ) && ulItemID != INVALID_ITEM_ID )
		Msg( "steve_equip: couldn't equip %d\n", iDefIndex );
	SteveSendLoadoutToServer();
}

CON_COMMAND( steve_cl_items, "Print Steve's item definitions, the local inventory's copies and his loadout (client)." )
{
	for ( int i = 0; i < SteveItemCount(); ++i )
	{
		const int iDef = SteveGetItem( i ).iDefIndex;
		CTFPlayerInventory *pInv = TFInventoryManager()->GetLocalTFInventory();
		CEconItemView *pOwned = pInv ? pInv->GetInventoryItemByItemID( SteveVirtualItemId( iDef ) ) : NULL;
		Msg( "steve_cl_items: def %d schema %s, owned copy %s\n", iDef,
			 ItemSystem()->GetStaticDataForItemByDefIndex( iDef ) ? "yes" : "NO", pOwned ? "yes" : "no" );
	}
	const int iSlots[] = { LOADOUT_POSITION_PRIMARY, LOADOUT_POSITION_SECONDARY, LOADOUT_POSITION_MELEE, LOADOUT_POSITION_BUILDING };
	for ( int i = 0; i < ARRAYSIZE( iSlots ); ++i )
	{
		CEconItemView *pItem = TFInventoryManager()->GetItemInLoadoutForClass( TF_CLASS_STEVE, iSlots[i] );
		Msg( "steve_cl_items: loadout slot %d: def %d\n", iSlots[i], pItem && pItem->IsValid() ? pItem->GetItemDefIndex() : -1 );
	}
}

CON_COMMAND( steve_use, "Place the item in Steve's selected hotbar slot." )
{
	switch ( SteveHeldItem() )
	{
	case steve::HeldItem::Wool: engine->ClientCmd( "steve_place wool\n" ); break;
	case steve::HeldItem::Rail: engine->ClientCmd( "steve_place rail\n" ); break;
	case steve::HeldItem::RailUp: engine->ClientCmd( "steve_place rail_up\n" ); break;
	case steve::HeldItem::RailDown: engine->ClientCmd( "steve_place rail_down\n" ); break;
	case steve::HeldItem::Tnt: engine->ClientCmd( "steve_place tnt\n" ); break;
	default: break;
	}
}

// How far up (in screen pixels) the bottom-of-screen objective UI must move to clear Steve's hotbar and
// hearts, or 0 when the local player isn't Steve. Uses the hotbar's Minecraft GUI scale (see Paint).
int SteveHudObjectiveOffset()
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !steve_hud.GetBool() && !( pPlayer && pPlayer->IsPlayerClass( TF_CLASS_STEVE ) ) )
		return 0;

	const int sw = ScreenWidth(), sh = ScreenHeight();
	int scale = 1;
	while ( sw / ( scale + 1 ) >= 320 && sh / ( scale + 1 ) >= 240 )
		++scale;

	// The hotbar is 22 px tall, the hearts' first row tops out 39 px up, and overheal adds a second row.
	return 50 * scale;
}

class CHudSteve : public CHudElement, public vgui::Panel
{
	DECLARE_CLASS_SIMPLE( CHudSteve, vgui::Panel );
public:
	CHudSteve( const char *pElementName )
		: CHudElement( pElementName ), BaseClass( NULL, "HudSteve" )
	{
		SetParent( g_pClientMode->GetViewport() );
		SetHiddenBits( HIDEHUD_HEALTH | HIDEHUD_PLAYERDEAD );
		m_iIcons = m_iWidgets = -1;
		for ( int i = 0; i < ARRAYSIZE( m_iItems ); ++i )
			m_iItems[i] = -1;
		m_iWoolTeam = -1;
		m_hFont = vgui::INVALID_FONT;
		m_iLastHealth = m_iDisplayHealth = 0;
		m_flLastHealthTime = 0;
		m_iHealthBlinkTime = 0;
	}

	virtual void ApplySchemeSettings( vgui::IScheme *pScheme ) OVERRIDE
	{
		BaseClass::ApplySchemeSettings( pScheme );
		SetPaintBackgroundEnabled( false );
		m_hFont = pScheme->GetFont( "HudFontSmall", true );
	}

	virtual bool ShouldDraw() OVERRIDE
	{
		C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
		return ( steve_hud.GetBool() || ( pPlayer && pPlayer->IsPlayerClass( TF_CLASS_STEVE ) ) ) && pPlayer && pPlayer->IsAlive() && CHudElement::ShouldDraw();
	}

	virtual void OnThink() OVERRIDE
	{
		SetBounds( 0, 0, ScreenWidth(), ScreenHeight() );
	}

	virtual void Paint() OVERRIDE
	{
		C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
		if ( !pPlayer )
			return;
		LoadTextures( pPlayer );

		// Minecraft's automatic GUI scale (Window.calculateScale).
		const int sw = ScreenWidth(), sh = ScreenHeight();
		int scale = 1;
		while ( sw / ( scale + 1 ) >= 320 && sh / ( scale + 1 ) >= 240 )
			++scale;
		const int w = sw / scale, h = sh / scale;

		// Minecraft's crosshair.
		DrawSprite( m_iIcons, scale, w / 2 - 7, h / 2 - 7, 0, 0, 15, 15 );

		// Hotbar
		const steve::hud::HotbarLayout bar = steve::hud::layoutHotbar( w, h, SteveHeldSlot() );
		DrawSprite( m_iWidgets, scale, bar.barX, bar.barY, 0, 0, 182, 22 );
		DrawSprite( m_iWidgets, scale, bar.selectorX, bar.selectorY, 0, 22, 24, 22 );
		const int metal = pPlayer->GetAmmoCount( TF_AMMO_METAL );
		for ( int s = 0; s < STEVE_HOTBAR_COUNT; ++s )
		{
			const steve::hud::HotbarSlot &slot = bar.slots[s];
			const steve::HeldItem item = SteveHotbarItem( s );
			const int iTexture = m_iItems[ (int)item ];
			if ( iTexture != -1 )
			{
				vgui::surface()->DrawSetColor( 255, 255, 255, 255 );
				vgui::surface()->DrawSetTexture( iTexture );
				if ( item == steve::HeldItem::RailUp || item == steve::HeldItem::RailDown )
					DrawSlantedIcon( slot.x, slot.y, scale, item == steve::HeldItem::RailUp );
				else
					vgui::surface()->DrawTexturedRect( slot.x * scale, slot.y * scale, ( slot.x + 16 ) * scale, ( slot.y + 16 ) * scale );
			}
			// ItemRenderer.renderGuiItemDecorations: the item cooldown (pearls, the rod, fire charges, spawn eggs).
			if ( s < 3 )
				DrawCooldown( slot.x, slot.y, scale, pPlayer->GetSteveCooldownFraction( s ) );
			// ItemRenderer.renderGuiItemDecorations: count at the bottom right, with a shadow.
			// The bow, crossbow, ender pearls and fireballs carry their own ammo; the sword and rod have no count;
			// the rest is bought with metal.
			int count;
			if ( item == steve::HeldItem::Bow )
				count = pPlayer->GetAmmoCount( TF_AMMO_PRIMARY );
			else if ( item == steve::HeldItem::Crossbow )
				count = pPlayer->GetAmmoCount( TF_AMMO_SECONDARY );
			else if ( item == steve::HeldItem::EnderPearl )
				count = pPlayer->GetAmmoCount( TF_AMMO_GRENADES1 );
			else if ( item == steve::HeldItem::FireCharge )
				count = pPlayer->GetAmmoCount( TF_AMMO_GRENADES2 );
			else if ( SteveItemCost( item ) > 0 )
				count = steve::hud::itemCountForMetal( metal, SteveItemCost( item ) );
			else
				continue;
			wchar_t text[16];
			V_snwprintf( text, ARRAYSIZE( text ), L"%d", count );
			int tw, th;
			vgui::surface()->GetTextSize( m_hFont, text, tw, th );
			const int tx = ( slot.x + 19 - 2 ) * scale - tw, ty = ( slot.y + 6 + 3 ) * scale + ( 9 * scale - th );
			vgui::surface()->DrawSetTextFont( m_hFont );
			vgui::surface()->DrawSetTextColor( 63, 63, 63, 255 );
			vgui::surface()->DrawSetTextPos( tx + scale, ty + scale );
			vgui::surface()->DrawPrintText( text, wcslen( text ) );
			vgui::surface()->DrawSetTextColor( count > 0 ? 255 : 255, count > 0 ? 255 : 85, count > 0 ? 255 : 85, 255 );
			vgui::surface()->DrawSetTextPos( tx, ty );
			vgui::surface()->DrawPrintText( text, wcslen( text ) );
		}

		// Every egg's cooldown, in a 4-wide grid of hotbar cells where the Engineer's building panels go
		// (CHudBuildingStatusContainer::RepositionObjectPanels). Rows overlap by a pixel to share a border.
		const int gx = (int)XRES( 9 ) / scale, gy = (int)YRES( 9 ) / scale;
		const int nMobs = (int)steve::MobType::Count, nRows = ( nMobs + 3 ) / 4;
		for ( int r = 0; r < nRows; ++r )
		{
			DrawSprite( m_iWidgets, scale, gx, gy + 21 * r, 0, 0, 81, 22 );		// the hotbar's first four cells
			DrawSprite( m_iWidgets, scale, gx + 81, gy + 21 * r, 181, 0, 1, 22 );	// and its right edge
		}
		for ( int i = 0; i < nMobs; ++i )
		{
			const int x = gx + 3 + 20 * ( i % 4 ), y = gy + 3 + 21 * ( i / 4 );
			const int iTexture = m_iItems[ (int)SteveEggItem( i ) ];
			if ( iTexture != -1 )
			{
				vgui::surface()->DrawSetColor( 255, 255, 255, 255 );
				vgui::surface()->DrawSetTexture( iTexture );
				vgui::surface()->DrawTexturedRect( x * scale, y * scale, ( x + 16 ) * scale, ( y + 16 ) * scale );
			}
			DrawCooldown( x, y, scale, pPlayer->GetSteveCooldownFraction( 3 + i ) );
		}

		// Hearts, with overheal as golden absorption hearts.
		steve::hud::HealthState state;
		state.current = steve::hud::fromTf2Health( pPlayer->GetHealth(), pPlayer->GetMaxHealth() );
		state.tickCount = (int)( gpGlobals->curtime / STEVE_TICK_INTERVAL );
		UpdateBlink( state );
		const std::vector< steve::hud::HeartIcon > hearts = steve::hud::layoutHealth( w, h, state );
		// Minecraft overlaps hearts by a pixel (8 px steps for 9 px sprites), so the neighbours share an outline.
		for ( size_t i = 0; i < hearts.size(); ++i )
			DrawSprite( m_iIcons, scale, hearts[i].x, hearts[i].y, hearts[i].u, hearts[i].v, 9, 9 );
	}

private:
	// ItemRenderer.renderGuiItemDecorations' cooldown over the 16x16 icon at (x, y).
	static void DrawCooldown( int x, int y, int scale, float flFraction )
	{
		const steve::hud::CooldownRect cd = steve::hud::cooldownOverlay( x, y, flFraction );
		if ( cd.h <= 0 )
			return;
		vgui::surface()->DrawSetColor( 255, 255, 255, 127 );
		vgui::surface()->DrawFilledRect( cd.x * scale, cd.y * scale, ( cd.x + cd.w ) * scale, ( cd.y + cd.h ) * scale );
	}

	// ForgeIngameGui.renderHealth's blink when health changes.
	void UpdateBlink( steve::hud::HealthState &state )
	{
		const int health = state.current.health;
		const float now = gpGlobals->realtime;
		if ( health < m_iLastHealth )
		{
			m_flLastHealthTime = now;
			m_iHealthBlinkTime = state.tickCount + 20;
		}
		else if ( health > m_iLastHealth )
		{
			m_flLastHealthTime = now;
			m_iHealthBlinkTime = state.tickCount + 10;
		}
		if ( now - m_flLastHealthTime > 1.0f )
		{
			m_iDisplayHealth = health;
			m_flLastHealthTime = now;
		}
		m_iLastHealth = health;
		state.displayHealth = m_iDisplayHealth;
		state.highlight = m_iHealthBlinkTime > state.tickCount && ( m_iHealthBlinkTime - state.tickCount ) / 3 % 2 == 1;
	}

	void DrawSprite( int texture, int scale, int x, int y, int u, int v, int sw, int sh )
	{
		if ( texture == -1 )
			return;
		vgui::surface()->DrawSetColor( 255, 255, 255, 255 );
		vgui::surface()->DrawSetTexture( texture );
		vgui::surface()->DrawTexturedSubRect( x * scale, y * scale, ( x + sw ) * scale, ( y + sh ) * scale,
											  ( u + 0.1f ) / 256.0f, ( v + 0.1f ) / 256.0f, ( u + sw - 0.45f ) / 256.0f, ( v + sh - 0.45f ) / 256.0f );
	}

	int LoadTexture( const char *pszMaterial )
	{
		int id = vgui::surface()->DrawGetTextureId( pszMaterial );
		if ( id == -1 )
		{
			id = vgui::surface()->CreateNewTextureID();
			vgui::surface()->DrawSetTextureFile( id, pszMaterial, true, false );
		}
		return id;
	}

	// The rail sprite (its rails run up the icon) turned 45 degrees: clockwise for up-rails, so the track
	// climbs from left to right, counter-clockwise for down-rails. Shrunk so the corners stay in the slot.
	static void DrawSlantedIcon( int x, int y, int scale, bool bUp )
	{
		const float flHalf = 8.0f * 0.8f * scale;
		const float cx = ( x + 8 ) * scale, cy = ( y + 8 ) * scale;
		const float flAngle = bUp ? M_PI_F * 0.25f : -M_PI_F * 0.25f;	// screen y points down, so positive is clockwise
		const float c = cosf( flAngle ), s = sinf( flAngle );
		static const float kCorners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
		vgui::Vertex_t verts[4];
		for ( int i = 0; i < 4; ++i )
		{
			const float dx = kCorners[i][0] * flHalf, dy = kCorners[i][1] * flHalf;
			verts[i].Init( Vector2D( cx + dx * c - dy * s, cy + dx * s + dy * c ),
						   Vector2D( ( kCorners[i][0] + 1 ) * 0.5f, ( kCorners[i][1] + 1 ) * 0.5f ) );
		}
		vgui::surface()->DrawTexturedPolygon( 4, verts );
	}

	void LoadTextures( C_TFPlayer *pPlayer )
	{
		if ( m_iIcons == -1 )
			m_iIcons = LoadTexture( "vgui/steve/icons" );
		if ( m_iWidgets == -1 )
			m_iWidgets = LoadTexture( "vgui/steve/widgets" );
		// Icons by steve::HeldItem. Wool and the fire charge show the player's team colour.
		const int iTeam = pPlayer->GetTeamNumber();
		const char *pszWool = iTeam == TF_TEAM_BLUE ? "vgui/steve/items/blue_wool" : "vgui/steve/items/red_wool";
		const char *pszFireCharge = iTeam == TF_TEAM_BLUE ? "vgui/steve/items/fire_charge_blu" : "vgui/steve/items/fire_charge_red";
		const char *pszItems[kNumItems] = { pszWool, "vgui/steve/items/rail", "vgui/steve/items/tnt_side",
											"vgui/steve/items/flint_and_steel", "vgui/steve/items/minecart",
											"vgui/steve/items/sword", "vgui/steve/items/bow", "vgui/steve/items/crossbow",
											"vgui/steve/items/fishing_rod", "vgui/steve/items/rail", "vgui/steve/items/rail",
											"vgui/steve/items/ender_pearl", pszFireCharge,
											"vgui/steve/items/zombie_spawn_egg", "vgui/steve/items/ravager_spawn_egg",
											"vgui/steve/items/skeleton_spawn_egg", "vgui/steve/items/wither_skeleton_spawn_egg",
											"vgui/steve/items/creeper_spawn_egg", "vgui/steve/items/vindicator_spawn_egg",
											"vgui/steve/items/ghast_spawn_egg", "vgui/steve/items/wither_summon" };
		for ( int i = 0; i < kNumItems; ++i )
		{
			const bool bWool = i == (int)steve::HeldItem::Wool || i == (int)steve::HeldItem::FireCharge;	// team-coloured
			if ( m_iItems[i] == -1 || ( bWool && iTeam != m_iWoolTeam ) )
				m_iItems[i] = LoadTexture( pszItems[i] );
		}
		m_iWoolTeam = iTeam;
	}

	static const int kNumItems = steve::kHeldItemCount;
	int m_iIcons, m_iWidgets;
	int m_iItems[kNumItems];
	int m_iWoolTeam;
	vgui::HFont m_hFont;
	int m_iLastHealth, m_iDisplayHealth, m_iHealthBlinkTime;
	float m_flLastHealthTime;
};

DECLARE_HUDELEMENT( CHudSteve );


//-----------------------------------------------------------------------------
// Loads the mod's language file so the Steve class name and strings resolve.
//-----------------------------------------------------------------------------
class CSteveLocalization : public CAutoGameSystem
{
public:
	CSteveLocalization() : CAutoGameSystem( "CSteveLocalization" ) {}
	virtual bool Init()
	{
		g_pVGuiLocalize->AddFile( "resource/mod_tf_english.txt", "GAME", true );
		return true;
	}
};
static CSteveLocalization s_SteveLocalization;


//-----------------------------------------------------------------------------
// Steve's controls (called from ClientModeTFNormal::HudElementKeyInput):
// left click breaks blocks, right click places or uses, 1-9 and the wheel select a slot.
// Returns true when the key was used.
//-----------------------------------------------------------------------------
bool SteveHandlesKeyInput( int down, ButtonCode_t keynum, const char *pszCurrentBinding )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
		return false;

	if ( keynum >= KEY_1 && keynum <= KEY_9 )
	{
		// 1-8 are the hotbar; 9 is empty.
		const int iSlot = (int)( keynum - KEY_1 ) + 1;
		if ( down && iSlot <= STEVE_HOTBAR_COUNT )
			engine->ClientCmd( VarArgs( "steve_slot %d\n", iSlot ) );
		return true;
	}
	if ( keynum == MOUSE_WHEEL_UP || keynum == MOUSE_WHEEL_DOWN )
	{
		if ( down )
			engine->ClientCmd( VarArgs( "steve_slot %d\n", ( SteveHeldSlot() + ( keynum == MOUSE_WHEEL_UP ? STEVE_HOTBAR_COUNT - 1 : 1 ) ) % STEVE_HOTBAR_COUNT + 1 ) );
		return true;
	}
	// Minecraft's controls: left click breaks blocks (or swings the sword), right click places or uses.
	if ( keynum == MOUSE_LEFT )
	{
		s_bSteveLeftHeld = down != 0;
		if ( down )
			s_flSteveSwingStart = gpGlobals->curtime;
		engine->ClientCmd( down ? "+steve_primary\n" : "-steve_primary\n" );
		return true;
	}
	if ( keynum == MOUSE_RIGHT )
	{
		// Placing and casting swing the arm; drawing a bow does not.
		const bool bDrawn = SteveItemIsDrawn( SteveHeldItem() );
		if ( down && !bDrawn )
			s_flSteveSwingStart = gpGlobals->curtime;
		if ( bDrawn )
			s_flSteveDrawStart = down ? gpGlobals->curtime : -1.0f;
		engine->ClientCmd( down ? "+steve_secondary\n" : "-steve_secondary\n" );
		return true;
	}
	return false;
}

//-----------------------------------------------------------------------------
// SteveHandlesKeyInput ignores the mouse while Steve is dead, so a button released then would
// never send its "-steve_*" and the held state (and the bow draw) would carry into the next life.
// When Steve stops being alive, let go of both buttons here.
//-----------------------------------------------------------------------------
class CSteveInputReset : public CAutoGameSystemPerFrame
{
public:
	CSteveInputReset() : CAutoGameSystemPerFrame( "CSteveInputReset" ), m_bWasLive( false ) {}
	virtual void Update( float frametime ) OVERRIDE
	{
		C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
		const bool bLive = pPlayer && pPlayer->IsAlive() && pPlayer->IsPlayerClass( TF_CLASS_STEVE );
		if ( m_bWasLive && !bLive )
		{
			s_bSteveLeftHeld = false;
			s_flSteveDrawStart = -1.0f;
			engine->ClientCmd( "-steve_primary\n" );
			engine->ClientCmd( "-steve_secondary\n" );
		}
		m_bWasLive = bLive;
	}
private:
	bool m_bWasLive;
};
static CSteveInputReset s_SteveInputReset;
