//========= Steve (TF2 Realms) ================================================
//
// Account skins: a Crafter whose TF2 name is a Minecraft username is drawn with that account's skin.
// Every client fetches the skins itself, over Steam's HTTP interface, one request at a time:
//
//   name    -> uuid    steve_skin_lookup_url + name          {"id": "<32 hex>", "name": ...}
//   uuid    -> skin    steve_skin_profile_url + uuid         {"properties": [{"name": "textures", "value": <base64>}]}
//   skin    -> png     the textures.minecraft.net url inside that value, and its "model": "slim" flag
//
// The result is cached in minecraft_skins/ for a day. Nothing here is verified: anyone can pick a TF2 name
// to get that account's skin, which is why it is cosmetic only. steve_account_skins 0 stops all requests.
//
// SteveSkin_Get() returns the material to draw a player with, or NULL (default skin) until it is ready.
//
//=============================================================================
#include "cbase.h"
#include "c_tf_player.h"
#include "filesystem.h"
#include "imageutils.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/itexture.h"
#include "bitmap/imageformat.h"
#include "vtf/vtf.h"
#include "materialsystem/MaterialSystemUtil.h"
#include "steam/steam_api.h"
#include <time.h>
#include <map>
#include <string>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

ConVar steve_account_skins( "steve_account_skins", "1", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
	"Show Crafters whose name is a Minecraft username in that account's skin. Contacts Mojang's servers: 0 turns it off." );
ConVar steve_skin_lookup_url( "steve_skin_lookup_url", "https://api.minecraftservices.com/minecraft/profile/lookup/name/", FCVAR_NONE,
	"Mojang's name to UUID lookup; the name is appended." );
ConVar steve_skin_profile_url( "steve_skin_profile_url", "https://sessionserver.mojang.com/session/minecraft/profile/", FCVAR_NONE,
	"Mojang's UUID to profile (skin) lookup; the UUID is appended." );

static const int kSkinSize = 64;
static const int kMaxBody = 1024 * 1024;
static const float kRetrySeconds = 300.0f;
static const time_t kCacheSeconds = 24 * 60 * 60;

//-----------------------------------------------------------------------------
// Parsing helpers
//-----------------------------------------------------------------------------

static bool SteveIsDigit( char c ) { return c >= '0' && c <= '9'; }
static bool SteveIsHex( char c ) { return SteveIsDigit( c ) || ( c >= 'a' && c <= 'f' ) || ( c >= 'A' && c <= 'F' ); }
static bool SteveIsAlnum( char c ) { return SteveIsDigit( c ) || ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ); }

// steve_skin_name "default" keeps the original Steve skin even if your TF2 name is a Minecraft username.
#define STEVE_SKIN_DEFAULT "default"

// Sent to the server, which tells everyone else. Empty means the TF2 name.
ConVar steve_skin_name( "steve_skin_name", "", FCVAR_USERINFO | FCVAR_ARCHIVE, "Minecraft username to take your Crafter skin from, if it differs from your TF2 name. \"default\" is the original Steve skin; empty uses your TF2 name." );

// Minecraft usernames: 3 to 16 of letters, digits and underscores.
bool SteveValidMinecraftName( const char *psz )
{
	const int n = V_strlen( psz );
	if ( n < 3 || n > 16 )
		return false;
	for ( int i = 0; i < n; ++i )
		if ( !SteveIsAlnum( psz[i] ) && psz[i] != '_' )
			return false;
	return true;
}

// The string value of the first "key": "value" at or after pszFrom (no escape handling: none are needed here).
static const char *SteveJsonString( const char *pszFrom, const char *pszKey, char *pszOut, int nOut )
{
	const char *p = V_strstr( pszFrom, CFmtStr( "\"%s\"", pszKey ) );
	if ( !p )
		return NULL;
	p += V_strlen( pszKey ) + 2;
	while ( *p == ' ' || *p == ':' || *p == '\t' || *p == '\r' || *p == '\n' )
		++p;
	if ( *p != '"' )
		return NULL;
	++p;
	const char *pEnd = V_strstr( p, "\"" );
	if ( !pEnd || pEnd - p >= nOut )
		return NULL;
	V_strncpy( pszOut, p, pEnd - p + 1 );
	return pEnd;
}

static int SteveBase64Decode( const char *psz, unsigned char *pOut, int nOut )
{
	int n = 0, bits = 0;
	unsigned int acc = 0;
	for ( ; *psz && *psz != '='; ++psz )
	{
		int v;
		if ( *psz >= 'A' && *psz <= 'Z' ) v = *psz - 'A';
		else if ( *psz >= 'a' && *psz <= 'z' ) v = *psz - 'a' + 26;
		else if ( *psz >= '0' && *psz <= '9' ) v = *psz - '0' + 52;
		else if ( *psz == '+' || *psz == '-' ) v = 62;
		else if ( *psz == '/' || *psz == '_' ) v = 63;
		else return -1;
		acc = ( acc << 6 ) | v;
		bits += 6;
		if ( bits >= 8 )
		{
			bits -= 8;
			if ( n >= nOut )
				return -1;
			pOut[n++] = ( acc >> bits ) & 255;
		}
	}
	return n;
}

// A skin as DownloadImageBuffer.process makes it: legacy 64x32 skins are expanded to 64x64 (the left arm and leg
// are the mirrored right ones), and the parts of the first layer that must be opaque are made so.
static void SteveProcessSkin( unsigned char *pDst, const unsigned char *pSrc, int nHeight )
{
	V_memset( pDst, 0, kSkinSize * kSkinSize * 4 );
	V_memcpy( pDst, pSrc, kSkinSize * nHeight * 4 );
	auto px = [&]( int x, int y ) { return pDst + ( y * kSkinSize + x ) * 4; };
	auto setNoAlpha = [&]( int x0, int y0, int x1, int y1 ) {
		for ( int x = x0; x < x1; ++x )
			for ( int y = y0; y < y1; ++y )
				px( x, y )[3] = 255;
	};
	if ( nHeight == 32 )
	{
		static const int s_Copies[12][6] = {
			{ 4, 16, 16, 32, 4, 4 }, { 8, 16, 16, 32, 4, 4 }, { 0, 20, 24, 32, 4, 12 }, { 4, 20, 16, 32, 4, 12 },
			{ 8, 20, 8, 32, 4, 12 }, { 12, 20, 16, 32, 4, 12 }, { 44, 16, -8, 32, 4, 4 }, { 48, 16, -8, 32, 4, 4 },
			{ 40, 20, 0, 32, 4, 12 }, { 44, 20, -8, 32, 4, 12 }, { 48, 20, -16, 32, 4, 12 }, { 52, 20, -8, 32, 4, 12 } };
		for ( const int *c : s_Copies )	// NativeImage.copyRect(x, y, xOffset, yOffset, w, h, mirrorX)
			for ( int i = 0; i < c[5]; ++i )
				for ( int j = 0; j < c[4]; ++j )
					V_memcpy( px( c[0] + c[2] + ( c[4] - 1 - j ), c[1] + c[3] + i ), px( c[0] + j, c[1] + i ), 4 );
	}
	setNoAlpha( 0, 0, 32, 16 );
	if ( nHeight == 32 )
	{
		// doLegacyTransparencyHack: a fully opaque hat area means "no hat" in the oldest skins.
		bool bTransparent = false;
		for ( int x = 32; x < 64 && !bTransparent; ++x )
			for ( int y = 0; y < 32 && !bTransparent; ++y )
				bTransparent = px( x, y )[3] < 128;
		if ( !bTransparent )
			for ( int x = 32; x < 64; ++x )
				for ( int y = 0; y < 32; ++y )
					px( x, y )[3] = 0;
	}
	setNoAlpha( 0, 16, 64, 32 );
	setNoAlpha( 16, 48, 48, 64 );
}

// A 64x64 or 64x32 png as a processed 64x64 RGBA skin. False if it is not a skin.
static bool SteveDecodeSkin( CUtlBuffer &png, unsigned char *pSkin )
{
	int w = 0, h = 0;
	ConversionErrorType err;
	unsigned char *pRgba = ImgUtl_ReadPNGAsRGBAFromBuffer( png, w, h, err );
	if ( !pRgba )
		return false;
	const bool bOk = w == kSkinSize && ( h == kSkinSize || h == kSkinSize / 2 );
	if ( bOk )
		SteveProcessSkin( pSkin, pRgba, h );
	MemAlloc_Free( pRgba );
	return bOk;
}

// For the title screen: a skin png in the game's files (the default Steve's, from the asset extractor) as 64x64 RGBA.
bool SteveSkin_ReadFile( const char *pszPath, unsigned char *pSkin )
{
	CUtlBuffer png;
	return g_pFullFileSystem->ReadFile( pszPath, "GAME", png ) && SteveDecodeSkin( png, pSkin );
}

//-----------------------------------------------------------------------------
// The skin as a texture
//-----------------------------------------------------------------------------
class CSteveSkinRegenerator : public ITextureRegenerator
{
public:
	CSteveSkinRegenerator( const unsigned char *pPixels ) { V_memcpy( m_Pixels, pPixels, sizeof( m_Pixels ) ); }
	virtual void RegenerateTextureBits( ITexture *pTexture, IVTFTexture *pVTFTexture, Rect_t *pRect ) OVERRIDE
	{
		// The decoded png is R,G,B,A but this texture reads B,G,R,A: without the swap skins come out with red and blue exchanged.
		unsigned char *pDst = pVTFTexture->ImageData( 0, 0, 0 );
		for ( int i = 0; i < kSkinSize * kSkinSize; ++i )
		{
			pDst[i * 4 + 0] = m_Pixels[i * 4 + 2];
			pDst[i * 4 + 1] = m_Pixels[i * 4 + 1];
			pDst[i * 4 + 2] = m_Pixels[i * 4 + 0];
			pDst[i * 4 + 3] = m_Pixels[i * 4 + 3];
		}
	}
	virtual void Release() OVERRIDE { delete this; }
private:
	unsigned char m_Pixels[kSkinSize * kSkinSize * 4];
};

class CSteveSkin
{
public:
	enum State_t { PENDING, LOOKUP, PROFILE, DOWNLOAD, READY, FAILED };

	CSteveSkin( const char *pszName ) : m_Name( pszName ), m_State( PENDING ), m_bSlim( false ), m_flRetryAt( 0.0f ), m_hRequest( INVALID_HTTPREQUEST_HANDLE )
	{
		m_szUuid[0] = '\0';
	}
	~CSteveSkin() { m_Call.Cancel(); }

	// The material to draw with, or NULL; starts (or restarts) the fetch when it is this skin's turn.
	IMaterial *Get( bool &bSlim )
	{
		if ( m_State == FAILED && gpGlobals->realtime >= m_flRetryAt )
			m_State = PENDING;
		if ( m_State == PENDING && !s_bBusy )
			Start();
		bSlim = m_bSlim;
		return m_State == READY ? (IMaterial *)m_Material : NULL;
	}

	// The processed 64x64 RGBA skin and a number that is new each time a skin is made (the title screen's render cache key).
	const unsigned char *Pixels() const { return m_Pixels; }
	int Serial() const { return m_nSerial; }

	const char *Status() const
	{
		static const char *s_Names[] = { "waiting", "looking up the account", "looking up the skin", "downloading", "ready", "failed" };
		return CFmtStr( "%s%s%s", s_Names[m_State], m_State == FAILED ? ": " : "", m_State == FAILED ? m_szWhy : "" );
	}

private:
	void Fail( const char *pszWhy )
	{
		V_strncpy( m_szWhy, pszWhy, sizeof( m_szWhy ) );
		DevMsg( "steve: no skin for %s: %s\n", m_Name.Get(), pszWhy );
		m_State = FAILED;
		m_flRetryAt = gpGlobals->realtime + kRetrySeconds;
		s_bBusy = false;
	}

	CUtlString CachePath( const char *pszExt ) const { return CUtlString( CFmtStr( "minecraft_skins/%s.%s", m_Name.Get(), pszExt ) ); }

	void Start()
	{
		if ( LoadFromCache() )
			return;
		if ( !SteamHTTP() )
			return;	// Steam isn't up yet; try again next frame
		m_State = LOOKUP;
		s_bBusy = true;
		if ( !Request( CFmtStr( "%s%s", steve_skin_lookup_url.GetString(), m_Name.Get() ) ) )
			Fail( "could not start the request" );
	}

	bool Request( const char *pszUrl )
	{
		m_hRequest = SteamHTTP()->CreateHTTPRequest( k_EHTTPMethodGET, pszUrl );
		if ( m_hRequest == INVALID_HTTPREQUEST_HANDLE )
			return false;
		SteamHTTP()->SetHTTPRequestNetworkActivityTimeout( m_hRequest, 15 );
		SteamAPICall_t hCall;
		if ( !SteamHTTP()->SendHTTPRequest( m_hRequest, &hCall ) )
		{
			SteamHTTP()->ReleaseHTTPRequest( m_hRequest );
			m_hRequest = INVALID_HTTPREQUEST_HANDLE;
			return false;
		}
		m_Call.Set( hCall, this, &CSteveSkin::OnHTTP );
		return true;
	}

	void OnHTTP( HTTPRequestCompleted_t *pInfo, bool bIOFailure )
	{
		CUtlMemory< char > body;
		bool bOk = !bIOFailure && pInfo->m_bRequestSuccessful && pInfo->m_eStatusCode == k_EHTTPStatusCode200OK &&
				   pInfo->m_unBodySize > 0 && pInfo->m_unBodySize <= kMaxBody;
		if ( bOk )
		{
			body.EnsureCapacity( pInfo->m_unBodySize + 1 );
			bOk = SteamHTTP()->GetHTTPResponseBodyData( pInfo->m_hRequest, (uint8 *)body.Base(), pInfo->m_unBodySize );
			body[ pInfo->m_unBodySize ] = '\0';
		}
		const int nStatus = bIOFailure ? 0 : (int)pInfo->m_eStatusCode;
		SteamHTTP()->ReleaseHTTPRequest( pInfo->m_hRequest );
		m_hRequest = INVALID_HTTPREQUEST_HANDLE;
		if ( !bOk )
		{
			Fail( CFmtStr( "request failed (HTTP %d)", nStatus ) );
			return;
		}

		char sz[2048];
		if ( m_State == LOOKUP )
		{
			if ( !SteveJsonString( body.Base(), "id", m_szUuid, sizeof( m_szUuid ) ) || V_strlen( m_szUuid ) != 32 )
				return Fail( "no such account" );
			for ( const char *p = m_szUuid; *p; ++p )
				if ( !SteveIsHex( *p ) )
					return Fail( "bad uuid" );
			m_State = PROFILE;
			if ( !Request( CFmtStr( "%s%s", steve_skin_profile_url.GetString(), m_szUuid ) ) )
				Fail( "could not start the request" );
		}
		else if ( m_State == PROFILE )
		{
			// properties[name == "textures"].value is base64 of {"textures": {"SKIN": {"url": ..., "metadata": {"model": "slim"}}}}
			static char s_szValue[8192];
			if ( !SteveJsonString( body.Base(), "value", s_szValue, sizeof( s_szValue ) ) )
				return Fail( "no textures property" );
			unsigned char decoded[6144];
			const int n = SteveBase64Decode( s_szValue, decoded, sizeof( decoded ) - 1 );
			if ( n <= 0 )
				return Fail( "bad textures property" );
			decoded[n] = '\0';
			const char *pSkin = V_strstr( (const char *)decoded, "\"SKIN\"" );
			if ( !pSkin )
				return Fail( "this account has no custom skin" );
			const char *pCape = V_strstr( pSkin, "\"CAPE\"" );
			const char *pModel = V_strstr( pSkin, "\"slim\"" );
			m_bSlim = pModel && ( !pCape || pModel < pCape );
			if ( !SteveJsonString( pSkin, "url", sz, sizeof( sz ) ) )
				return Fail( "no skin url" );
			// Only Mojang's texture server, and only a hash after it.
			const char *pszHash = StringAfterPrefix( sz, "http://textures.minecraft.net/texture/" );
			if ( !pszHash )
				pszHash = StringAfterPrefix( sz, "https://textures.minecraft.net/texture/" );
			if ( !pszHash || !*pszHash || V_strlen( pszHash ) > 80 )
				return Fail( "unexpected skin url" );
			for ( const char *p = pszHash; *p; ++p )
				if ( !SteveIsHex( *p ) )
					return Fail( "unexpected skin url" );
			m_State = DOWNLOAD;
			if ( !Request( CFmtStr( "https://textures.minecraft.net/texture/%s", pszHash ) ) )
				Fail( "could not start the request" );
		}
		else if ( m_State == DOWNLOAD )
		{
			CUtlBuffer png( 0, pInfo->m_unBodySize );
			png.Put( body.Base(), pInfo->m_unBodySize );
			if ( !MakeTexture( png ) )
				return Fail( "not a 64x64 or 64x32 png" );
			// Cache it, with the model, so the next session doesn't ask Mojang again.
			g_pFullFileSystem->CreateDirHierarchy( "minecraft_skins", "MOD" );
			g_pFullFileSystem->WriteFile( CachePath( "png" ), "MOD", png );
			CUtlBuffer meta( 0, 0, CUtlBuffer::TEXT_BUFFER );
			meta.Printf( "slim %d\n", m_bSlim ? 1 : 0 );
			g_pFullFileSystem->WriteFile( CachePath( "txt" ), "MOD", meta );
			s_bBusy = false;
		}
	}

	bool LoadFromCache()
	{
		const long nTime = g_pFullFileSystem->GetFileTime( CachePath( "png" ), "MOD" );
		if ( nTime <= 0 || time( NULL ) - nTime > kCacheSeconds )
			return false;
		CUtlBuffer png, meta( 0, 0, CUtlBuffer::TEXT_BUFFER );
		if ( !g_pFullFileSystem->ReadFile( CachePath( "png" ), "MOD", png ) || !g_pFullFileSystem->ReadFile( CachePath( "txt" ), "MOD", meta ) )
			return false;
		meta.PutChar( '\0' );
		m_bSlim = V_strstr( (const char *)meta.Base(), "slim 1" ) != NULL;
		return MakeTexture( png );
	}

	// Decodes the png into a procedural texture and a material for it. False if it is not a skin.
	bool MakeTexture( CUtlBuffer &png )
	{
		unsigned char skin[kSkinSize * kSkinSize * 4];
		if ( !SteveDecodeSkin( png, skin ) )
			return false;

		const CFmtStr texName( "steve_skin_%s", m_Name.Get() );
		ITexture *pTexture = materials->CreateProceduralTexture( texName, TEXTURE_GROUP_MODEL, kSkinSize, kSkinSize, IMAGE_FORMAT_RGBA8888,
			TEXTUREFLAGS_POINTSAMPLE | TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NOLOD | TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT );
		if ( !pTexture )
			return false;
		V_memcpy( m_Pixels, skin, sizeof( m_Pixels ) );
		m_nSerial = ++s_nSerials;
		pTexture->SetTextureRegenerator( new CSteveSkinRegenerator( skin ) );
		pTexture->Download();
		m_Texture.Init( pTexture );

		KeyValues *pKV = new KeyValues( "UnlitGeneric" );
		pKV->SetString( "$basetexture", texName );
		pKV->SetInt( "$alphatest", 1 );
		pKV->SetInt( "$nocull", 1 );
		pKV->SetInt( "$vertexcolor", 1 );
		IMaterial *pMaterial = materials->CreateMaterial( CFmtStr( "steve_skin_mat_%s", m_Name.Get() ), pKV );
		if ( !pMaterial )
			return false;
		m_Material.Init( pMaterial );
		m_State = READY;
		return true;
	}

	CUtlString m_Name;
	char m_szWhy[128] = "";	// why the last attempt failed (steve_skin_status)
	State_t m_State;
	bool m_bSlim;
	float m_flRetryAt;
	unsigned char m_Pixels[kSkinSize * kSkinSize * 4];
	int m_nSerial = 0;
	char m_szUuid[40];
	HTTPRequestHandle m_hRequest;
	CCallResult< CSteveSkin, HTTPRequestCompleted_t > m_Call;
	CTextureReference m_Texture;
	CMaterialReference m_Material;

public:
	static bool s_bBusy;	// one request in flight at a time: Mojang rate-limits these lookups
	static int s_nSerials;
};
bool CSteveSkin::s_bBusy = false;
int CSteveSkin::s_nSerials = 0;

class CSteveSkins : public CAutoGameSystem
{
public:
	CSteveSkins() : CAutoGameSystem( "CSteveSkins" ) {}
	virtual void Shutdown() OVERRIDE
	{
		for ( auto &it : m_Skins )
			delete it.second;
		m_Skins.clear();
		CSteveSkin::s_bBusy = false;
	}
	std::map< std::string, CSteveSkin * > m_Skins;
};
static CSteveSkins s_SteveSkins;

// The skin for a Minecraft username, or NULL if account skins are off, the name is not a username, or it is "default".
static CSteveSkin *SteveSkinFor( const char *pszName )
{
	if ( !steve_account_skins.GetBool() || !materials )
		return NULL;
	if ( !pszName || !SteveValidMinecraftName( pszName ) || !V_stricmp( pszName, STEVE_SKIN_DEFAULT ) )
		return NULL;
	std::string key( pszName );
	for ( char &c : key )
		c = (char)( c >= 'A' && c <= 'Z' ? c + 32 : c );
	CSteveSkin *&pSkin = s_SteveSkins.m_Skins[key];
	if ( !pSkin )
		pSkin = new CSteveSkin( key.c_str() );
	return pSkin;
}

// The skin material for this player (his TF2 name is the Minecraft username), or NULL for the default skin.
IMaterial *SteveSkin_Get( C_TFPlayer *pPlayer, bool &bSlim )
{
	bSlim = false;
	CSteveSkin *pSkin = SteveSkinFor( pPlayer->GetSteveSkinName()[0] ? pPlayer->GetSteveSkinName() : pPlayer->GetPlayerName() );
	return pSkin ? pSkin->Get( bSlim ) : NULL;
}

// The skin for the local player's settings (steve_skin_name, else the TF2 name), which needs no player entity:
// the loadout screen uses it so it still shows your skin after you leave a server.
IMaterial *SteveSkin_GetLocal( bool &bSlim )
{
	bSlim = false;
	const char *pszName = steve_skin_name.GetString();
	if ( !pszName[0] )
		pszName = ConVarRef( "name" ).GetString();
	CSteveSkin *pSkin = SteveSkinFor( pszName );
	return pSkin ? pSkin->Get( bSlim ) : NULL;
}

// For the title screen: a loaded skin's 64x64 RGBA pixels and its serial (0 while it loads or if there is none).
// The serial changes only when a different skin is made, so callers can redo work only then.
int SteveSkin_GetPixels( const char *pszName, const unsigned char *&pPixels, bool &bSlim )
{
	CSteveSkin *pSkin = SteveSkinFor( pszName );
	if ( !pSkin || !pSkin->Get( bSlim ) )
		return 0;
	pPixels = pSkin->Pixels();
	return pSkin->Serial();
}

CON_COMMAND( steve_skin_status, "Show which skin each Crafter is using and how loading it is going." )
{
	Msg( "steve_account_skins %d, steve_skin_name \"%s\"\n", steve_account_skins.GetInt(), steve_skin_name.GetString() );
	for ( int i = 1; i <= gpGlobals->maxClients; ++i )
	{
		C_TFPlayer *pPlayer = ToTFPlayer( UTIL_PlayerByIndex( i ) );
		if ( !pPlayer || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
			continue;
		const char *pszName = pPlayer->GetSteveSkinName()[0] ? pPlayer->GetSteveSkinName() : pPlayer->GetPlayerName();
		std::string key( pszName );
		for ( char &c : key )
			c = (char)( c >= 'A' && c <= 'Z' ? c + 32 : c );
		auto it = s_SteveSkins.m_Skins.find( key );
		Msg( "  #%d %s: skin name \"%s\" (%s) -> %s\n", i, pPlayer->GetPlayerName(), pszName,
			 pPlayer->GetSteveSkinName()[0] ? "from steve_skin_name" : "from the TF2 name",
			 !SteveValidMinecraftName( pszName ) ? "not a valid Minecraft name" : it == s_SteveSkins.m_Skins.end() ? "not requested yet" : it->second->Status() );
	}
}
