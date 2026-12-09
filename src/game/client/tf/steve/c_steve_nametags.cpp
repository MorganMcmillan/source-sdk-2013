//========= Steve (TF2 Realms) ================================================
//
// Name tags over Crafters, as Minecraft draws them (EntityRenderer.renderLivingLabel): the name in Minecraft's
// font on a quarter-opaque black box, half a block above the head, a constant size in the world so it shrinks
// with distance, and not drawn past 64 blocks or on your own player. Differences: the tag is in the player's
// team colour, can't be seen through walls or blocks, and a crouching player keeps his.
//
//=============================================================================
#include "cbase.h"
#include "c_tf_player.h"
#include "cdll_util.h"
#include "hudelement.h"
#include "iclientmode.h"
#include "input.h"
#include "filesystem.h"
#include "steve/steve_grid.h"
#include "steve/steve_shared.h"

bool SteveDrawnAsSteve( C_TFPlayer *pPlayer );	// c_steve_grid.cpp
bool SteveViewFrozen();	// viewrender.cpp
#include "tier0/valve_minmax_off.h"
#include "steve/hud.h"
#include "tier0/valve_minmax_on.h"
#include <vgui/ISurface.h>
#include <vgui_controls/Panel.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

ConVar steve_nametags( "steve_nametags", "1", FCVAR_ARCHIVE, "Show name tags over Crafters." );

class CHudSteveNametags : public CHudElement, public vgui::Panel
{
	DECLARE_CLASS_SIMPLE( CHudSteveNametags, vgui::Panel );
public:
	CHudSteveNametags( const char *pElementName ) : CHudElement( pElementName ), BaseClass( NULL, "HudSteveNametags" )
	{
		SetParent( g_pClientMode->GetViewport() );
		m_iFont = -1;
		for ( int i = 0; i < 256; ++i )
			m_Advances[i] = 6;
	}

	virtual void ApplySchemeSettings( vgui::IScheme *pScheme ) OVERRIDE
	{
		BaseClass::ApplySchemeSettings( pScheme );
		SetPaintBackgroundEnabled( false );
	}

	virtual bool ShouldDraw() OVERRIDE
	{
		return steve_nametags.GetBool() && C_TFPlayer::GetLocalTFPlayer() && CHudElement::ShouldDraw();
	}

	virtual void OnThink() OVERRIDE { SetBounds( 0, 0, ScreenWidth(), ScreenHeight() ); }

	virtual void Paint() OVERRIDE
	{
		C_TFPlayer *pLocal = C_TFPlayer::GetLocalTFPlayer();
		if ( !pLocal )
			return;
		if ( m_iFont == -1 )
		{
			m_iFont = vgui::surface()->CreateNewTextureID();
			vgui::surface()->DrawSetTextureFile( m_iFont, "vgui/steve/font_ascii", true, false );
			LoadFontWidths();
		}
		// During the killcam freezeframe the world is a snapshot, so replay last frame's tags instead of re-projecting.
		const bool bFrozen = SteveViewFrozen();
		if ( !bFrozen )
			m_Tags.RemoveAll();
		const Vector eye = pLocal->EyePosition();
		for ( int i = 1; !bFrozen && i <= gpGlobals->maxClients; ++i )
		{
			C_TFPlayer *pPlayer = ToTFPlayer( UTIL_PlayerByIndex( i ) );
			if ( !pPlayer || pPlayer == pLocal || !pPlayer->IsAlive() || pPlayer->IsDormant() || !SteveDrawnAsSteve( pPlayer ) )
				continue;
			int iTeam = pPlayer->GetTeamNumber();
			const char *pszName = pPlayer->GetPlayerName();
			if ( !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
			{
				// A Spy disguised as Steve wears his disguise's name and team.
				C_TFPlayer *pTarget = pPlayer->m_Shared.GetDisguiseTarget();
				if ( !pTarget )
					continue;
				iTeam = pPlayer->m_Shared.GetDisguiseTeam();
				pszName = pTarget->GetPlayerName();
			}
			if ( iTeam != TF_TEAM_RED && iTeam != TF_TEAM_BLUE )
				continue;
			DrawTag( pLocal, eye, pPlayer, pszName, iTeam == TF_TEAM_RED ? 0xFF5555 : 0x5555FF );	// Minecraft's light red and blue
		}
	}

private:
	struct Tag { int x, y, rgb; float flScale; char szName[64]; };
	CUtlVector<Tag> m_Tags;

	void DrawTag( C_TFPlayer *pLocal, const Vector &eye, C_TFPlayer *pPlayer, const char *pszName, int rgb )
	{
		// EntityRenderer.renderLivingLabel: half a block above the entity, within 64 blocks. Steve's standing
		// height (1.8 blocks), also for a Spy disguised as him, whose hull is the Spy's.
		const Vector pos = pPlayer->GetRenderOrigin() + Vector( 0, 0, 2.3f * STEVE_BLOCK_HU );
		if ( ( pos - eye ).LengthSqr() > Sqr( 64.0f * STEVE_BLOCK_HU ) )
			return;

		// Unlike Minecraft's, not through walls or blocks.
		trace_t tr;
		UTIL_TraceLine( eye, pos, MASK_OPAQUE, pLocal, COLLISION_GROUP_NONE, &tr );
		if ( tr.fraction < 1.0f )
			return;
		if ( CSteveGrid *pGrid = CSteveGrid::Get() )
			if ( !pGrid->TraceBlocks( eye, pos ).miss )
				return;

		// A font pixel is 1/40 of a block in the world (the 0.025 scale), so project 8 of them to find the size on screen.
		int x, y, x2, y2;
		if ( !GetVectorInScreenSpace( pos, x, y ) ||
			 !GetVectorInScreenSpace( pos + Vector( 0, 0, 8.0f * STEVE_BLOCK_HU * 0.025f ), x2, y2 ) )
			return;
		const float flScale = ( y - y2 ) / 8.0f;	// screen pixels per font pixel
		if ( flScale < 0.2f )
			return;

		char szName[64];
		int n = 0;
		for ( const char *p = pszName; *p && n < 32; ++p )
			szName[n++] = (unsigned char)*p < 128 ? *p : '?';	// the font sheet is ASCII
		szName[n] = '\0';
		Tag &t = m_Tags[m_Tags.AddToTail()];
		t.x = x; t.y = y; t.flScale = flScale; t.rgb = rgb;
		V_strncpy( t.szName, szName, sizeof( t.szName ) );
	}

	void PaintTag( const Tag &t )
	{
		const int x = t.x, y = t.y, rgb = t.rgb;
		const float flScale = t.flScale;
		const char *szName = t.szName;
		const int w = steve::hud::textWidth( szName, m_Advances );

		// The box: one font pixel around the text, 8 high, a quarter opaque black. The tag sits on `pos`.
		const float x0 = x - w * 0.5f * flScale, y0 = y - 8.0f * flScale;
		vgui::surface()->DrawSetColor( 0, 0, 0, 64 );
		vgui::surface()->DrawFilledRect( x0 - flScale, y0 - flScale, x0 + ( w + 1 ) * flScale, y0 + 8.0f * flScale );
		vgui::surface()->DrawSetColor( ( rgb >> 16 ) & 255, ( rgb >> 8 ) & 255, rgb & 255, 255 );
		vgui::surface()->DrawSetTexture( m_iFont );
		float gx = 0.0f;
		for ( const char *p = szName; *p; ++p )
		{
			const unsigned char c = (unsigned char)*p;
			if ( c != ' ' )
			{
				const float u = ( c % 16 ) * 16 / 256.0f, v = ( c / 16 ) * 16 / 256.0f;
				vgui::surface()->DrawTexturedSubRect( x0 + gx * flScale, y0, x0 + ( gx + 8 ) * flScale, y0 + 8.0f * flScale,
													  u, v, u + 8 / 256.0f, v + 8 / 256.0f );
			}
			gx += m_Advances[c];
		}
	}

	// scripts/steve_font_widths.txt: 256 glyph advances written by the asset extractor (as the HUD reads them).
	void LoadFontWidths()
	{
		CUtlBuffer buf( 0, 0, CUtlBuffer::TEXT_BUFFER );
		if ( !filesystem->ReadFile( "scripts/steve_font_widths.txt", "GAME", buf ) )
			return;
		buf.PutChar( '\0' );
		const char *p = (const char *)buf.Base();
		for ( int i = 0; i < 256 && p && *p; ++i )
			m_Advances[i] = (unsigned char)strtol( p, (char **)&p, 10 );
	}

	int m_iFont;
	unsigned char m_Advances[256];
};

DECLARE_HUDELEMENT( CHudSteveNametags );

// F2: first person -> third person from behind -> third person from the front (Minecraft's F5).
// Uses the same camera as the `thirdperson` command; front is cam_idealyaw 180 (c_maxyaw/c_minyaw allow it).
void CAM_ToThirdPerson( void );
void CAM_ToFirstPerson( void );

CON_COMMAND( steve_cycle_view, "Cycle first person, third person back, third person front." )
{
	ConVarRef yaw( "cam_idealyaw" );
	if ( !::input->CAM_IsThirdPerson() )
	{
		yaw.SetValue( 0 );
		CAM_ToThirdPerson();
	}
	else if ( fabsf( yaw.GetFloat() ) < 90.0f )
		yaw.SetValue( 180 );
	else
	{
		yaw.SetValue( 0 );
		CAM_ToFirstPerson();
	}
}
