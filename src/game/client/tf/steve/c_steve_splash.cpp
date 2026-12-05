//========= Steve (TF2 Realms) ================================================
//
// The title screen's splash text, drawn as Minecraft's MainMenuScreen does: yellow (0xFFFF00) in Minecraft's
// font with a shadow, tilted 20 degrees up to the right, pulsing once a second and scaled so long texts fit.
// One line is picked at random from scripts/steve_splashes.txt each time the menu is built.
//
//=============================================================================
#include "cbase.h"
#include "filesystem.h"
#include "tier0/valve_minmax_off.h"
#include "steve/hud.h"
#include "tier0/valve_minmax_on.h"
#include <vgui/ISurface.h>
#include <vgui_controls/Panel.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

class CSteveSplash : public vgui::Panel
{
	DECLARE_CLASS_SIMPLE( CSteveSplash, vgui::Panel );
public:
	CSteveSplash( vgui::Panel *pParent ) : BaseClass( pParent, "SteveSplash" )
	{
		m_iFont = -1;
		m_szText[0] = '\0';
		for ( int i = 0; i < 256; ++i )
			m_Advances[i] = 6;
		SetProportional( true );
		SetPaintBackgroundEnabled( false );
		PickText();
	}

	virtual void Paint() OVERRIDE
	{
		if ( !m_szText[0] )
			return;
		if ( m_iFont == -1 )
		{
			m_iFont = vgui::surface()->CreateNewTextureID();
			vgui::surface()->DrawSetTextureFile( m_iFont, "vgui/steve/font_ascii", true, false );
			LoadFontWidths();
		}

		// MainMenuScreen.render: centred on the panel, 1.8 +- 0.1 pulsing, shrunk to 100 / (width + 32).
		const int w = steve::hud::textWidth( m_szText, m_Advances );
		const float flPulse = 1.8f - fabsf( sinf( ( (int)( Plat_FloatTime() * 1000.0 ) % 1000 ) / 1000.0f * 2.0f * M_PI_F ) * 0.1f );
		// One Minecraft GUI pixel is a 480p-proportional unit, the same unit the logo is laid out in.
		const float flScale = flPulse * 100.0f / ( w + 32 ) * ( ScreenHeight() / 480.0f );
		int pw, ph;
		GetSize( pw, ph );

		DrawText( pw * 0.5f, ph * 0.5f, flScale, w, 1.0f, 0x3F3F00 );	// the shadow, one GUI pixel down and right
		DrawText( pw * 0.5f, ph * 0.5f, flScale, w, 0.0f, 0xFFFF00 );
	}

private:
	// Glyphs as quads turned -20 degrees about (cx, cy); the text is centred with its top 8 above the centre.
	void DrawText( float cx, float cy, float flScale, int w, float flOffset, int rgb )
	{
		const float c = cosf( DEG2RAD( 20.0f ) ), s = sinf( DEG2RAD( 20.0f ) );
		vgui::surface()->DrawSetColor( ( rgb >> 16 ) & 255, ( rgb >> 8 ) & 255, rgb & 255, 255 );
		vgui::surface()->DrawSetTexture( m_iFont );
		float gx = -w * 0.5f + flOffset;
		for ( const char *p = m_szText; *p; ++p )
		{
			const unsigned char ch = (unsigned char)*p;
			if ( ch != ' ' )
			{
				const float u = ( ch % 16 ) * 16 / 256.0f, v = ( ch / 16 ) * 16 / 256.0f;
				static const float kCorner[4][2] = { { 0, 0 }, { 8, 0 }, { 8, 8 }, { 0, 8 } };
				vgui::Vertex_t verts[4];
				for ( int i = 0; i < 4; ++i )
				{
					const float lx = ( gx + kCorner[i][0] ) * flScale, ly = ( -8.0f + flOffset + kCorner[i][1] ) * flScale;
					verts[i].Init( Vector2D( cx + lx * c + ly * s, cy - lx * s + ly * c ),
								   Vector2D( ( u * 256 + kCorner[i][0] ) / 256.0f, ( v * 256 + kCorner[i][1] ) / 256.0f ) );
				}
				vgui::surface()->DrawTexturedPolygon( 4, verts );
			}
			gx += m_Advances[ch];
		}
	}

	// scripts/steve_splashes.txt: one splash per line, ASCII (the font sheet is).
	void PickText()
	{
		CUtlBuffer buf( 0, 0, CUtlBuffer::TEXT_BUFFER );
		if ( !filesystem->ReadFile( "scripts/steve_splashes.txt", "GAME", buf ) )
			return;
		buf.PutChar( '\0' );
		CUtlVector<char *> lines;
		V_SplitString( (const char *)buf.Base(), "\n", lines );
		CUtlVector<const char *> usable;
		FOR_EACH_VEC( lines, i )
		{
			V_StripTrailingWhitespace( lines[i] );
			if ( lines[i][0] )
				usable.AddToTail( lines[i] );
		}
		if ( usable.Count() )
		{
			const char *pszPick = usable[RandomInt( 0, usable.Count() - 1 )];
			int n = 0;
			for ( ; *pszPick && n < (int)sizeof( m_szText ) - 1; ++pszPick )
				m_szText[n++] = (unsigned char)*pszPick < 128 ? *pszPick : '?';
			m_szText[n] = '\0';
		}
		lines.PurgeAndDeleteElements();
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
	char m_szText[128];
	unsigned char m_Advances[256];
};

// Called by the main menu (tf_hud_mainmenuoverride.cpp), which owns the panel.
vgui::Panel *Steve_CreateSplash( vgui::Panel *pParent )
{
	return new CSteveSplash( pParent );
}
