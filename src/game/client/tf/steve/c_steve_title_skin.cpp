//========= Steve (TF2 Realms) ================================================
//
// The title screen's character art made from your own Minecraft skin: the skin that c_steve_skins.cpp loads
// for steve_skin_name (or your TF2 name) drawn as an isometric figure facing down-left, the same picture
// tools/render_steve_iso.py bakes for Red and Blu Steve. It is a software renderer (textured boxes, a z-buffer)
// that runs once per new skin: the result is cached in a texture until SteveSkin_GetPixels reports another.
//
//=============================================================================
#include "cbase.h"
#include <vgui/ISurface.h>
#include <vgui/IImage.h>
#include <vgui_controls/ImagePanel.h>
#include "c_tf_player.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ConVar steve_skin_name;
int SteveSkin_GetPixels( const char *pszName, const unsigned char *&pPixels, bool &bSlim );	// c_steve_skins.cpp
bool SteveSkin_ReadFile( const char *pszPath, unsigned char *pSkin );
static const int kDefaultSerial = 1 << 30;	// beyond any account skin's serial

static const int kSize = 1024;	// the rendered square, in pixels

// World: X = Steve's left, Y = up, Z = his front. The camera sits at (+X, +Y, +Z).
static const Vector kScreenRight( 0.70710678f, 0, -0.70710678f );
static const Vector kScreenUp( -0.40824829f, 0.81649658f, -0.40824829f );
static const Vector kToCamera( 0.57735027f, 0.57735027f, 0.57735027f );

struct IsoPart_t { int u, v, w, h, d; float cx, cy, cz, grow; };

// Draws the skin's figure (64x64 RGBA, see SteveProcessSkin) centred in out (kSize x kSize RGBA), nearest-sampled,
// with a whole number of pixels per Minecraft unit so texels stay square.
// The figure's pixel bounds in the last render (inclusive).
static int s_FigLeft, s_FigRight, s_FigTop, s_FigBottom;

static void RenderIso( const unsigned char *pSkin, bool bSlim, unsigned char *pOut )
{
	const float flArm = bSlim ? 3.0f : 4.0f, flArmX = 4.0f + flArm * 0.5f;
	const IsoPart_t parts[] = {	// texture u, v, size w, h, d, centre x, y, z (feet at y = 0), inflation of the second layer
		{ 0, 16, 4, 12, 4, -2, 6, 0, 0 }, { 16, 48, 4, 12, 4, 2, 6, 0, 0 }, { 16, 16, 8, 12, 4, 0, 18, 0, 0 },
		{ 40, 16, (int)flArm, 12, 4, -flArmX, 18, 0, 0 }, { 32, 48, (int)flArm, 12, 4, flArmX, 18, 0, 0 }, { 0, 0, 8, 8, 8, 0, 28, 0, 0 },
		{ 0, 32, 4, 12, 4, -2, 6, 0, 0.5f }, { 0, 48, 4, 12, 4, 2, 6, 0, 0.5f }, { 16, 32, 8, 12, 4, 0, 18, 0, 0.5f },
		{ 40, 32, (int)flArm, 12, 4, -flArmX, 18, 0, 0.5f }, { 48, 48, (int)flArm, 12, 4, flArmX, 18, 0, 0.5f }, { 32, 0, 8, 8, 8, 0, 28, 0, 0.5f },
	};
	static const float kShade[3] = { 0.86f, 0.7f, 1.0f };	// front, left, top

	// The figure's screen bounds (units) with a 1 unit margin, from its bounding box corners.
	float x0 = FLT_MAX, x1 = -FLT_MAX, y0 = FLT_MAX, y1 = -FLT_MAX;
	for ( int i = 0; i < 8; ++i )
	{
		const Vector p( i & 1 ? 8 : -8, i & 2 ? 36 : 0, i & 4 ? 4 : -4 );
		x0 = MIN( x0, p.Dot( kScreenRight ) ); x1 = MAX( x1, p.Dot( kScreenRight ) );
		y0 = MIN( y0, p.Dot( kScreenUp ) ); y1 = MAX( y1, p.Dot( kScreenUp ) );
	}
	x0 -= 1; x1 += 1; y0 -= 1; y1 += 1;
	const int scale = MAX( 1, (int)( kSize * 0.95f / MAX( x1 - x0, y1 - y0 ) ) );
	const int offX = ( kSize - (int)( ( x1 - x0 ) * scale ) ) / 2, offY = ( kSize - (int)( ( y1 - y0 ) * scale ) ) / 2;

	static float s_Depth[kSize * kSize];
	for ( float &d : s_Depth )
		d = -FLT_MAX;
	V_memset( pOut, 0, kSize * kSize * 4 );
	s_FigLeft = s_FigTop = kSize;
	s_FigRight = s_FigBottom = 0;

	for ( const IsoPart_t &part : parts )
	{
		const Vector c( part.cx, part.cy, part.cz );
		const float hw = part.w * 0.5f + part.grow, hh = part.h * 0.5f + part.grow, hd = part.d * 0.5f + part.grow;
		// Each face: its texture box, its origin and its edges along increasing texture x and y.
		struct Face_t { int tu, tv, tw, th; Vector p0, ea, eb; } faces[3] = {
			{ part.u + part.d, part.v + part.d, part.w, part.h, c + Vector( -hw, hh, hd ), Vector( 2 * hw, 0, 0 ), Vector( 0, -2 * hh, 0 ) },
			{ part.u + part.d + part.w, part.v + part.d, part.d, part.h, c + Vector( hw, hh, hd ), Vector( 0, 0, -2 * hd ), Vector( 0, -2 * hh, 0 ) },
			{ part.u + part.d, part.v, part.w, part.d, c + Vector( -hw, hh, -hd ), Vector( 2 * hw, 0, 0 ), Vector( 0, 0, 2 * hd ) },
		};
		for ( int f = 0; f < 3; ++f )
		{
			const Face_t &face = faces[f];
			// Solve (X, Y) = P0 + a * A + b * B on screen.
			const float p0x = face.p0.Dot( kScreenRight ), p0y = face.p0.Dot( kScreenUp );
			const float ax = face.ea.Dot( kScreenRight ), ay = face.ea.Dot( kScreenUp );
			const float bx = face.eb.Dot( kScreenRight ), by = face.eb.Dot( kScreenUp );
			const float det = ax * by - ay * bx;
			if ( fabsf( det ) < 1e-6f )
				continue;	// edge on to the camera
			// Pixel bounds of the face's parallelogram.
			float fx0 = FLT_MAX, fx1 = -FLT_MAX, fy0 = FLT_MAX, fy1 = -FLT_MAX;
			for ( int k = 0; k < 4; ++k )
			{
				const float X = p0x + ( k & 1 ? ax : 0 ) + ( k & 2 ? bx : 0 ), Y = p0y + ( k & 1 ? ay : 0 ) + ( k & 2 ? by : 0 );
				fx0 = MIN( fx0, X ); fx1 = MAX( fx1, X ); fy0 = MIN( fy0, Y ); fy1 = MAX( fy1, Y );
			}
			const int ixMin = MAX( 0, (int)( ( fx0 - x0 ) * scale ) + offX - 1 ), ixMax = MIN( kSize - 1, (int)( ( fx1 - x0 ) * scale ) + offX + 1 );
			const int iyMin = MAX( 0, (int)( ( y1 - fy1 ) * scale ) + offY - 1 ), iyMax = MIN( kSize - 1, (int)( ( y1 - fy0 ) * scale ) + offY + 1 );
			for ( int iy = iyMin; iy <= iyMax; ++iy )
				for ( int ix = ixMin; ix <= ixMax; ++ix )
				{
					const float dx = x0 + ( ix + 0.5f - offX ) / scale - p0x, dy = y1 - ( iy + 0.5f - offY ) / scale - p0y;
					const float a = ( dx * by - dy * bx ) / det, b = ( ax * dy - ay * dx ) / det;
					if ( a < 0 || a >= 1 || b < 0 || b >= 1 )
						continue;
					const float flDepth = ( face.p0 + face.ea * a + face.eb * b ).Dot( kToCamera );
					const int idx = iy * kSize + ix;
					if ( flDepth <= s_Depth[idx] )
						continue;
					const int tx = face.tu + clamp( (int)( a * face.tw ), 0, face.tw - 1 );
					const int ty = face.tv + clamp( (int)( b * face.th ), 0, face.th - 1 );
					const unsigned char *pTexel = pSkin + ( ty * 64 + tx ) * 4;
					if ( pTexel[3] == 0 )
						continue;
					s_Depth[idx] = flDepth;
					s_FigLeft = MIN( s_FigLeft, ix ); s_FigRight = MAX( s_FigRight, ix );
					s_FigTop = MIN( s_FigTop, iy ); s_FigBottom = MAX( s_FigBottom, iy );
					for ( int ch = 0; ch < 3; ++ch )
						pOut[idx * 4 + ch] = (unsigned char)( pTexel[ch] * kShade[f] );
					pOut[idx * 4 + 3] = pTexel[3];
				}
		}
	}
}

// The render as a vgui image over the whole screen. The figure is drawn as tall as the screen with its head 25%
// down, so its bottom quarter runs off the bottom, and it is placed so the space between the friends list and the
// figure equals the space between the figure and the right edge of the screen.
class CSteveTitleImage : public vgui::IImage
{
public:
	virtual void Paint() OVERRIDE
	{
		const float flSize = (float)m_h / ( s_FigBottom + 1 - s_FigTop ) * kSize;	// the whole render's size on screen
		const float flFigW = ( s_FigRight + 1 - s_FigLeft ) * flSize / kSize;
		int nFriendsRight = 0, y = 0;
		if ( m_pFriends && m_pFriends->IsVisible() )
		{
			m_pFriends->LocalToScreen( nFriendsRight, y );
			nFriendsRight += m_pFriends->GetWide();
		}
		const float flLeft = nFriendsRight + ( m_w - nFriendsRight - flFigW ) * 0.5f;
		const int x = m_x + (int)( flLeft - s_FigLeft * flSize / kSize );
		y = m_y + (int)( m_h * 0.25f - s_FigTop * flSize / kSize );
		vgui::surface()->DrawSetColor( 255, 255, 255, 255 );
		vgui::surface()->DrawSetTexture( m_iTexture );
		vgui::surface()->DrawTexturedRect( x, y, x + (int)flSize, y + (int)flSize );
	}
	virtual void SetPos( int x, int y ) OVERRIDE { m_x = x; m_y = y; }
	virtual void GetContentSize( int &w, int &h ) OVERRIDE { w = h = kSize; }
	virtual void GetSize( int &w, int &h ) OVERRIDE { w = m_w; h = m_h; }
	virtual void SetSize( int w, int h ) OVERRIDE { m_w = w; m_h = h; }
	virtual void SetColor( Color ) OVERRIDE {}
	virtual bool Evict() OVERRIDE { return false; }
	virtual int GetNumFrames() OVERRIDE { return 0; }
	virtual void SetFrame( int ) OVERRIDE {}
	virtual vgui::HTexture GetID() OVERRIDE { return (vgui::HTexture)m_iTexture; }
	virtual void SetRotation( int ) OVERRIDE {}

	int m_iTexture = -1;
	vgui::Panel *m_pFriends = NULL;
	int m_x = 0, m_y = 0, m_w = kSize, m_h = kSize;
};
static CSteveTitleImage s_TitleImage;
static int s_iRenderedSerial = 0;

// The skin the title screen shows: steve_skin_name, else your TF2 name (the same rule as in game), else, while that
// loads or if there is none, the default Steve in a random team's colours (kept for the whole session).
static int TitleSkin( const unsigned char *&pPixels, bool &bSlim )
{
	const char *pszName = steve_skin_name.GetString();
	if ( !pszName[0] )
		pszName = ConVarRef( "name" ).GetString();
	if ( const int nSerial = SteveSkin_GetPixels( pszName, pPixels, bSlim ) )
		return nSerial;

	static unsigned char s_Default[64 * 64 * 4];
	static int s_nTeam = -1;	// 0 = blu, 1 = red; -2 if the file is missing
	if ( s_nTeam == -1 )
	{
		s_nTeam = RandomInt( 0, 1 );
		if ( !SteveSkin_ReadFile( s_nTeam ? "materials/vgui/steve/title_skin_red.png" : "materials/vgui/steve/title_skin_blu.png", s_Default ) )
			s_nTeam = -2;
	}
	bSlim = false;
	pPixels = s_Default;
	return s_nTeam < 0 ? 0 : kDefaultSerial + s_nTeam;
}

// A number that differs whenever the skin to show changes (0 when there is none): the main menu compares it each tick.
int SteveTitle_Serial()
{
	const unsigned char *pPixels;
	bool bSlim;
	return TitleSkin( pPixels, bSlim );
}

// Puts the render of the account skin on the panel, rendering only if the skin is new. False if there is no skin.
bool SteveTitle_SetImage( vgui::ImagePanel *pPanel )
{
	const unsigned char *pPixels;
	bool bSlim;
	const int nSerial = TitleSkin( pPixels, bSlim );
	if ( !nSerial )
		return false;
	if ( nSerial != s_iRenderedSerial )
	{
		static unsigned char s_Render[kSize * kSize * 4];
		RenderIso( pPixels, bSlim, s_Render );
		if ( s_TitleImage.m_iTexture == -1 )
			s_TitleImage.m_iTexture = vgui::surface()->CreateNewTextureID( true );
		vgui::surface()->DrawSetTextureRGBA( s_TitleImage.m_iTexture, s_Render, kSize, kSize, true, true );
		s_iRenderedSerial = nSerial;
	}
	// The layout's panel is smaller than the screen and clips what it draws, so cover the screen.
	pPanel->SetBounds( 0, 0, ScreenWidth(), ScreenHeight() );
	s_TitleImage.m_pFriends = pPanel->GetParent() ? pPanel->GetParent()->FindChildByName( "FriendsContainer", true ) : NULL;
	pPanel->SetImage( &s_TitleImage );
	return true;
}

//-----------------------------------------------------------------------------
// The in-game 2D class icon: the same isometric render of a player's account skin, cropped to the figure and
// fitted to the panel. Has its own texture and figure bounds so it never disturbs the title screen's.
//-----------------------------------------------------------------------------
class CSteveHudIcon : public vgui::IImage
{
public:
	virtual void Paint() OVERRIDE
	{
		const float flFigW = (float)( m_nRight + 1 - m_nLeft ), flFigH = (float)( m_nBottom + 1 - m_nTop );
		const float flFit = MIN( m_w / flFigW, m_h / flFigH );
		const int w = (int)( flFigW * flFit ), h = (int)( flFigH * flFit );
		const int x = m_x + ( m_w - w ) / 2, y = m_y + ( m_h - h ) / 2;
		vgui::surface()->DrawSetColor( 255, 255, 255, 255 );
		vgui::surface()->DrawSetTexture( m_iTexture );
		vgui::surface()->DrawTexturedSubRect( x, y, x + w, y + h, m_nLeft / (float)kSize, m_nTop / (float)kSize, ( m_nRight + 1 ) / (float)kSize, ( m_nBottom + 1 ) / (float)kSize );
	}
	virtual void SetPos( int x, int y ) OVERRIDE { m_x = x; m_y = y; }
	virtual void GetContentSize( int &w, int &h ) OVERRIDE { w = m_nRight + 1 - m_nLeft; h = m_nBottom + 1 - m_nTop; }
	virtual void GetSize( int &w, int &h ) OVERRIDE { w = m_w; h = m_h; }
	virtual void SetSize( int w, int h ) OVERRIDE { m_w = w; m_h = h; }
	virtual void SetColor( Color ) OVERRIDE {}
	virtual bool Evict() OVERRIDE { return false; }
	virtual int GetNumFrames() OVERRIDE { return 0; }
	virtual void SetFrame( int ) OVERRIDE {}
	virtual vgui::HTexture GetID() OVERRIDE { return (vgui::HTexture)m_iTexture; }
	virtual void SetRotation( int ) OVERRIDE {}

	int m_iTexture = -1, m_nSerial = 0;
	int m_nLeft = 0, m_nRight = 0, m_nTop = 0, m_nBottom = 0;
	int m_x = 0, m_y = 0, m_w = kSize, m_h = kSize;
};
static CSteveHudIcon s_HudIcon;

// The player's skin pixels and serial (0 while it loads or if there is none).
static int HudSkin( C_TFPlayer *pPlayer, const unsigned char *&pPixels, bool &bSlim )
{
	return SteveSkin_GetPixels( pPlayer->GetSteveSkinName()[0] ? pPlayer->GetSteveSkinName() : pPlayer->GetPlayerName(), pPixels, bSlim );
}

// Changes whenever the icon would (0: no account skin, keep the stock icon).
int SteveHud_Serial( C_TFPlayer *pPlayer )
{
	const unsigned char *pPixels;
	bool bSlim;
	return HudSkin( pPlayer, pPixels, bSlim );
}

// Puts the isometric render of the player's skin on the panel; false if there is no account skin.
bool SteveHud_SetImage( vgui::ImagePanel *pPanel, C_TFPlayer *pPlayer )
{
	const unsigned char *pPixels;
	bool bSlim;
	const int nSerial = HudSkin( pPlayer, pPixels, bSlim );
	if ( !nSerial )
		return false;
	if ( nSerial != s_HudIcon.m_nSerial )
	{
		static unsigned char s_Render[kSize * kSize * 4];
		const int nL = s_FigLeft, nR = s_FigRight, nT = s_FigTop, nB = s_FigBottom;	// the title screen's
		RenderIso( pPixels, bSlim, s_Render );
		s_HudIcon.m_nLeft = s_FigLeft; s_HudIcon.m_nRight = s_FigRight; s_HudIcon.m_nTop = s_FigTop; s_HudIcon.m_nBottom = s_FigBottom;
		s_FigLeft = nL; s_FigRight = nR; s_FigTop = nT; s_FigBottom = nB;
		if ( s_HudIcon.m_iTexture == -1 )
			s_HudIcon.m_iTexture = vgui::surface()->CreateNewTextureID( true );
		vgui::surface()->DrawSetTextureRGBA( s_HudIcon.m_iTexture, s_Render, kSize, kSize, true, true );
		s_HudIcon.m_nSerial = nSerial;
	}
	pPanel->SetShouldScaleImage( true );
	pPanel->SetImage( &s_HudIcon );
	return true;
}
