//========= Steve (TF2 Realms) ================================================
//
// CSteveGrid, client half: receives block changes, keeps per-section meshes
// (steve::buildSectionMesh), and draws the grid, fire, primed TNT and
// minecarts with the Minecraft models ported into steve_core.
//
//=============================================================================
#include "cbase.h"
#include <map>
#include "steve/steve_grid.h"
#include "steve/steve_entities.h"
#include "steve/steve_hull.h"
#include "c_user_message_register.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imesh.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/MaterialSystemUtil.h"
#include "KeyValues.h"
#include "fmtstr.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/itexture.h"
#include "tier1/utldict.h"
#include "cdll_int.h"
#include "c_tf_player.h"
#include "in_buttons.h"
#include "prediction.h"
#include "inetchannelinfo.h"
#include "engine/IEngineSound.h"
#include "tf_gamerules.h"
#include "steve/steve_items.h"
#include "steve/steve_shots.h"
#include "model_types.h"
#include "steve/tf_weapon_steve.h"
#include "GameEventListener.h"
#include "view.h"
#include "filesystem.h"
#include "SoundEmitterSystem/isoundemittersystembase.h"
#include "tier0/valve_minmax_off.h"
#include "steve/weapons.h"
#include "steve/mobs.h"
#include "tier0/valve_minmax_on.h"
#include "vgui/ISurface.h"
#include "VGuiMatSurface/IMatSystemSurface.h"
#include "vgui_controls/Panel.h"
#include <algorithm>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// Drawing helpers
//-----------------------------------------------------------------------------
struct SteveDrawQuad_t
{
	steve::Quad quad;
	color32 color;
};

static void SteveExplosionBounds( Vector &mins, Vector &maxs );	// the particles are drawn by the grid, so it must not be culled away from them
static bool SteveHasExplosions();

static IMaterial *SteveMaterial( steve::Texture texture, steve::DyeColor color )
{
	return materials->FindMaterial( SteveMaterialName( texture, color ), TEXTURE_GROUP_MODEL );
}

// Lit vertex colour: Minecraft's face shade times the map's lighting here.
static color32 SteveLitColor( const Vector &vecPos, float flShade, float flAlpha = 1.0f )
{
	Vector light = engine->GetLightForPoint( vecPos, true );
	color32 c;
	c.r = (byte)clamp( powf( light.x, 1.0f / 2.2f ) * flShade * 255.0f, 0.0f, 255.0f );
	c.g = (byte)clamp( powf( light.y, 1.0f / 2.2f ) * flShade * 255.0f, 0.0f, 255.0f );
	c.b = (byte)clamp( powf( light.z, 1.0f / 2.2f ) * flShade * 255.0f, 0.0f, 255.0f );
	c.a = (byte)clamp( flAlpha * 255.0f, 0.0f, 255.0f );
	return c;
}

static void SteveDrawBatch( IMatRenderContext *pRenderContext, IMaterial *pMaterial, const SteveDrawQuad_t *pQuads, int nQuads )
{
	if ( !pMaterial || nQuads <= 0 )
		return;
	pRenderContext->Bind( pMaterial );
	const int kMaxQuadsPerMesh = 8000;
	for ( int start = 0; start < nQuads; start += kMaxQuadsPerMesh )
	{
		const int count = MIN( kMaxQuadsPerMesh, nQuads - start );
		IMesh *pMesh = pRenderContext->GetDynamicMesh();
		CMeshBuilder meshBuilder;
		meshBuilder.Begin( pMesh, MATERIAL_QUADS, count );
		for ( int q = 0; q < count; ++q )
		{
			const SteveDrawQuad_t &dq = pQuads[ start + q ];
			// Minecraft's quads are counter-clockwise from the front (OpenGL); Source culls
			// clockwise-front faces, so emit the vertices in reverse order.
			static const int s_VertexOrder[4] = { 0, 3, 2, 1 };
			for ( int v = 0; v < 4; ++v )
			{
				const steve::MeshVertex &mv = dq.quad.v[ s_VertexOrder[v] ];
				meshBuilder.Position3fv( SteveToSource( mv.x, mv.y, mv.z ).Base() );
				meshBuilder.Color4ub( dq.color.r, dq.color.g, dq.color.b, dq.color.a );
				meshBuilder.TexCoord2f( 0, mv.u, mv.v );
				meshBuilder.AdvanceVertex();
			}
		}
		meshBuilder.End();
		pMesh->Draw();
	}
}

// A translucent copy of a model material, keyed by its texture: the originals alpha-test, so they ignore the
// vertex alpha a cloaking Spy disguised as Steve fades with.
static IMaterial *SteveFadeMaterial( IMaterial *pMaterial )
{
	static CUtlDict< IMaterial *, int > s_Fade;
	bool bFound = false;
	IMaterialVar *pVar = pMaterial->FindVar( "$basetexture", &bFound, false );
	if ( !bFound || !pVar->IsTexture() || !pVar->GetTextureValue() )
		return pMaterial;
	const char *pszTexture = pVar->GetTextureValue()->GetName();
	int i = s_Fade.Find( pszTexture );
	if ( i == s_Fade.InvalidIndex() )
	{
		KeyValues *pKV = new KeyValues( "UnlitGeneric" );
		pKV->SetString( "$basetexture", pszTexture );
		pKV->SetInt( "$translucent", 1 );
		pKV->SetInt( "$vertexalpha", 1 );
		pKV->SetInt( "$vertexcolor", 1 );
		pKV->SetInt( "$nocull", 1 );
		IMaterial *pFade = materials->CreateMaterial( CFmtStr( "steve_fade_%d", s_Fade.Count() ), pKV );
		if ( !pFade )
			return pMaterial;
		pFade->IncrementReferenceCount();
		i = s_Fade.Insert( pszTexture, pFade );
	}
	return s_Fade[i];
}

// Group quads by material and draw them. bHurt tints them red like LivingRenderer's hurt overlay.
static void SteveDrawQuads( const std::vector< steve::Quad > &quads, const Vector &vecLightPos, float flAlpha = 1.0f,
							IMaterial *pOverride = NULL, bool bHurt = false, IMaterial *pSkin = NULL )
{
	CMatRenderContextPtr pRenderContext( materials );
	CUtlVector< SteveDrawQuad_t > batch;
	CUtlVector< bool > done;
	done.SetCount( (int)quads.size() );
	for ( int i = 0; i < done.Count(); ++i )
		done[i] = false;
	for ( size_t i = 0; i < quads.size(); ++i )
	{
		if ( done[ (int)i ] )
			continue;
		batch.RemoveAll();
		for ( size_t j = i; j < quads.size(); ++j )
		{
			if ( done[ (int)j ] || quads[j].texture != quads[i].texture || quads[j].color != quads[i].color )
				continue;
			done[ (int)j ] = true;
			SteveDrawQuad_t dq;
			dq.quad = quads[j];
			dq.color = SteveLitColor( vecLightPos, quads[j].shade, flAlpha );
			if ( bHurt )
			{
				// LivingRenderer.setupOverlayColor: 30% red over the texture.
				dq.color.g = (byte)( dq.color.g * 0.55f );
				dq.color.b = (byte)( dq.color.b * 0.55f );
			}
			batch.AddToTail( dq );
		}
		// pSkin: an account skin for the player's own quads (Texture::Steve); his armour and item keep theirs.
		IMaterial *pMaterial = pOverride ? pOverride : ( pSkin && quads[i].texture == steve::Texture::Steve ) ? pSkin : SteveMaterial( quads[i].texture, quads[i].color );
		if ( pMaterial && !pOverride && flAlpha < 1.0f )
			pMaterial = SteveFadeMaterial( pMaterial );
		SteveDrawBatch( pRenderContext, pMaterial, batch.Base(), batch.Count() );
	}
}

//-----------------------------------------------------------------------------
// Grid
//-----------------------------------------------------------------------------
struct C_SteveGrid::RenderSection_t
{
	steve::BlockPos pos;
	struct Batch_t
	{
		IMaterial *pMaterial;
		CUtlVector< SteveDrawQuad_t > quads;
	};
	CUtlVector< Batch_t * > batches;
	~RenderSection_t() { batches.PurgeAndDeleteElements(); }
};

static void SteveClearBlockDamage();
static void SteveClientRefused();
static bool s_bWasRecordingDemo = false;

void C_SteveGrid::OnDataChanged( DataUpdateType_t updateType )
{
	BaseClass::OnDataChanged( updateType );
	if ( updateType == DATA_UPDATE_CREATED )
	{
		SteveClearBlockDamage();
		// The server only sends changes; ask for everything that's already built.
		engine->ClientCmd_Unrestricted( "steve_request_sync\n" );
		s_bWasRecordingDemo = engine->IsRecordingDemo();	// a recording already running captures the sync above
		SetNextClientThink( CLIENT_THINK_ALWAYS );
	}
}

void C_SteveGrid::UpdateOnRemove()
{
	m_RenderSections.PurgeAndDeleteElements();
	BaseClass::UpdateOnRemove();
}

void C_SteveGrid::ReceiveFragment( bf_read &msg )
{
	const bool bLast = msg.ReadByte() != 0;
	const int n = msg.ReadByte();
	for ( int i = 0; i < n && !msg.IsOverflowed(); ++i )
		m_Pending.AddToTail( (uint8)msg.ReadByte() );
	if ( !bLast )
		return;

	std::vector< uint8_t > bytes( m_Pending.Base(), m_Pending.Base() + m_Pending.Count() );
	m_Pending.RemoveAll();
	std::vector< steve::FireChange > fires;

	// Take back the predicted blocks, apply the server's, then put back the ones it didn't speak to. setBlockState
	// records only real changes, so a cell the server set shows up in the changes (even when it set what we
	// predicted), and that cell is the server's from now on. A section or a clear replaces whole parts of the grid
	// without recording changes (a join sync, which starts with a clear): the predictions are moot then.
	const bool bWholeGrid = !bytes.empty() && ( bytes[0] == (uint8_t)steve::net::MessageType::Section || bytes[0] == (uint8_t)steve::net::MessageType::Clear );
	std::vector< Predicted_t > predicted;
	predicted.swap( m_Predicted );
	if ( !bWholeGrid )
	{
		Grid().takeChanges();
		for ( size_t i = 0; i < predicted.size(); ++i )
			Grid().setBlockState( predicted[i].pos, predicted[i].before );
		Grid().takeChanges();
	}
	const bool bDecoded = steve::net::decodeMessage( bytes, Grid(), &fires );
	if ( !bWholeGrid && bDecoded )
	{
		const std::vector< steve::BlockChange > served = Grid().takeChanges();
		for ( size_t i = 0; i < predicted.size(); ++i )
		{
			bool bServed = false;
			for ( size_t j = 0; j < served.size() && !bServed; ++j )
				bServed = served[j].pos == predicted[i].pos;
			if ( bServed )
				continue;
			Grid().setBlockState( predicted[i].pos, predicted[i].predicted );
			m_Predicted.push_back( predicted[i] );
		}
		Grid().takeChanges();
	}
	if ( !bDecoded )
	{
		DevWarning( "Steve: bad grid message (%d bytes); requesting a full sync\n", (int)bytes.size() );
		engine->ClientCmd_Unrestricted( "steve_request_sync\n" );
		return;
	}
	for ( size_t i = 0; i < fires.size(); ++i )
	{
		for ( size_t j = 0; j < m_PredictedFires.size(); ++j )
		{
			if ( m_PredictedFires[j].pos == fires[i].pos )	// the server has spoken for it: lit, or put out
			{
				m_PredictedFires.erase( m_PredictedFires.begin() + j );
				break;
			}
		}
		const int idx = FindFire( fires[i].pos );
		if ( fires[i].lit && idx == -1 )
			m_Fires.AddToTail( fires[i] );
		else if ( !fires[i].lit && idx != -1 )
			m_Fires.FastRemove( idx );
		m_bFireDirty = true;
	}
}

int C_SteveGrid::FindFire( const steve::BlockPos &p ) const
{
	for ( int i = 0; i < m_Fires.Count(); ++i )
		if ( m_Fires[i].pos == p )
			return i;
	return -1;
}

bool C_SteveGrid::HasFire( const steve::BlockPos &p ) const
{
	return FindFire( p ) != -1;
}

void C_SteveGrid::PredictFire( const steve::FireChange &fire )
{
	if ( FindFire( fire.pos ) != -1 )
		return;
	INetChannelInfo *pNet = engine->GetNetChannelInfo();
	const float flRoundTrip = pNet ? pNet->GetLatency( FLOW_OUTGOING ) + pNet->GetLatency( FLOW_INCOMING ) : 0.0f;
	m_Fires.AddToTail( fire );
	m_bFireDirty = true;
	m_PredictedFires.push_back( { fire.pos, Plat_FloatTime() + flRoundTrip + 0.4 } );
}

void C_SteveGrid::PredictBlock( const steve::BlockPos &pos, steve::BlockState state )
{
	// Long enough for the round trip and the server's next think (blocks go out from GridThink, every tick).
	INetChannelInfo *pNet = engine->GetNetChannelInfo();
	const float flRoundTrip = pNet ? pNet->GetLatency( FLOW_OUTGOING ) + pNet->GetLatency( FLOW_INCOMING ) : 0.0f;
	const double flExpire = Plat_FloatTime() + flRoundTrip + 0.3f;	// real time: curtime in a predicted command runs ahead of the frame's
	bool bFound = false;
	for ( size_t i = 0; i < m_Predicted.size() && !bFound; ++i )
	{
		if ( m_Predicted[i].pos == pos )
		{
			m_Predicted[i].predicted = state;	// the original state stays, to go back to
			m_Predicted[i].flExpire = flExpire;
			bFound = true;
		}
	}
	if ( !bFound )
		m_Predicted.push_back( { pos, Grid().getBlockState( pos ), state, flExpire } );
	Grid().setBlockState( pos, state );
	ApplyDirty();
}

int C_SteveGrid::PredictedMetalSpend() const
{
	int nMetal = 0;
	for ( size_t i = 0; i < m_Predicted.size(); ++i )
		if ( !m_Predicted[i].predicted.isAir() && m_Predicted[i].before.isAir() )
			nMetal += Steve_CostOf( m_Predicted[i].predicted );
	return nMetal;
}

// Collision (for prediction) and meshes for whatever changed since the last call.
void C_SteveGrid::ApplyDirty()
{
	const std::vector< steve::BlockPos > dirty = Grid().takeDirtySections();
	if ( dirty.empty() )
		return;
	RebuildSections( dirty.data(), (int)dirty.size() );
	for ( size_t i = 0; i < dirty.size(); ++i )
		RebuildRenderSection( dirty[i] );
	m_bFireDirty = true;	// fire models depend on neighbouring blocks
	ClientLeafSystem()->RenderableChanged( RenderHandle() );
}

void C_SteveGrid::ClientThink()
{
	// Blocks arrive as user messages, not entity state, so a demo started mid-match has none of the
	// existing ones unless the server sends the whole grid again once recording begins.
	const bool bRecording = engine->IsRecordingDemo();
	if ( bRecording && !s_bWasRecordingDemo )
		engine->ClientCmd_Unrestricted( "steve_request_sync\n" );
	s_bWasRecordingDemo = bRecording;

	// A prediction the server never answered was refused (no-build zone, no metal, someone stepped in): undo it,
	// unless the cell has since been changed some other way.
	for ( size_t i = 0; i < m_Predicted.size(); )
	{
		const Predicted_t &p = m_Predicted[i];
		if ( Plat_FloatTime() < p.flExpire )
		{
			++i;
			continue;
		}
		if ( Grid().getBlockState( p.pos ) == p.predicted )
		{
			Grid().setBlockState( p.pos, p.before );
			if ( !p.predicted.isAir() && p.before.isAir() )
				SteveClientRefused();	// he was left out of the server's refusal, which he would have heard by now
		}
		m_Predicted.erase( m_Predicted.begin() + i );
	}
	// A fire nobody answered for wasn't lit.
	for ( size_t i = 0; i < m_PredictedFires.size(); )
	{
		if ( Plat_FloatTime() < m_PredictedFires[i].flExpire )
		{
			++i;
			continue;
		}
		const int idx = FindFire( m_PredictedFires[i].pos );
		if ( idx != -1 )
		{
			m_Fires.FastRemove( idx );
			m_bFireDirty = true;
		}
		m_PredictedFires.erase( m_PredictedFires.begin() + i );
	}
	Grid().takeChanges();	// the client doesn't forward changes
	ApplyDirty();
	if ( SteveHasExplosions() )
		ClientLeafSystem()->RenderableChanged( RenderHandle() );	// its bounds follow the particles
	if ( m_bFireDirty )
	{
		RebuildFireQuads();
		m_bFireDirty = false;
		ClientLeafSystem()->RenderableChanged( RenderHandle() );
	}
}

void C_SteveGrid::RebuildRenderSection( const steve::BlockPos &section )
{
	for ( int i = m_RenderSections.Count() - 1; i >= 0; --i )
	{
		if ( m_RenderSections[i]->pos == section )
		{
			delete m_RenderSections[i];
			m_RenderSections.FastRemove( i );
		}
	}
	const std::vector< steve::Quad > quads = steve::buildSectionMesh( Grid(), section );
	if ( quads.empty() )
		return;

	RenderSection_t *pSection = new RenderSection_t;
	pSection->pos = section;
	for ( size_t i = 0; i < quads.size(); ++i )
	{
		const steve::Quad &q = quads[i];
		IMaterial *pMaterial = SteveMaterial( q.texture, q.color );
		RenderSection_t::Batch_t *pBatch = NULL;
		for ( int b = 0; b < pSection->batches.Count() && !pBatch; ++b )
			if ( pSection->batches[b]->pMaterial == pMaterial )
				pBatch = pSection->batches[b];
		if ( !pBatch )
		{
			pBatch = new RenderSection_t::Batch_t;
			pBatch->pMaterial = pMaterial;
			pSection->batches.AddToTail( pBatch );
		}
		// Light sampled just outside the face, baked at build time.
		const steve::Vec3d faceCenter{ q.block.x + 0.5 + steve::stepX( q.face ) * 0.6, q.block.y + 0.5 + steve::stepY( q.face ) * 0.6,
									   q.block.z + 0.5 + steve::stepZ( q.face ) * 0.6 };
		SteveDrawQuad_t dq;
		dq.quad = q;
		dq.color = SteveLitColor( SteveToSource( faceCenter ), q.shade );
		pBatch->quads.AddToTail( dq );
	}
	m_RenderSections.AddToTail( pSection );
}

void C_SteveGrid::RebuildFireQuads()
{
	m_FireQuads.RemoveAll();
	std::vector< steve::Quad > quads;
	for ( int i = 0; i < m_Fires.Count(); ++i )
	{
		// Standing on something solid? (a full block, or the map)
		const steve::BlockPos &p = m_Fires[i].pos;
		bool bFloor = Grid().getBlockState( p.below() ).isFullBlock();
		if ( !bFloor )
		{
			const Vector bottom = SteveToSource( p.x + 0.5f, (float)p.y, p.z + 0.5f );
			trace_t tr;
			UTIL_TraceLine( bottom + Vector( 0, 0, 2 ), bottom - Vector( 0, 0, 4 ), MASK_SOLID_BRUSHONLY, NULL, COLLISION_GROUP_NONE, &tr );
			bFloor = tr.DidHit() && !tr.startsolid;
		}
		const size_t nFirst = quads.size();
		steve::appendFireQuads( Grid(), p, bFloor, quads, m_Fires[i].attach );
		const steve::DyeColor color = m_Fires[i].team == TF_TEAM_BLUE ? steve::DyeColor::Blue : m_Fires[i].team >= 0 ? steve::DyeColor::Red : steve::DyeColor::White;
		for ( size_t q = nFirst; q < quads.size(); ++q )
			quads[q].color = color;
	}
	for ( size_t i = 0; i < quads.size(); ++i )
		m_FireQuads.AddToTail( quads[i] );
}

static void SteveDrawRideGhost( C_SteveGrid *pGrid );
static void SteveDrawMiningCracks( C_SteveGrid *pGrid );
static void SteveDrawExplosions();
static void SteveDrawHits();
static void SteveHitBounds( Vector &mins, Vector &maxs );
static bool SteveHasHits();

int C_SteveGrid::DrawModel( int flags )
{
	CMatRenderContextPtr pRenderContext( materials );
	for ( int s = 0; s < m_RenderSections.Count(); ++s )
	{
		const RenderSection_t *pSection = m_RenderSections[s];
		for ( int b = 0; b < pSection->batches.Count(); ++b )
			SteveDrawBatch( pRenderContext, pSection->batches[b]->pMaterial, pSection->batches[b]->quads.Base(), pSection->batches[b]->quads.Count() );
	}
	if ( m_FireQuads.Count() )
	{
		// Fire is fullbright in Minecraft.
		CUtlVector< SteveDrawQuad_t > fire;
		for ( int i = 0; i < m_FireQuads.Count(); ++i )
		{
			SteveDrawQuad_t dq;
			dq.quad = m_FireQuads[i];
			dq.color.r = dq.color.g = dq.color.b = dq.color.a = 255;
			fire.AddToTail( dq );
		}
		static const steve::DyeColor s_Colors[3] = { steve::DyeColor::White, steve::DyeColor::Red, steve::DyeColor::Blue };
		for ( int c = 0; c < 3; ++c )
			for ( int t = 0; t < 2; ++t )
			{
				const steve::Texture tex = t ? steve::Texture::Fire1 : steve::Texture::Fire0;
				CUtlVector< SteveDrawQuad_t > batch;
				for ( int i = 0; i < fire.Count(); ++i )
					if ( fire[i].quad.texture == tex && fire[i].quad.color == s_Colors[c] )
						batch.AddToTail( fire[i] );
				SteveDrawBatch( pRenderContext, SteveMaterial( tex, s_Colors[c] ), batch.Base(), batch.Count() );
			}
	}
	SteveDrawRideGhost( this );
	SteveDrawMiningCracks( this );
	SteveDrawExplosions();
	SteveDrawHits();
	return 1;
}

void C_SteveGrid::GetRenderBounds( Vector &mins, Vector &maxs )
{
	mins.Init( FLT_MAX, FLT_MAX, FLT_MAX );
	maxs.Init( -FLT_MAX, -FLT_MAX, -FLT_MAX );
	for ( int s = 0; s < m_RenderSections.Count(); ++s )
	{
		const steve::BlockPos &p = m_RenderSections[s]->pos;
		steve::AABB box{ p.x * 16.0, p.y * 16.0, p.z * 16.0, p.x * 16.0 + 16, p.y * 16.0 + 17, p.z * 16.0 + 16 };
		Vector a, b;
		SteveBoxToSource( box, a, b );
		mins = mins.Min( a );
		maxs = maxs.Max( b );
	}
	for ( int i = 0; i < m_Fires.Count(); ++i )
	{
		const steve::BlockPos &p = m_Fires[i].pos;
		Vector a, b;
		SteveBoxToSource( steve::AABB{ (double)p.x - 1, (double)p.y, (double)p.z - 1, p.x + 2.0, p.y + 2.0, p.z + 2.0 }, a, b );
		mins = mins.Min( a );
		maxs = maxs.Max( b );
	}
	SteveExplosionBounds( mins, maxs );
	SteveHitBounds( mins, maxs );
	if ( mins.x > maxs.x )
	{
		mins.Init( -1, -1, -1 );
		maxs.Init( 1, 1, 1 );
	}
}

//-----------------------------------------------------------------------------
// Message hook
//-----------------------------------------------------------------------------
void __MsgFunc_SteveGrid( bf_read &msg )
{
	if ( C_SteveGrid::Get() )
		C_SteveGrid::Get()->ReceiveFragment( msg );
}
USER_MESSAGE_REGISTER( SteveGrid );

//-----------------------------------------------------------------------------
// Primed TNT (TNTRenderer)
//-----------------------------------------------------------------------------
static IMaterial *SteveFlashMaterial()
{
	static IMaterial *s_pFlash = NULL;
	if ( !s_pFlash )
	{
		KeyValues *pKV = new KeyValues( "UnlitGeneric" );
		pKV->SetString( "$basetexture", "vgui/white" );
		pKV->SetInt( "$vertexcolor", 1 );
		pKV->SetInt( "$vertexalpha", 1 );
		pKV->SetInt( "$additive", 1 );
		s_pFlash = materials->CreateMaterial( "__steve_tnt_flash", pKV );
		if ( s_pFlash )
			s_pFlash->IncrementReferenceCount();
	}
	return s_pFlash;
}

void SteveTntArrived( C_BaseEntity *pTnt );

void C_SteveTntEntity::OnDataChanged( DataUpdateType_t updateType )
{
	BaseClass::OnDataChanged( updateType );
	if ( updateType == DATA_UPDATE_CREATED )
		SteveTntArrived( this );
	// The entity now moves every frame, so OnDataChanged fires constantly: only a new fuse value is a new tick.
	if ( m_iFuse != m_iLastFuse )
	{
		m_iLastFuse = m_iFuse;
		m_flFuseReceivedTime = gpGlobals->curtime;
	}
}

int C_SteveTntEntity::DrawModel( int flags )
{
	const float partial = clamp( ( gpGlobals->curtime - m_flFuseReceivedTime ) / STEVE_TICK_INTERVAL, 0.0f, 1.0f );
	const steve::PrimedTntLook look = steve::primedTntLook( m_iFuse, partial );
	std::vector< steve::Quad > quads;
	steve::appendPrimedTntQuads( SourceToSteve( GetRenderOrigin() ), look.scale, quads, GetTeamNumber() == TF_TEAM_BLUE );
	const Vector center = GetRenderOrigin() + Vector( 0, 0, STEVE_BLOCK_HU * 0.5f );
	SteveDrawQuads( quads, center );
	if ( look.flashAlpha > 0.0f )
		SteveDrawQuads( quads, center, look.flashAlpha, SteveFlashMaterial() );
	return 1;
}

void C_SteveTntEntity::GetRenderBounds( Vector &mins, Vector &maxs )
{
	const float h = 0.7f * STEVE_BLOCK_HU;
	mins.Init( -h, -h, -0.2f * STEVE_BLOCK_HU );
	maxs.Init( h, h, 1.2f * STEVE_BLOCK_HU );
}

//-----------------------------------------------------------------------------
// Minecart (MinecartRenderer + MinecartModel)
//-----------------------------------------------------------------------------
int C_SteveCartEntity::DrawModel( int flags )
{
	C_SteveGrid *pGrid = C_SteveGrid::Get();
	if ( !pGrid )
		return 0;
	const Vector vecOrigin = DrawOrigin();
	const steve::MinecartPose pose = steve::minecartPose( pGrid->Grid(), SourceToSteve( vecOrigin ), DrawYaw(), 0.0f );
	std::vector< steve::Quad > quads;
	steve::appendMinecartQuads( pose, quads );
	SteveDrawQuads( quads, vecOrigin + Vector( 0, 0, STEVE_BLOCK_HU * 0.5f ) );
	return 1;
}

void C_SteveCartEntity::GetRenderBounds( Vector &mins, Vector &maxs )
{
	const float h = STEVE_BLOCK_HU;
	mins.Init( -h, -h, -0.5f * h );
	maxs.Init( h, h, 1.5f * h );
}

//-----------------------------------------------------------------------------
// Looking at a rail (any class, not crouching, and Steve not holding rails) shows a white wireframe minecart floating on it, like
// the Engineer's blueprints; right click puts the player in a cart there.
//-----------------------------------------------------------------------------
extern steve::HeldItem SteveHeldItem();
extern steve::HeldItem SteveHeldItemOf( C_TFPlayer *pPlayer );

static void SteveDrawRideGhost( C_SteveGrid *pGrid )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !pPlayer || !pPlayer->IsAlive() || ( pPlayer->m_nButtons & IN_DUCK ) )
		return;
	// Steve can't board while holding rails (right click lays track), so no ghost then. Other classes have no hotbar.
	const steve::HeldItem held = pPlayer->IsPlayerClass( TF_CLASS_STEVE ) ? SteveHeldItem() : steve::HeldItem::Sword;
	if ( held == steve::HeldItem::Rail || held == steve::HeldItem::RailUp || held == steve::HeldItem::RailDown )
		return;
	Vector vecForward;
	AngleVectors( pPlayer->EyeAngles(), &vecForward );
	const Vector eye = pPlayer->EyePosition();
	const steve::BlockHitResult hit = pGrid->TraceBlocks( eye, eye + vecForward * 5.0f * STEVE_BLOCK_HU );
	if ( hit.miss )
		return;
	const steve::BlockState rail = pGrid->Grid().getBlockState( hit.blockPos );
	if ( !rail.isRail() )
		return;
	// Minecart yaw runs along the track: 0 for east-west, 90 for north-south.
	float flYaw = 0.0f;
	switch ( rail.railShape() )
	{
	case steve::RailShape::NorthSouth: case steve::RailShape::AscendingNorth: case steve::RailShape::AscendingSouth:
		flYaw = 90.0f;
		break;
	default:
		break;
	}
	const steve::MinecartPose pose = steve::minecartPose( pGrid->Grid(), steve::Vec3d{ hit.blockPos.x + 0.5, (double)hit.blockPos.y, hit.blockPos.z + 0.5 }, flYaw, 0.0f );
	std::vector< steve::Quad > quads;
	steve::appendMinecartQuads( pose, quads );
	// Hover a little above the track.
	for ( size_t i = 0; i < quads.size(); ++i )
		for ( int v = 0; v < 4; ++v )
			quads[i].v[v].y += 0.12f + 0.04f * sinf( gpGlobals->curtime * 3.0f );
	IMaterial *pGhost = materials->FindMaterial( "steve/ghost", TEXTURE_GROUP_OTHER );
	SteveDrawQuads( quads, SteveToSource( pose.position.x, pose.position.y, pose.position.z ), 1.0f, pGhost );
}

//-----------------------------------------------------------------------------
// Block-breaking cracks: the destroy_stage overlay on every damaged block, showing how much of its health
// has been dealt. The server sends the damage (see the SteveDamage message).
//-----------------------------------------------------------------------------
// Accumulated damage on blocks, sent by the server (damage from any source or team, and Steve's own mining).
struct SteveBlockLess
{
	bool operator()( const steve::BlockPos &a, const steve::BlockPos &b ) const
	{
		return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
	}
};
static std::map< steve::BlockPos, float, SteveBlockLess > s_BlockDamage;
// The block Steve is mining in his own prediction (SteveClientMine): its crack is drawn from that, not from the
// server's older figure.
static bool s_bSteveMining = false;
static steve::BlockPos s_SteveMineCell;

static CUtlVector< SteveZone_t > s_Zones;	// the no-build zones the server has sent (SteveClientNoBuild)

static void SteveClearBlockDamage()
{
	s_Zones.RemoveAll();	// the server sends them again with the blocks
	s_BlockDamage.clear();
}

void __MsgFunc_SteveDamage( bf_read &msg )
{
	const int n = msg.ReadByte();
	for ( int i = 0; i < n; ++i )
	{
		steve::BlockPos pos;
		pos.x = msg.ReadLong();
		pos.y = msg.ReadLong();
		pos.z = msg.ReadLong();
		const float f = msg.ReadByte() / 100.0f;
		if ( f <= 0.0f )
			s_BlockDamage.erase( pos );
		else if ( !( s_bSteveMining && pos == s_SteveMineCell && f < s_BlockDamage[pos] ) )
			s_BlockDamage[pos] = f;
	}
}
USER_MESSAGE_REGISTER( SteveDamage );

//-----------------------------------------------------------------------------
// Explosions: HugeExplosionSeedParticle (large) spawns 6 HugeExplosionParticles a tick for 8 ticks; a small
// blast is one of those. The sprites are fullbright and still, and step through explosion_0..15 as they age.
//-----------------------------------------------------------------------------
struct SteveExplosionEmitter_t { Vector pos; float flBorn; int nTicks; bool bGust, bLarge; };
struct SteveExplosionParticle_t { Vector pos; float flBorn; int nLife; float flScale, flGrey; bool bGust; };
static CUtlVector< SteveExplosionEmitter_t > s_ExplosionEmitters;
static CUtlVector< SteveExplosionParticle_t > s_ExplosionParticles;
static const float kExplosionTick = 0.05f;

static void SteveAddExplosionParticle( const Vector &pos, float flBorn, float flScale, bool bGust = false )
{
	SteveExplosionParticle_t &p = s_ExplosionParticles[ s_ExplosionParticles.AddToTail() ];
	p.pos = pos;
	p.flBorn = flBorn;
	p.bGust = bGust;
	p.nLife = ( bGust ? 12 : 6 ) + RandomInt( 0, 3 );	// GustParticle 12 + nextInt(4); HugeExplosionParticle 6 + nextInt(4)
	p.flScale = flScale;
	p.flGrey = bGust ? 1.0f : RandomFloat( 0.4f, 1.0f );
}

void __MsgFunc_SteveExplosion( bf_read &msg )
{
	Vector pos;
	pos.x = msg.ReadFloat();
	pos.y = msg.ReadFloat();
	pos.z = msg.ReadFloat();
	const int nKind = msg.ReadByte();	// 0 small, 1 large, 2 GUST_EMITTER_SMALL, 3 GUST_EMITTER_LARGE
	if ( nKind >= 2 )
		s_ExplosionEmitters.AddToTail( SteveExplosionEmitter_t{ pos, gpGlobals->curtime, 0, true, nKind == 3 } );
	else if ( nKind == 1 )
		s_ExplosionEmitters.AddToTail( SteveExplosionEmitter_t{ pos, gpGlobals->curtime, 0, false, true } );
	else
		SteveAddExplosionParticle( pos, gpGlobals->curtime, 0.0f );
}
USER_MESSAGE_REGISTER( SteveExplosion );

static void SteveAppendSprite( const Vector &vecOrigin, float flSize, steve::Texture texture, std::vector< steve::Quad > &quads );

static bool SteveHasExplosions()
{
	return s_ExplosionEmitters.Count() || s_ExplosionParticles.Count() || SteveHasHits();
}

static void SteveExplosionBounds( Vector &mins, Vector &maxs )
{
	// A large burst spreads 4 blocks and its sprites are up to 4 across.
	const Vector vecPad( 6.0f * STEVE_BLOCK_HU, 6.0f * STEVE_BLOCK_HU, 6.0f * STEVE_BLOCK_HU );
	for ( int i = 0; i < s_ExplosionEmitters.Count(); ++i )
	{
		mins = mins.Min( s_ExplosionEmitters[i].pos - vecPad );
		maxs = maxs.Max( s_ExplosionEmitters[i].pos + vecPad );
	}
	for ( int i = 0; i < s_ExplosionParticles.Count(); ++i )
	{
		mins = mins.Min( s_ExplosionParticles[i].pos - vecPad );
		maxs = maxs.Max( s_ExplosionParticles[i].pos + vecPad );
	}
}

static void SteveDrawExplosions()
{
	const float now = gpGlobals->curtime;
	for ( int i = s_ExplosionEmitters.Count() - 1; i >= 0; --i )
	{
		SteveExplosionEmitter_t &e = s_ExplosionEmitters[i];
		const int nAge = (int)( ( now - e.flBorn ) / kExplosionTick );
		// HugeExplosionSeedParticle: 6 a tick for 8 ticks. GustSeedParticle (small: scale 1, lifetime 3, delay 2):
		// 3 gusts on the ticks where age % 3 == 0. Large (scale 3, lifetime 7, delay 0): 3 gusts every tick.
		const int nLifetime = e.bGust ? ( e.bLarge ? 7 : 3 ) : 8;
		for ( ; e.nTicks < MIN( nAge + 1, nLifetime ); ++e.nTicks )
		{
			if ( e.bGust && !e.bLarge && e.nTicks % 3 )
				continue;
			const float flSpread = ( e.bGust ? ( e.bLarge ? 3.0f : 1.0f ) : 4.0f ) * STEVE_BLOCK_HU;
			for ( int n = 0; n < ( e.bGust ? 3 : 6 ); ++n )
			{
				Vector off;
				for ( int a = 0; a < 3; ++a )
					off[a] = ( RandomFloat( 0, 1 ) - RandomFloat( 0, 1 ) ) * flSpread;
				SteveAddExplosionParticle( e.pos + off, e.flBorn + e.nTicks * kExplosionTick, e.bGust ? 0.0f : e.nTicks / 8.0f, e.bGust );
			}
		}
		if ( e.nTicks >= nLifetime )
			s_ExplosionEmitters.FastRemove( i );
	}
	for ( int i = s_ExplosionParticles.Count() - 1; i >= 0; --i )
	{
		const SteveExplosionParticle_t &p = s_ExplosionParticles[i];
		const int nAge = (int)( ( now - p.flBorn ) / kExplosionTick );
		if ( nAge >= p.nLife || now < p.flBorn - 0.5f )	// a new map or a demo seek
		{
			s_ExplosionParticles.FastRemove( i );
			continue;
		}
		std::vector< steve::Quad > quads;
		// SpriteSet.get; the quad is +-quadSize wide, so a quadSize of 2 (explosion, shrinking to 1) or 1 (gust) is
		// twice that across.
		const steve::Texture tex = p.bGust ? steve::Texture::Gust0 : steve::Texture::Explosion0;
		const int frame = nAge * ( p.bGust ? 11 : 15 ) / p.nLife;
		SteveAppendSprite( p.pos, p.bGust ? 2.0f : 4.0f * ( 1.0f - p.flScale * 0.5f ), (steve::Texture)( (int)tex + frame ), quads );
		SteveDrawQuad_t dq;
		dq.quad = quads[0];
		dq.color.r = dq.color.g = dq.color.b = (byte)( p.flGrey * 255.0f );
		dq.color.a = 255;
		CMatRenderContextPtr pRenderContext( materials );
		SteveDrawBatch( pRenderContext, SteveMaterial( dq.quad.texture, dq.quad.color ), &dq, 1 );
	}
}

//-----------------------------------------------------------------------------
// A weapon hit: the victim is tinted red for kMobHurtTicks (LivingRenderer's hurt overlay), and a crit runs
// TrackingEmitter (16 tries a tick for 3 ticks, inside a quarter-size box of the victim) of CritParticle.
//-----------------------------------------------------------------------------
struct SteveFlash_t { EHANDLE hEnt; float flStart; };
struct SteveCritEmitter_t { EHANDLE hEnt; float flBorn; int nTicks; };
struct SteveCritParticle_t { Vector pos, vel; float flBorn; int nAge, nLife; float flSize, flCol, flG, flB; };	// vel in HU per tick
static CUtlVector< SteveFlash_t > s_Flashes;
static CUtlVector< SteveCritEmitter_t > s_CritEmitters;
static CUtlVector< SteveCritParticle_t > s_CritParticles;

void __MsgFunc_SteveHit( bf_read &msg )
{
	C_BaseEntity *pEnt = ClientEntityList().GetEnt( msg.ReadShort() );
	const bool bCrit = msg.ReadByte() != 0;
	if ( !pEnt )
		return;
	SteveFlash_t f;
	f.hEnt = pEnt;
	f.flStart = gpGlobals->curtime;
	s_Flashes.AddToTail( f );
	if ( bCrit )
		s_CritEmitters.AddToTail( SteveCritEmitter_t{ pEnt, gpGlobals->curtime, 0 } );
}
USER_MESSAGE_REGISTER( SteveHit );

static bool SteveHasHits()
{
	return s_CritEmitters.Count() || s_CritParticles.Count();
}

static void SteveHitBounds( Vector &mins, Vector &maxs )
{
	// Particles live ~10 ticks at up to ~0.5 block a tick; and a flash needs the grid drawn to be undone.
	const Vector vecPad( 3.0f * STEVE_BLOCK_HU, 3.0f * STEVE_BLOCK_HU, 3.0f * STEVE_BLOCK_HU );
	for ( int i = 0; i < s_CritParticles.Count(); ++i )
	{
		mins = mins.Min( s_CritParticles[i].pos - vecPad );
		maxs = maxs.Max( s_CritParticles[i].pos + vecPad );
	}
}

static void SteveDrawHits()
{
	const float now = gpGlobals->curtime;
	for ( int i = s_Flashes.Count() - 1; i >= 0; --i )
	{
		C_BaseEntity *pEnt = s_Flashes[i].hEnt;
		const bool bOn = pEnt && now >= s_Flashes[i].flStart && now - s_Flashes[i].flStart < steve::kMobHurtTicks * STEVE_TICK_INTERVAL;
		if ( pEnt )
			pEnt->SetRenderColor( 255, bOn ? 140 : 255, bOn ? 140 : 255 );	// the same 55% green and blue as the mobs' tint
		if ( !bOn )
			s_Flashes.FastRemove( i );
	}

	for ( int i = s_CritEmitters.Count() - 1; i >= 0; --i )
	{
		SteveCritEmitter_t &e = s_CritEmitters[i];
		C_BaseEntity *pEnt = e.hEnt;
		const int nAge = (int)( ( now - e.flBorn ) / kExplosionTick );
		for ( ; pEnt && e.nTicks < MIN( nAge + 1, 3 ); ++e.nTicks )
		{
			Vector mins = pEnt->CollisionProp()->OBBMins(), maxs = pEnt->CollisionProp()->OBBMaxs();
			for ( int n = 0; n < 16; ++n )
			{
				const float xa = RandomFloat( -1, 1 ), ya = RandomFloat( -1, 1 ), za = RandomFloat( -1, 1 );
				if ( xa * xa + ya * ya + za * za > 1.0f )
					continue;
				SteveCritParticle_t &p = s_CritParticles[ s_CritParticles.AddToTail() ];
				p.pos = pEnt->GetAbsOrigin() + Vector( xa / 4 * ( maxs.x - mins.x ), za / 4 * ( maxs.y - mins.y ), ( 0.5f + ya / 4 ) * ( maxs.z - mins.z ) );
				// Particle's constructor: a random direction at (r+r+1)*0.15*0.4 speed, 0.1 of it kept, plus 0.4 of the emitter's (xa, ya + 0.2, za).
				Vector d( RandomFloat( -0.4f, 0.4f ), RandomFloat( -0.4f, 0.4f ), RandomFloat( -0.4f, 0.4f ) );	// x, z, y in Minecraft's terms
				const float flSpeed = ( RandomFloat( 0, 1 ) + RandomFloat( 0, 1 ) + 1.0f ) * 0.15f * 0.4f / MAX( d.Length(), 0.0001f );
				p.vel.x = ( d.x * flSpeed * 0.1f + xa * 0.4f ) * STEVE_BLOCK_HU;
				p.vel.y = ( d.y * flSpeed * 0.1f + za * 0.4f ) * STEVE_BLOCK_HU;
				p.vel.z = ( d.z * flSpeed * 0.1f + 0.1f * 0.1f + ( ya + 0.2f ) * 0.4f ) * STEVE_BLOCK_HU;
				p.flBorn = e.flBorn + e.nTicks * kExplosionTick;
				p.nAge = 0;
				p.nLife = MAX( (int)( 6.0f / ( RandomFloat( 0, 1 ) * 0.8f + 0.6f ) ), 1 );
				p.flSize = 0.1f * ( RandomFloat( 0, 1 ) * 0.5f + 0.5f ) * 2.0f * 0.75f * 2.0f;	// quadSize 0.75x, drawn as the full width
				p.flCol = RandomFloat( 0, 1 ) * 0.3f + 0.6f;
				p.flG = p.flB = 1.0f;
			}
		}
		if ( !pEnt || e.nTicks >= 3 )
			s_CritEmitters.FastRemove( i );
	}

	for ( int i = s_CritParticles.Count() - 1; i >= 0; --i )
	{
		SteveCritParticle_t &p = s_CritParticles[i];
		if ( now < p.flBorn - 0.5f )	// a new map or a demo seek
		{
			s_CritParticles.FastRemove( i );
			continue;
		}
		// CritParticle.tick: friction 0.7, gravity 0.5, colour fading to red; no collision.
		const int nAge = (int)( ( now - p.flBorn ) / kExplosionTick );
		for ( ; p.nAge < nAge && p.nAge < p.nLife; ++p.nAge )
		{
			p.pos += p.vel;
			p.vel.z -= 0.04f * 0.5f * STEVE_BLOCK_HU;
			p.vel *= 0.7f;
			p.flG *= 0.96f;
			p.flB *= 0.9f;
		}
		if ( p.nAge >= p.nLife )
		{
			s_CritParticles.FastRemove( i );
			continue;
		}
		const float flGrow = clamp( ( ( now - p.flBorn ) / kExplosionTick ) / p.nLife * 32.0f, 0.0f, 1.0f );
		std::vector< steve::Quad > quads;
		SteveAppendSprite( p.pos, p.flSize * flGrow, steve::Texture::CriticalHit, quads );
		SteveDrawQuad_t dq;
		dq.quad = quads[0];
		dq.color.r = (byte)( p.flCol * 255.0f );
		dq.color.g = (byte)( p.flCol * p.flG * 255.0f );
		dq.color.b = (byte)( p.flCol * p.flB * 255.0f );
		dq.color.a = 255;
		CMatRenderContextPtr pRenderContext( materials );
		SteveDrawBatch( pRenderContext, SteveMaterial( dq.quad.texture, dq.quad.color ), &dq, 1 );
	}
}

static void SteveDrawMiningCracks( C_SteveGrid *pGrid )
{
	if ( s_BlockDamage.empty() )
		return;

	// Each damaged block gets the destroy_stage overlay for how much of its health is gone.
	std::vector< steve::Quad > stageQuads[10];
	const float e = 0.004f;
	for ( std::map< steve::BlockPos, float, SteveBlockLess >::iterator it = s_BlockDamage.begin(); it != s_BlockDamage.end(); )
	{
		const steve::BlockPos cell = it->first;
		if ( pGrid->Grid().getBlockState( cell ).isAir() )
		{
			s_BlockDamage.erase( it++ );
			continue;
		}
		const steve::BlockState state = pGrid->Grid().getBlockState( cell );
		const int stage = clamp( (int)( it->second * 10.0f ), 0, 9 );
		++it;

		// The block's own model quads (a rail is a flat or tilted plane, not a cube), pushed out a hair.
		std::vector< steve::Quad > blockQuads;
		steve::appendBlockQuads( &pGrid->Grid(), cell, state, blockQuads );
		for ( size_t i = 0; i < blockQuads.size(); ++i )
		{
			steve::Quad q = blockQuads[i];
			const float dx = steve::stepX( q.face ) * e, dy = steve::stepY( q.face ) * e, dz = steve::stepZ( q.face ) * e;
			for ( int k = 0; k < 4; ++k )
			{
				q.v[k].x += dx;
				q.v[k].y += dy;
				q.v[k].z += dz;
			}
			q.cutout = true;
			q.shade = 1.0f;
			q.block = cell;
			stageQuads[stage].push_back( q );
		}
	}
	for ( int stage = 0; stage < 10; ++stage )
	{
		if ( stageQuads[stage].empty() )
			continue;
		IMaterial *pCrack = materials->FindMaterial( VarArgs( "steve/destroy/stage_%d", stage ), TEXTURE_GROUP_OTHER );
		const steve::BlockPos &b = stageQuads[stage][0].block;
		SteveDrawQuads( stageQuads[stage], SteveToSource( b.x + 0.5f, b.y + 0.5f, b.z + 0.5f ), 1.0f, pCrack );
	}
}

//-----------------------------------------------------------------------------
// Flying projectiles. The server replicates each one's exact state after its last sim tick (STEVE_PROJECTILE_NETVARS
// in steve_entities.h), and this client flies it from there with the same steve_core code on its own copy of the
// blocks and the map's brushes: ticks are deterministic, so the replay lands where the server has it, and the
// motion is smooth at any snapshot rate, with no interpolation delay. (A hit on a player is the server's: it removes
// the projectile.) The entity's origin is set every frame from this (ClientThink), so culling follows.
//-----------------------------------------------------------------------------
enum SteveProjType_t { STEVE_PROJ_ARROW, STEVE_PROJ_PEARL, STEVE_PROJ_FIREBALL };

struct SteveProjState_t
{
	steve::Vec3d pos, delta, power;
	float inertia;
	bool inGround;
	// The tick that last ran: what it hit, and the motion it started with.
	steve::ProjectileTickResult hit;
	steve::Vec3d deltaBefore;
	int ownerId;			// the shooter, whom it doesn't hit
	SteveProjState_t() : inertia( 0.95f ), inGround( false ), ownerId( -1 ) {}
};

struct SteveClientSim_t
{
	float flSeedTime;		// m_flSimTime of the snapshot this runs from
	int nTicks;				// ticks run since then
	bool bDone;				// it has hit something: b is where it ends
	SteveProjState_t a, b;	// after nTicks ticks, and after one more
	SteveClientSim_t() : flSeedTime( -1.0f ), nTicks( 0 ), bDone( false ) {}
};

// One sim tick. False once it has hit something.
static bool SteveProjTick( C_SteveGrid *pGrid, SteveProjType_t type, SteveProjState_t &s )
{
	steve::SteveWorld &world = pGrid->ClientWorld();
	steve::ProjectileTickResult result;
	s.deltaBefore = s.delta;
	switch ( type )
	{
	case STEVE_PROJ_ARROW:
	{
		steve::ArrowState st;
		st.pos = s.pos;
		st.delta = s.delta;
		st.inGround = s.inGround;
		st.ownerId = s.ownerId;
		result = world.tickArrow( st );
		s.pos = st.pos;
		s.delta = st.delta;
		s.inGround = st.inGround;
		break;
	}
	case STEVE_PROJ_PEARL:
	{
		steve::PearlState st;
		st.pos = s.pos;
		st.delta = s.delta;
		st.ownerId = s.ownerId;
		result = world.tickPearl( st );
		s.pos = st.pos;
		s.delta = st.delta;
		break;
	}
	default:
	{
		steve::FireballState st;
		st.pos = s.pos;
		st.delta = s.delta;
		st.power = s.power;
		st.inertia = s.inertia;
		st.ownerId = s.ownerId;
		result = world.tickFireball( st );
		s.pos = st.pos;
		s.delta = st.delta;
		break;
	}
	}
	s.hit = result;
	return result.kind == steve::ProjectileTickResult::Kind::Flying && !s.inGround;
}

// Where the projectile is drawn this frame, in Source units. False until the server has sent a state. flElapsed is
// how long ago the state was, in seconds, or negative to work it out from the server's clock.
static bool SteveProjOrigin( SteveProjType_t type, SteveClientSim_t *&pSim, const SteveProjState_t &net, float flSimTime, bool bStopped, float flElapsed, Vector &vecOut )
{
	C_SteveGrid *pGrid = C_SteveGrid::Get();
	if ( !pGrid || flSimTime <= 0.0f )
		return false;
	if ( !pSim )
		pSim = new SteveClientSim_t;
	SteveClientSim_t &s = *pSim;
	if ( s.flSeedTime != flSimTime )
	{
		// A new snapshot: restart from the server's state, and take the first tick at once.
		s.flSeedTime = flSimTime;
		s.nTicks = 0;
		s.a = s.b = net;
		s.bDone = bStopped || !SteveProjTick( pGrid, type, s.b );
	}
	if ( flElapsed < 0.0f )
	{
		// Up to where the server is now: its clock reads about our time plus what the packet took.
		INetChannelInfo *pNet = engine->GetNetChannelInfo();
		flElapsed = clamp( gpGlobals->curtime + ( pNet ? pNet->GetLatency( FLOW_INCOMING ) : 0.0f ) - flSimTime, 0.0f, 0.5f );
	}
	const int nWanted = (int)( flElapsed / STEVE_TICK_INTERVAL );
	while ( s.nTicks < nWanted && !s.bDone )
	{
		s.a = s.b;
		++s.nTicks;
		s.bDone = !SteveProjTick( pGrid, type, s.b );
	}
	const double f = s.nTicks >= nWanted ? ( flElapsed - nWanted * STEVE_TICK_INTERVAL ) / STEVE_TICK_INTERVAL : 1.0;
	const steve::Vec3d &p = s.a.pos, &q = s.b.pos;
	vecOut = SteveToSource( steve::Vec3d{ p.x + ( q.x - p.x ) * f, p.y + ( q.y - p.y ) * f, p.z + ( q.z - p.z ) * f } );
	return true;
}

static SteveProjState_t SteveProjNetState( const Vector &pos, const Vector &delta, const Vector &power = vec3_origin, float flInertia = 0.95f )
{
	SteveProjState_t s;
	s.pos = steve::Vec3d{ pos.x, pos.y, pos.z };
	s.delta = steve::Vec3d{ delta.x, delta.y, delta.z };
	s.power = steve::Vec3d{ power.x, power.y, power.z };
	s.inertia = flInertia;
	return s;
}

//-----------------------------------------------------------------------------
// The bursts of Steve's own shots on himself (steve_shots.h SteveSelfEffect_t). A predicted shot that hits a block or
// the map works out its burst as the server will, and the effect (a push, a pearl's teleport) is applied in this
// client's run of the command it lands at (SteveClientApplyEffects, every time that command is predicted, so it
// stays until the server's state has it). The server confirms it with the command it actually applied it at.
//-----------------------------------------------------------------------------
static void SteveClientSound( const char *pszSound, const Vector &vecOrigin, float flPitch = 0.0f );

// The refusal sound (SteveServer_Deny's), heard only by him.
static void SteveClientDeny()
{
	CLocalPlayerFilter filter;
	C_BaseEntity::EmitSound( filter, SOUND_FROM_LOCAL_PLAYER, "Player.DenyWeaponSelection" );
}

static void SteveClientRefused()
{
	SteveClientDeny();
}

// His crossbow's loaded state as he has just made it (loading it, firing it), until the server's own catches up
// or doesn't within the round trip. -1: the server's.
static int s_iCrossbowLoaded = -1;
static double s_flCrossbowLoadedAt = 0.0;

static void SteveSetCrossbowLoaded( bool bLoaded )
{
	s_iCrossbowLoaded = bLoaded ? 1 : 0;
	s_flCrossbowLoadedAt = Plat_FloatTime();
}

bool C_TFPlayer::IsSteveCrossbowLoaded() const
{
	if ( s_iCrossbowLoaded >= 0 && this == C_TFPlayer::GetLocalTFPlayer() )
	{
		INetChannelInfo *pNet = engine->GetNetChannelInfo();
		const double flRoundTrip = pNet ? pNet->GetLatency( FLOW_OUTGOING ) + pNet->GetLatency( FLOW_INCOMING ) : 0.0;
		if ( ( s_iCrossbowLoaded != 0 ) == m_bSteveCrossbowLoaded || Plat_FloatTime() - s_flCrossbowLoadedAt > flRoundTrip + 0.5 )
			s_iCrossbowLoaded = -1;	// the server has it, or never will
		else
			return s_iCrossbowLoaded != 0;
	}
	return m_bSteveCrossbowLoaded;
}

struct SteveClientEffect_t
{
	SteveSelfEffect_t e;
	double flAdded;
	bool bConfirmed;	// the server has said which command it applied it at
	bool bDamageShown;	// what it costs him has been taken off the health he sees
};
static CUtlVector< SteveClientEffect_t > s_ClientEffects;

// bConfirmed: from the server (e.applyCmd is the command it really used), not this client's own working out.
static void SteveAddClientEffect( const SteveSelfEffect_t &e, bool bConfirmed )
{
	for ( int i = 0; i < s_ClientEffects.Count(); ++i )
	{
		if ( s_ClientEffects[i].e.id == e.id )
		{
			s_ClientEffects[i].e = e;
			s_ClientEffects[i].bConfirmed |= bConfirmed;
			return;
		}
	}
	SteveClientEffect_t c;
	c.e = e;
	c.flAdded = Plat_FloatTime();
	c.bConfirmed = bConfirmed;
	c.bDamageShown = false;
	s_ClientEffects.AddToTail( c );
}

// A mace smash's sound and wind burst, as SteveMaceSmash plays them; the server leaves him out of them.
static void SteveClientMaceVisuals( int iSound, const Vector &vecAt )
{
	SteveClientSound( SteveMaceSmashSoundName( iSound ), vecAt );
	if ( steve_mace_wind_burst_level.GetInt() > 0 )
	{
		SteveClientSound( "Steve.entity.wind_charge.wind_burst", vecAt );
		s_ExplosionEmitters.AddToTail( SteveExplosionEmitter_t{ vecAt, gpGlobals->curtime, 0, true, steve::kWindBurstRadius >= 2.0f } );	// Steve_SendExplosion's gust
	}
}

// The commands his last few predicted smashes were made in, so the server's word on one isn't played a second time.
static int s_iPredictedSmashes[8];
static int s_iNextPredictedSmash = 0;

static bool SteveSmashWasPredicted( int iCmd )
{
	for ( int i = 0; i < ARRAYSIZE( s_iPredictedSmashes ); ++i )
		if ( s_iPredictedSmashes[i] == iCmd )
			return true;
	return false;
}

void __MsgFunc_SteveSelfEffect( bf_read &msg )
{
	SteveSelfEffect_t e;
	e.id = msg.ReadLong();
	e.applyCmd = msg.ReadLong();
	e.kind = msg.ReadByte();
	e.vecA.x = msg.ReadFloat();
	e.vecA.y = msg.ReadFloat();
	e.vecA.z = msg.ReadFloat();
	e.vecB.x = msg.ReadFloat();
	e.vecB.y = msg.ReadFloat();
	e.vecB.z = msg.ReadFloat();
	if ( e.kind == STEVE_EFFECT_NONE )
	{
		// Taken back: the shot didn't burst where the server foresaw it.
		for ( int i = s_ClientEffects.Count() - 1; i >= 0; --i )
			if ( s_ClientEffects[i].e.id == e.id )
				s_ClientEffects.Remove( i );
		return;
	}
	if ( e.kind == STEVE_EFFECT_MACE && !SteveSmashWasPredicted( e.id ) )
		SteveClientMaceVisuals( (int)e.vecB.x, e.vecA );	// a smash his client didn't see coming: heard now
	SteveAddClientEffect( e, true );
}
USER_MESSAGE_REGISTER( SteveSelfEffect );

// The burst's sound and particles, which the server leaves the shooter out of when his client predicts the burst.
static void SteveClientBurstVisuals( int iKind, const Vector &vecAt )
{
	if ( iKind == STEVE_EFFECT_WIND )
	{
		SteveClientSound( "Steve.entity.wind_charge.wind_burst", vecAt );
		s_ExplosionEmitters.AddToTail( SteveExplosionEmitter_t{ vecAt, gpGlobals->curtime, 0, true, false } );	// Steve_SendExplosion's gust, small
	}
	else if ( iKind == STEVE_EFFECT_ARROW_LANDS )
	{
		SteveClientSound( "Steve.entity.arrow.hit", vecAt );
	}
	else if ( iKind == STEVE_EFFECT_FIREBALL )
	{
		SteveClientSound( "Steve.entity.generic.explode", vecAt );
		SteveAddExplosionParticle( vecAt, gpGlobals->curtime, 0.0f );	// and its small explosion
	}
}

// A predicted shot has hit a block or the map: work out its burst, and show it when the shot is seen to land.
template < class T >
static void SteveProjCheckBurst( T *pShot, SteveProjType_t type, int iKind, float flElapsed )
{
	SteveClientSim_t *pSim = pShot->m_pClientSim;
	if ( !pSim || !pShot->m_nShotCmd )
		return;
	if ( !pShot->m_bBurstRegistered && pSim->bDone )
	{
		pShot->m_bBurstRegistered = true;
		const SteveProjState_t &b = pSim->b;
		const steve::ProjectileTickResult &r = b.hit;
		if ( r.kind != steve::ProjectileTickResult::Kind::HitBlock && r.kind != steve::ProjectileTickResult::Kind::HitWorld )
			return;
		if ( type == STEVE_PROJ_ARROW )
		{
			// An arrow in a block or the map: its landing is heard at once (the server leaves him out of it). It stays where it is.
			pShot->m_iBurstKind = STEVE_EFFECT_ARROW_LANDS;
			pShot->m_vecBurstA = SteveToSource( r.location );
			pShot->m_flBurstAt = ( pSim->nTicks + 1 ) * STEVE_TICK_INTERVAL;
			return;
		}
		SteveSelfEffect_t e;
		e.id = pShot->m_nShotCmd;
		e.applyCmd = SteveBurstCommand( pShot->m_nShotCmd, pSim->nTicks + 1 );
		if ( type == STEVE_PROJ_PEARL )
		{
			e.kind = STEVE_EFFECT_PEARL;
			e.vecA = SteveToSource( r.location );
			e.vecB = SteveDeltaToSourceShared( b.deltaBefore );
		}
		else if ( iKind == STEVE_FIREBALL_WIND_CHARGE )
		{
			e.kind = STEVE_EFFECT_WIND;
			SteveWindBurstSite( b.pos, b.delta, r, e.vecA, e.vecB );
		}
		else if ( iKind == STEVE_FIREBALL_STEVE )
		{
			e.kind = STEVE_EFFECT_FIREBALL;
			e.vecA = SteveFireballBlastSite( b.delta, r );
		}
		else
			return;
		if ( !SteveBurstIsPredicted( e.kind, pShot->m_vecShotStart, e.vecA ) )
			return;	// the server's will be drawn and heard as usual
		SteveAddClientEffect( e, false );
		pShot->m_iBurstKind = e.kind;
		pShot->m_vecBurstA = e.vecA;
		pShot->m_flBurstAt = ( pSim->nTicks + 1 ) * STEVE_TICK_INTERVAL;
	}
	if ( pShot->m_flBurstAt >= 0.0f && flElapsed >= pShot->m_flBurstAt )
	{
		SteveClientBurstVisuals( pShot->m_iBurstKind, pShot->m_vecBurstA );
		pShot->m_flBurstAt = -1.0f;
		if ( pShot->m_iBurstKind != STEVE_EFFECT_ARROW_LANDS )
		{
			pShot->m_bHiddenTwin = true;	// it has landed: not drawn while its server copy's removal is on its way
			pShot->UpdateVisibility();
		}
	}
}

//-----------------------------------------------------------------------------
// Predicted shots. The shooter's client flies its own copy of each shot from the moment its command fires it
// (SteveClient_RunCommand), started exactly as the server starts its copy (steve_shots.h). When the server's copy
// arrives it is hidden, in the order the shots were made; the predicted one lives as long as it does, and goes
// if none turns up (the server refused the shot). A shot the client didn't predict is simply drawn when it arrives.
//-----------------------------------------------------------------------------
struct StevePredictedShot_t
{
	EHANDLE hShot;
	SteveProjType_t type;
	int iKind;				// SteveFireballKind_t for a fireball
};
static CUtlVector< StevePredictedShot_t > s_PredictedShots;

static C_BaseEntity *SteveSpawnPredictedShot( C_TFPlayer *pOwner, SteveProjType_t type, int iKind, const SteveProjState_t &st )
{
	C_BaseEntity *pShot = NULL;
	if ( type == STEVE_PROJ_ARROW )
	{
		C_SteveArrowEntity *p = new C_SteveArrowEntity;
		p->m_vecSimPos = Vector( (float)st.pos.x, (float)st.pos.y, (float)st.pos.z );
		p->m_vecSimDelta = Vector( (float)st.delta.x, (float)st.delta.y, (float)st.delta.z );
		p->m_flSimTime = 1.0f;
		p->m_bPredicted = true;
		p->m_flPredictedAt = Plat_FloatTime();
		pShot = p;
	}
	else if ( type == STEVE_PROJ_PEARL )
	{
		C_SteveEnderPearlEntity *p = new C_SteveEnderPearlEntity;
		p->m_vecSimPos = Vector( (float)st.pos.x, (float)st.pos.y, (float)st.pos.z );
		p->m_vecSimDelta = Vector( (float)st.delta.x, (float)st.delta.y, (float)st.delta.z );
		p->m_flSimTime = 1.0f;
		p->m_bPredicted = true;
		p->m_flPredictedAt = Plat_FloatTime();
		pShot = p;
	}
	else
	{
		C_SteveFireballEntity *p = new C_SteveFireballEntity;
		p->m_vecSimPos = Vector( (float)st.pos.x, (float)st.pos.y, (float)st.pos.z );
		p->m_vecSimDelta = Vector( (float)st.delta.x, (float)st.delta.y, (float)st.delta.z );
		p->m_vecSimPower = Vector( (float)st.power.x, (float)st.power.y, (float)st.power.z );
		p->m_flSimInertia = st.inertia;
		p->m_flSimTime = 1.0f;
		p->m_iKind = iKind;
		p->m_bPredicted = true;
		p->m_flPredictedAt = Plat_FloatTime();
		pShot = p;
	}
	if ( !pShot->InitializeAsClientEntity( NULL, RENDER_GROUP_OPAQUE_ENTITY ) )
	{
		pShot->Release();
		return NULL;
	}
	pShot->ChangeTeam( pOwner->GetTeamNumber() );
	pShot->SetOwnerEntity( pOwner );
	// What the burst needs (SteveProjCheckBurst): the command that fired it, and where it started.
	if ( type == STEVE_PROJ_ARROW )
	{
		static_cast< C_SteveArrowEntity * >( pShot )->m_nShotCmd = pOwner->CurrentCommandNumber();
	}
	else if ( type == STEVE_PROJ_PEARL )
	{
		C_SteveEnderPearlEntity *p = static_cast< C_SteveEnderPearlEntity * >( pShot );
		p->m_nShotCmd = pOwner->CurrentCommandNumber();
		p->m_vecShotStart = SteveToSource( st.pos );
	}
	else
	{
		C_SteveFireballEntity *p = static_cast< C_SteveFireballEntity * >( pShot );
		p->m_nShotCmd = pOwner->CurrentCommandNumber();
		p->m_vecShotStart = SteveToSource( st.pos );
	}
	pShot->SetAbsOrigin( SteveToSource( st.pos ) );
	pShot->SetNextClientThink( CLIENT_THINK_ALWAYS );
	StevePredictedShot_t &entry = s_PredictedShots[ s_PredictedShots.AddToTail() ];
	entry.hShot = pShot;
	entry.type = type;
	entry.iKind = iKind;
	return pShot;
}

// A server shot of this type has just arrived: if it's the local player's and a predicted one is waiting, they're twins.
// Returns the predicted shot's entity, or NULL (the server's is then drawn as usual).
static C_BaseEntity *SteveMatchPredictedShot( C_BaseEntity *pServerShot, SteveProjType_t type, int iKind )
{
	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	if ( !pLocal || pServerShot->GetOwnerEntity() != pLocal )
		return NULL;
	for ( int i = 0; i < s_PredictedShots.Count(); ++i )
	{
		StevePredictedShot_t &p = s_PredictedShots[i];
		C_BaseEntity *pShot = p.hShot.Get();
		if ( !pShot )
		{
			s_PredictedShots.Remove( i-- );
			continue;
		}
		if ( p.type != type || p.iKind != iKind )
			continue;
		s_PredictedShots.Remove( i );	// the oldest waiting one: shots arrive in the order they were made
		return pShot;
	}
	return NULL;
}

// What every predicted shot does each frame before it's placed: end when it should.
static bool SteveProjPredictedEnds( C_BaseEntity *pShot, double flPredictedAt, bool bHadTwin, EHANDLE &hTwin )
{
	const double flAge = Plat_FloatTime() - flPredictedAt;
	if ( bHadTwin && !hTwin.Get() )
		return true;	// the server's copy is gone: the shot has ended
	INetChannelInfo *pNet = engine->GetNetChannelInfo();
	const float flRoundTrip = pNet ? pNet->GetLatency( FLOW_OUTGOING ) + pNet->GetLatency( FLOW_INCOMING ) : 0.0f;
	if ( !bHadTwin && flAge > flRoundTrip + 0.6 )
		return true;	// the server never made one: it refused the shot
	return flAge > 25.0;
}

// False if the shot has just been released (don't touch it again).
template < class T >
static bool SteveProjClientThink( T *pShot, SteveProjType_t type, int iKind, const SteveProjState_t &net )
{
	float flElapsed = -1.0f;
	if ( pShot->m_bPredicted )
	{
		if ( SteveProjPredictedEnds( pShot, pShot->m_flPredictedAt, pShot->m_bHadTwin, pShot->m_hTwin ) )
		{
			pShot->Release();
			return false;
		}
		flElapsed = (float)( Plat_FloatTime() - pShot->m_flPredictedAt );
	}
	else if ( pShot->m_bHiddenTwin )
		return true;	// it's drawn by the predicted copy
	SteveProjState_t seed = net;
	C_BaseEntity *pOwner = pShot->GetOwnerEntity();
	seed.ownerId = pOwner ? pOwner->entindex() : -1;	// a flight doesn't hit its shooter
	Vector vecOrigin;
	if ( SteveProjOrigin( type, pShot->m_pClientSim, seed, pShot->m_flSimTime, pShot->m_bSimStopped, flElapsed, vecOrigin ) )
		pShot->SetAbsOrigin( vecOrigin );
	if ( pShot->m_bPredicted )
		SteveProjCheckBurst( pShot, type, iKind, flElapsed );
	return true;
}

// The server's copy has arrived: hide it if its shooter flew his own.
template < class T >
static void SteveProjCreated( T *pServerShot, SteveProjType_t type, int iKind )
{
	pServerShot->SetNextClientThink( CLIENT_THINK_ALWAYS );
	C_BaseEntity *pPredicted = SteveMatchPredictedShot( pServerShot, type, iKind );
	if ( !pPredicted )
		return;
	pServerShot->m_bHiddenTwin = true;
	pServerShot->UpdateVisibility();
	T *p = static_cast< T * >( pPredicted );
	p->m_hTwin = pServerShot;
	p->m_bHadTwin = true;
}

C_SteveArrowEntity::~C_SteveArrowEntity() { delete m_pClientSim; }
C_SteveEnderPearlEntity::~C_SteveEnderPearlEntity() { delete m_pClientSim; }
C_SteveFireballEntity::~C_SteveFireballEntity() { delete m_pClientSim; }

void C_SteveArrowEntity::OnDataChanged( DataUpdateType_t updateType )
{
	BaseClass::OnDataChanged( updateType );
	if ( updateType == DATA_UPDATE_CREATED && !m_bPredicted )
		SteveProjCreated( this, STEVE_PROJ_ARROW, 0 );
}

void C_SteveArrowEntity::ClientThink()
{
	if ( !SteveProjClientThink( this, STEVE_PROJ_ARROW, 0, SteveProjNetState( m_vecSimPos, m_vecSimDelta ) ) )
		return;
	if ( m_bPredicted && m_pClientSim )
	{
		// ArrowRenderer's yaw and pitch from its motion (a networked arrow's come from the server).
		const steve::Vec3d &d = m_pClientSim->b.delta;
		m_flArrowYaw = (float)( atan2( d.x, d.z ) * 180.0 / M_PI );
		m_flArrowPitch = (float)( atan2( d.y, sqrt( d.x * d.x + d.z * d.z ) ) * 180.0 / M_PI );
	}
}

void C_SteveEnderPearlEntity::OnDataChanged( DataUpdateType_t updateType )
{
	BaseClass::OnDataChanged( updateType );
	if ( updateType == DATA_UPDATE_CREATED && !m_bPredicted )
		SteveProjCreated( this, STEVE_PROJ_PEARL, 0 );
}

void C_SteveEnderPearlEntity::ClientThink()
{
	SteveProjClientThink( this, STEVE_PROJ_PEARL, 0, SteveProjNetState( m_vecSimPos, m_vecSimDelta ) );
}

void C_SteveFireballEntity::OnDataChanged( DataUpdateType_t updateType )
{
	BaseClass::OnDataChanged( updateType );
	if ( updateType == DATA_UPDATE_CREATED && !m_bPredicted )
		SteveProjCreated( this, STEVE_PROJ_FIREBALL, m_iKind );
}

void C_SteveFireballEntity::ClientThink()
{
	SteveProjClientThink( this, STEVE_PROJ_FIREBALL, m_iKind, SteveProjNetState( m_vecSimPos, m_vecSimDelta, m_vecSimPower, m_flSimInertia ) );
}

//-----------------------------------------------------------------------------
// Arrow (ArrowRenderer)
//-----------------------------------------------------------------------------
int C_SteveArrowEntity::DrawModel( int flags )
{
	if ( m_bHiddenTwin )
		return 0;	// ShouldDraw is only asked when visibility is updated, so say it here too
	std::vector< steve::Quad > quads;
	steve::appendArrowQuads( SourceToSteve( GetRenderOrigin() ), m_flArrowYaw, m_flArrowPitch, quads );
	SteveDrawQuads( quads, GetRenderOrigin() );
	return 1;
}

void C_SteveArrowEntity::GetRenderBounds( Vector &mins, Vector &maxs )
{
	const float h = 0.6f * STEVE_BLOCK_HU;
	mins.Init( -h, -h, -h );
	maxs.Init( h, h, h );
}

//-----------------------------------------------------------------------------
// Ender pearl and ghast fireball (SpriteRenderer): the item sprite facing the camera.
//-----------------------------------------------------------------------------
static void SteveAppendSprite( const Vector &vecOrigin, float flSize, steve::Texture texture, std::vector< steve::Quad > &quads )
{
	// The camera's axes in grid space (x, z, -y).
	const Vector &r = CurrentViewRight(), &u = CurrentViewUp();
	steve::appendBillboardQuads( SourceToSteve( vecOrigin ), flSize, texture, steve::Vec3d{ r.x, r.z, -r.y },
								 steve::Vec3d{ u.x, u.z, -u.y }, quads );
}

int C_SteveEnderPearlEntity::DrawModel( int flags )
{
	if ( m_bHiddenTwin )
		return 0;
	std::vector< steve::Quad > quads;
	SteveAppendSprite( GetRenderOrigin(), 0.25f, steve::Texture::ItemEnderPearl, quads );	// ThrowableEntity scale
	SteveDrawQuads( quads, GetRenderOrigin() );
	return 1;
}

void C_SteveEnderPearlEntity::GetRenderBounds( Vector &mins, Vector &maxs )
{
	const float h = 0.25f * STEVE_BLOCK_HU;
	mins.Init( -h, -h, -h );
	maxs.Init( h, h, h );
}

int C_SteveFireballEntity::DrawModel( int flags )
{
	if ( m_bHiddenTwin )
		return 0;
	// FireballEntity draws its item at scale 2 (one block across) at full brightness, in its team's colour:
	// it changes when a Pyro reflects it.
	std::vector< steve::Quad > quads;
	if ( m_iKind == STEVE_FIREBALL_SKULL || m_iKind == STEVE_FIREBALL_SKULL_DANGEROUS )
	{
		// WitherSkullRenderer: the floating head, lit where it is.
		steve::appendWitherSkullQuads( SourceToSteve( GetRenderOrigin() ), m_flSkullYaw, m_flSkullPitch,
									   m_iKind == STEVE_FIREBALL_SKULL_DANGEROUS, SteveTeamColor( GetTeamNumber() ), quads );
		SteveDrawQuads( quads, GetRenderOrigin() );
		return 1;
	}
	if ( m_iKind == STEVE_FIREBALL_WIND_CHARGE )
	{
		// WindChargeRenderer: the spinning model, not the item sprite.
		steve::appendWindChargeQuads( SourceToSteve( GetRenderOrigin() ), gpGlobals->curtime / STEVE_TICK_INTERVAL, quads );
		SteveDrawQuads( quads, GetRenderOrigin() );
		return 1;
	}
	// A ghast's is drawn at Minecraft's size for it (SpriteRenderer scale 3: 1.5 blocks).
	SteveAppendSprite( GetRenderOrigin(), m_iKind == STEVE_FIREBALL_GHAST ? 1.5f : 1.0f,
					   steve::fireChargeTexture( SteveTeamColor( GetTeamNumber() ) ), quads );
	if ( quads.empty() )
		return 0;
	SteveDrawQuad_t dq;
	dq.quad = quads[0];
	dq.color.r = dq.color.g = dq.color.b = dq.color.a = 255;
	CMatRenderContextPtr pRenderContext( materials );
	SteveDrawBatch( pRenderContext, SteveMaterial( dq.quad.texture, dq.quad.color ), &dq, 1 );
	return 1;
}

void C_SteveFireballEntity::GetRenderBounds( Vector &mins, Vector &maxs )
{
	const float h = 0.75f * STEVE_BLOCK_HU;
	mins.Init( -h, -h, -h );
	maxs.Init( h, h, h );
}

//-----------------------------------------------------------------------------
// First person: Minecraft's right arm and the held item (FirstPersonRenderer), drawn by a
// client-only entity in the view model pass in place of the weapon view model. View space is
// Minecraft's: +x right, +y up, -z forward, the eye at the origin.
//-----------------------------------------------------------------------------
extern float SteveSwingProgress();
extern float SteveSwingProgressOf( C_TFPlayer *pPlayer );
extern int SteveDrawTicks();
extern int SteveHeldSlot();
ConVar steve_hand_scale( "steve_hand_scale", "32", FCVAR_ARCHIVE, "Source units per Minecraft block for Steve's first-person hand." );
ConVar steve_leather_armor( "steve_leather_armor", "1", FCVAR_ARCHIVE, "Draw the team-coloured leather armour on Crafters wearing an account skin. 0 turns it off for everyone, whatever the two below say." );
ConVar steve_leather_armor_team( "steve_leather_armor_team", "1", FCVAR_ARCHIVE, "Leather armour on account-skin Crafters on your team (needs steve_leather_armor 1)." );
ConVar steve_leather_armor_enemy( "steve_leather_armor_enemy", "1", FCVAR_ARCHIVE, "Leather armour on account-skin Crafters on the other team (needs steve_leather_armor 1)." );
ConVar steve_show_arm( "steve_show_arm", "1", FCVAR_ARCHIVE, "Draw Steve's first-person arm." );
ConVar steve_hand_bob( "steve_hand_bob", "1", FCVAR_ARCHIVE, "Apply Minecraft's walk bob and view sway to Steve's first-person hand." );
ConVar steve_show_item( "steve_show_item", "1", FCVAR_ARCHIVE, "Draw the held item in Steve's first-person hand." );

class C_SteveHandEntity : public C_BaseEntity
{
public:
	DECLARE_CLASS( C_SteveHandEntity, C_BaseEntity );

	virtual bool ShouldDraw() OVERRIDE { return true; }
	virtual const Vector &GetRenderOrigin() OVERRIDE { return MainViewOrigin(); }
	virtual const QAngle &GetRenderAngles() OVERRIDE { return MainViewAngles(); }
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE
	{
		mins.Init( -64, -64, -64 );
		maxs.Init( 64, 64, 64 );
	}
	virtual int DrawModel( int flags ) OVERRIDE;
};

static void SteveHandToWorld( std::vector< steve::Quad > &quads )
{
	const Vector vecOrigin = MainViewOrigin();
	Vector vecForward, vecRight, vecUp;
	AngleVectors( MainViewAngles(), &vecForward, &vecRight, &vecUp );
	const float flScale = steve_hand_scale.GetFloat();
	for ( size_t i = 0; i < quads.size(); ++i )
	{
		for ( int v = 0; v < 4; ++v )
		{
			steve::MeshVertex &mv = quads[i].v[v];
			const Vector world = vecOrigin + vecForward * ( -mv.z * flScale ) + vecRight * ( mv.x * flScale ) + vecUp * ( mv.y * flScale );
			const steve::Vec3d g = SourceToSteve( world );
			mv.x = (float)g.x;
			mv.y = (float)g.y;
			mv.z = (float)g.z;
		}
	}
}

// Minecraft's first-person bobbing: GameRenderer.applyBobbing (the walk bob) and
// FirstPersonRenderer's arm sway (the hands lag behind the view), applied in view space.
static void SteveRotateView( steve::MeshVertex &v, int axis, float flDegrees )
{
	const float c = cosf( DEG2RAD( flDegrees ) ), s = sinf( DEG2RAD( flDegrees ) );
	const float x = v.x, y = v.y, z = v.z;
	if ( axis == 0 )		{ v.y = y * c - z * s; v.z = y * s + z * c; }
	else if ( axis == 1 )	{ v.x = x * c + z * s; v.z = -x * s + z * c; }
	else					{ v.x = x * c - y * s; v.y = x * s + y * c; }
}

static void SteveApplyHandBob( std::vector< steve::Quad > &quads, C_TFPlayer *pPlayer )
{
	static float s_flDist = 0.0f, s_flBob = 0.0f, s_flLastTime = 0.0f, s_flPitchBob = 0.0f, s_flYawBob = 0.0f;
	const float flNow = gpGlobals->curtime;
	const float ticks = clamp( ( flNow - s_flLastTime ) / STEVE_TICK_INTERVAL, 0.0f, 4.0f );
	s_flLastTime = flNow;

	const Vector vel = pPlayer->GetAbsVelocity();
	const float flBlocksPerTick = FastSqrt( vel.x * vel.x + vel.y * vel.y ) / STEVE_BLOCK_HU * STEVE_TICK_INTERVAL;
	const bool bGround = pPlayer->GetGroundEntity() != NULL;
	// distanceWalkedModified grows by 0.6 of the distance walked; cameraYaw eases toward min(speed, 0.1).
	if ( bGround )
		s_flDist += flBlocksPerTick * 0.6f * ticks;
	s_flBob += ( ( bGround ? MIN( flBlocksPerTick, 0.1f ) : 0.0f ) - s_flBob ) * MIN( 1.0f, 0.4f * ticks );

	const QAngle ang = MainViewAngles();
	const float flPitch = ang.x, flYaw = -ang.y;	// Minecraft's yaw turns the other way
	if ( s_flYawBob == 0.0f && s_flPitchBob == 0.0f )
	{
		s_flPitchBob = flPitch;
		s_flYawBob = flYaw;
	}
	s_flPitchBob += ( flPitch - s_flPitchBob ) * MIN( 1.0f, 0.5f * ticks );
	s_flYawBob += AngleDiff( flYaw, s_flYawBob ) * MIN( 1.0f, 0.5f * ticks );

	const float f1 = -s_flDist, f2 = s_flBob;
	const float tx = sinf( f1 * M_PI ) * f2 * 0.5f, ty = -fabsf( cosf( f1 * M_PI ) * f2 );
	const float rz = sinf( f1 * M_PI ) * f2 * 3.0f, rx = fabsf( cosf( f1 * M_PI - 0.2f ) * f2 ) * 5.0f;
	const float swayX = ( flPitch - s_flPitchBob ) * 0.1f, swayY = AngleDiff( flYaw, s_flYawBob ) * 0.1f;
	if ( !steve_hand_bob.GetBool() )
		return;
	static float s_flLog = 0.0f;
	if ( steve_hand_bob.GetInt() == 2 && gpGlobals->realtime > s_flLog )
	{
		s_flLog = gpGlobals->realtime + 1.0f;
		Msg( "steve_hand_bob: swayX %.2f swayY %.2f tx %.3f ty %.3f rx %.2f rz %.2f pitch %.1f/%.1f yaw %.1f/%.1f\n", swayX, swayY, tx, ty, rx, rz, flPitch, s_flPitchBob, flYaw, s_flYawBob );
	}
	for ( size_t i = 0; i < quads.size(); ++i )
	{
		for ( int v = 0; v < 4; ++v )
		{
			steve::MeshVertex &mv = quads[i].v[v];
			SteveRotateView( mv, 1, swayY );
			SteveRotateView( mv, 0, swayX );
			SteveRotateView( mv, 0, rx );
			SteveRotateView( mv, 2, rz );
			mv.x += tx;
			mv.y += ty;
		}
	}
}

// True while the hand entity is drawn (Steve, alive, first person); view.cpp then gives the view model
// Minecraft's field of view.
bool SteveDrawsFirstPersonHand()
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	return pPlayer && pPlayer->IsAlive() && pPlayer->IsPlayerClass( TF_CLASS_STEVE ) && !C_BasePlayer::ShouldDrawLocalPlayer();
}

extern IMaterial *SteveSkin_Get( C_TFPlayer *pPlayer, bool &bSlim );	// c_steve_skins.cpp

// ItemInHandRenderer.tick: the hand height eases toward 1 by at most 0.4 a tick, toward 0 while the item in the
// hand differs from the one selected, and the item shown swaps once it is nearly out of sight.
static float SteveEquipProgress( steve::HeldItem &shown, const steve::HeldItem selected )
{
	static float s_flHeight = 1.0f, s_flHeightPrev = 1.0f, s_flTickTime = 0.0f;
	static steve::HeldItem s_shown = steve::HeldItem::Bow;
	static bool s_bInit = false;
	const float flNow = gpGlobals->curtime;
	if ( !s_bInit || flNow - s_flTickTime > 1.0f || flNow < s_flTickTime )	// first draw, or after a respawn or pause
	{
		s_bInit = true;
		s_shown = selected;
		s_flHeight = s_flHeightPrev = 1.0f;
		s_flTickTime = flNow;
	}
	while ( flNow - s_flTickTime >= STEVE_TICK_INTERVAL )
	{
		s_flTickTime += STEVE_TICK_INTERVAL;
		s_flHeightPrev = s_flHeight;
		s_flHeight += clamp( ( s_shown == selected ? 1.0f : 0.0f ) - s_flHeight, -0.4f, 0.4f );
		if ( s_flHeight < 0.1f )
			s_shown = selected;
	}
	shown = s_shown;
	const float flPartial = ( flNow - s_flTickTime ) / STEVE_TICK_INTERVAL;
	return 1.0f - Lerp( flPartial, s_flHeightPrev, s_flHeight );
}

int C_SteveHandEntity::DrawModel( int flags )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	if ( !pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) || C_BasePlayer::ShouldDrawLocalPlayer() )
		return 0;

	steve::HeldItem item;
	const float flEquip = SteveEquipProgress( item, SteveHeldItem() );
	const float flSwing = SteveSwingProgress();

	std::vector< steve::Quad > quads;
	bool bSlim = false;
	IMaterial *pSkin = SteveSkin_Get( pPlayer, bSlim );	// your account skin on your own arm
	// FirstPersonRenderer.renderArmWithItem draws the bare arm only when the hand is empty.
	if ( steve_show_arm.GetBool() && !steve_show_item.GetBool() )
		steve::appendFirstPersonArmQuads( flSwing, flEquip, quads, bSlim );
	if ( steve_show_item.GetBool() )
	{
		steve::HeldPose pose;
		pose.swingProgress = flSwing;
		pose.equipProgress = flEquip;
		pose.drawTicks = ( item == steve::HeldItem::Bow || item == steve::HeldItem::Crossbow ) ? (float)SteveDrawTicks() : -1.0f;
		pose.crossbowLoaded = item == steve::HeldItem::Crossbow && pPlayer->IsSteveCrossbowLoaded();
		steve::appendHeldItemQuads( item, SteveTeamColor( pPlayer->GetTeamNumber() ), pose, quads );
	}
	SteveApplyHandBob( quads, pPlayer );
	SteveHandToWorld( quads );
	SteveDrawQuads( quads, MainViewOrigin(), 1.0f, NULL, false, pSkin );
	return 1;
}

// Opaque-pixel masks of the held sprites (written by the asset extractor) so they can be extruded.
static void SteveLoadSpriteMasks()
{
	CUtlBuffer buf( 0, 0, CUtlBuffer::TEXT_BUFFER );
	if ( !filesystem->ReadFile( "scripts/steve_sprite_masks.txt", "GAME", buf ) )
	{
		Warning( "steve: scripts/steve_sprite_masks.txt not found; held items will be flat (run tools/extract_minecraft_assets.py)\n" );
		return;
	}
	int nLoaded = 0;
	buf.PutChar( '\0' );
	const char *p = (const char *)buf.Base();
	while ( p && *p )
	{
		const char *pEnd = strchr( p, '\n' );
		const int len = pEnd ? (int)( pEnd - p ) : (int)strlen( p );
		char name[64];
		int w = 0, h = 0, used = 0;
		if ( len > 0 && sscanf( p, "%63s %d %d%n", name, &w, &h, &used ) == 3 && w > 0 && h > 0 )
		{
			const char *pBits = p + used;
			while ( pBits < p + len && *pBits == ' ' )
				++pBits;
			if ( p + len - pBits >= w * h )
			{
				std::vector< unsigned char > opaque( (size_t)w * h );
				for ( int i = 0; i < w * h; ++i )
					opaque[i] = pBits[i] == '1';
				steve::setSpriteMask( name, w, h, opaque );
				++nLoaded;
				DevMsg( "steve: sprite mask %s %dx%d\n", name, w, h );
			}
		}
		p = pEnd ? pEnd + 1 : NULL;
	}
	Msg( "steve: loaded %d held-item sprite masks\n", nLoaded );
}

//-----------------------------------------------------------------------------
// Placement preview: a white silhouette of the held block in the cell a right click would place it in.
// The server's checks run here through the shared helpers (steve_grid.h), except no-build zones,
// which the client can't see. A client-only translucent entity so it draws even with no blocks in view.
//-----------------------------------------------------------------------------
ConVar steve_place_preview( "steve_place_preview", "1", FCVAR_ARCHIVE, "Show a silhouette where the held block would be placed." );

// Where he can't build, as the server sends it (SteveZone_t, steve_shots.h): the active no-build zones and respawn
// rooms, which only the server has, and the attackers' setup lock, which the game rules give both.
extern ConVar steve_ignore_nobuild;
extern ConVar tf_attack_defend_map;	// the server sets it from IsAttackDefenseMode, which only it can work out

void __MsgFunc_SteveNoBuild( bf_read &msg )
{
	if ( msg.ReadByte() )
		s_Zones.RemoveAll();
	const int n = msg.ReadByte();
	for ( int i = 0; i < n && !msg.IsOverflowed(); ++i )
	{
		SteveZone_t z;
		z.mins.x = msg.ReadFloat();
		z.mins.y = msg.ReadFloat();
		z.mins.z = msg.ReadFloat();
		z.maxs.x = msg.ReadFloat();
		z.maxs.y = msg.ReadFloat();
		z.maxs.z = msg.ReadFloat();
		z.iTeam = msg.ReadByte();
		z.bRespawn = msg.ReadByte() != 0;
		s_Zones.AddToTail( z );
	}
}
USER_MESSAGE_REGISTER( SteveNoBuild );

// steve_grid_server.cpp's SteveSetupLocked: the attackers can't build (or burn) anything during setup.
static bool SteveClientSetupLocked( C_TFPlayer *pPlayer )
{
	return !steve_ignore_nobuild.GetBool() && TFGameRules() && TFGameRules()->InSetup() && tf_attack_defend_map.GetBool() && pPlayer->GetTeamNumber() == TF_TEAM_BLUE;
}

// steve_grid_server.cpp's CSteveServerHooks::isNoBuildZone, for this client's player.
static bool SteveClientNoBuild( C_TFPlayer *pPlayer, const steve::BlockPos &cell )
{
	if ( steve_ignore_nobuild.GetBool() )
		return false;
	if ( SteveClientSetupLocked( pPlayer ) )
		return true;
	const Vector c = SteveCellCenter( cell );
	for ( int i = 0; i < s_Zones.Count(); ++i )
	{
		const SteveZone_t &z = s_Zones[i];
		if ( c.x < z.mins.x || c.y < z.mins.y || c.z < z.mins.z || c.x > z.maxs.x || c.y > z.maxs.y || c.z > z.maxs.z )
			continue;
		if ( z.bRespawn || !z.iTeam || z.iTeam == pPlayer->GetTeamNumber() )
			return true;
	}
	return false;
}

// Where the Spawn Egg Chicken puts a mob, if the server's own spawn checks (SteveServer_SpawnSite: no-build zones, respawn rooms, the
// nav mesh, room for it) say it can go there. The spot is this client's own (steve_shots.h SteveMobSpawnSite, the code the server
// runs too), which follows his aim smoothly, or the server's when this one finds none.
static bool SteveClientEggSite( C_TFPlayer *pPlayer, int iMob, Vector &vecPos )
{
	Vector vecServer;
	if ( !pPlayer->GetSteveEggSite( vecServer ) )
		return false;
	char szFail[200];
	if ( !SteveMobSpawnSite( pPlayer, (steve::MobType)iMob, steve_mob_spawn_reach.GetFloat(), vecPos, szFail, sizeof( szFail ) ) )
		vecPos = vecServer;
	return true;
}

class CSteveClientPlacement : public steve::PlacementWorld
{
public:
	explicit CSteveClientPlacement( C_TFPlayer *pPlayer ) : m_pPlayer( pPlayer ) {}
	virtual bool isPlayerInside( const steve::AABB &box ) const OVERRIDE { return Steve_PlayerInBox( box ); }
	virtual bool isNoBuildZone( const steve::BlockPos &cell ) const OVERRIDE { return SteveClientNoBuild( m_pPlayer, cell ); }
	virtual bool intersectsWorldGeometry( const steve::AABB &box ) const OVERRIDE { return Steve_IntersectsWorldGeometry( box ); }
	virtual bool worldSupportsFloor( const steve::BlockPos &cell ) const OVERRIDE { return Steve_WorldSupportsFloor( cell ); }
	virtual bool worldSupportsWall( const steve::BlockPos &wallCell, steve::Direction face ) const OVERRIDE { return Steve_WorldSupportsWall( wallCell, face ); }
	virtual bool canAfford( steve::BlockState state ) const OVERRIDE
	{
		// Metal the predicted placements will take isn't off the networked count yet.
		C_SteveGrid *pGrid = C_SteveGrid::Get();
		return m_pPlayer->GetAmmoCount( TF_AMMO_METAL ) - ( pGrid ? pGrid->PredictedMetalSpend() : 0 ) >= Steve_CostOf( state );
	}
private:
	C_TFPlayer *m_pPlayer;
};

class C_StevePlaceGhost : public C_BaseEntity
{
public:
	DECLARE_CLASS( C_StevePlaceGhost, C_BaseEntity );

	virtual bool ShouldDraw() OVERRIDE { return true; }
	virtual const Vector &GetRenderOrigin() OVERRIDE { return MainViewOrigin(); }
	virtual const QAngle &GetRenderAngles() OVERRIDE { return vec3_angle; }
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE
	{
		// Anything within reach of the eye.
		const float r = 16.0f * STEVE_BLOCK_HU;
		mins.Init( -r, -r, -r );
		maxs.Init( r, r, r );
	}
	virtual int DrawModel( int flags ) OVERRIDE;
};

// Quads of an axis-aligned box in grid space, using tmpl's material and texture.
static void SteveAddBox( const steve::Quad &tmpl, const float lo[3], const float hi[3], std::vector< steve::Quad > &out )
{
	for ( int k = 0; k < 3; ++k )
	{
		const int i = ( k + 1 ) % 3, j = ( k + 2 ) % 3;
		for ( int side = 0; side < 2; ++side )
		{
			const float c = side ? hi[k] : lo[k];
			const float corner[4][2] = { { lo[i], lo[j] }, { hi[i], lo[j] }, { hi[i], hi[j] }, { lo[i], hi[j] } };
			steve::Quad q = tmpl;
			for ( int v = 0; v < 4; ++v )
			{
				float p[3];
				p[k] = c;
				p[i] = corner[v][0];
				p[j] = corner[v][1];
				q.v[v].x = p[0];
				q.v[v].y = p[1];
				q.v[v].z = p[2];
			}
			out.push_back( q );
		}
	}
}

// The cell's twelve edges as thin bars, so the placement preview is an outline rather than a solid block.
static void SteveCellOutline( const steve::BlockPos &cell, const steve::Quad &tmpl, std::vector< steve::Quad > &out )
{
	const float t = 0.25f / STEVE_BLOCK_HU;	// half the bar's width: 0.5 HU across
	const float base[3] = { (float)cell.x, (float)cell.y, (float)cell.z };
	for ( int a = 0; a < 3; ++a )
	{
		const int b = ( a + 1 ) % 3, c = ( a + 2 ) % 3;
		for ( int ob = 0; ob < 2; ++ob )
			for ( int oc = 0; oc < 2; ++oc )
			{
				float lo[3], hi[3];
				lo[a] = base[a];
				hi[a] = base[a] + 1.0f;
				lo[b] = base[b] + ob - t;
				hi[b] = base[b] + ob + t;
				lo[c] = base[c] + oc - t;
				hi[c] = base[c] + oc + t;
				SteveAddBox( tmpl, lo, hi, out );
			}
	}
}

// What a right click would do with the held block right now, as far as the client can tell: the server's checks through
// the shared helpers (with the no-build zones the server sent). -1 for anything that isn't a placed block, and for
// aiming at a rail, which a right click rides instead; otherwise the steve::PlaceResult, and, if Placed, the cell
// (and the state that goes in). *pbSilent is set when the server wouldn't say anything about a refusal.
static int SteveClientPlacement( C_TFPlayer *pPlayer, steve::DyeColor color, steve::BlockPos &cell, steve::BlockState &state, bool *pbSilent = NULL )
{
	C_SteveGrid *pGrid = C_SteveGrid::Get();
	if ( !pGrid )
		return -1;
	steve::BlockType type;
	steve::RailSlope slope = steve::RailSlope::Flat;
	switch ( SteveHeldItem() )
	{
	case steve::HeldItem::Wool: type = steve::BlockType::Wool; break;
	case steve::HeldItem::Ice: type = steve::BlockType::Ice; break;
	case steve::HeldItem::Planks: type = steve::BlockType::Planks; break;
	case steve::HeldItem::EndStone: type = steve::BlockType::EndStone; break;
	case steve::HeldItem::Obsidian: type = steve::BlockType::Obsidian; break;
	case steve::HeldItem::Tnt: type = steve::BlockType::Tnt; break;
	case steve::HeldItem::Rail: type = steve::BlockType::Rail; break;
	case steve::HeldItem::Ladder: type = steve::BlockType::Ladder; break;
	case steve::HeldItem::RailUp: type = steve::BlockType::Rail; slope = steve::RailSlope::Up; break;
	case steve::HeldItem::RailDown: type = steve::BlockType::Rail; slope = steve::RailSlope::Down; break;
	default: return -1;
	}
	// Right-clicking a rail with anything but rails rides it (steve_weapons_server.cpp), so nothing is placed.
	steve::PlacementHit aim;
	if ( type != steve::BlockType::Rail && !( pPlayer->m_nButtons & IN_DUCK ) && Steve_PointedAt( pPlayer, aim ) &&
		 aim.layer == steve::PlacementHit::Layer::Grid && pGrid->Grid().getBlockState( aim.gridPos ).isRail() )
		return -1;

	state = steve::stateForPlacement( type, color );
	CSteveClientPlacement world( pPlayer );
	steve::PlacementHit used;
	return (int)Steve_FindPlacement( world, pPlayer, state, used, &cell, pbSilent, slope, &state );
}

int C_StevePlaceGhost::DrawModel( int flags )
{
	C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
	C_SteveGrid *pGrid = C_SteveGrid::Get();
	if ( !steve_place_preview.GetBool() || !pGrid || !pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
		return 0;
	steve::BlockState state;
	steve::BlockPos cell;
	if ( SteveClientPlacement( pPlayer, steve::DyeColor::White, cell, state ) != (int)steve::PlaceResult::Placed )
		return 0;

	std::vector< steve::Quad > block;
	steve::appendBlockQuads( NULL, cell, state, block );
	if ( block.empty() )
		return 0;
	std::vector< steve::Quad > quads;
	SteveCellOutline( cell, block[0], quads );
	IMaterial *pWhite = materials->FindMaterial( "steve/place_ghost", TEXTURE_GROUP_OTHER );
	SteveDrawQuads( quads, SteveCellCenter( cell ), 1.0f, pWhite );
	return 1;
}

static C_StevePlaceGhost *s_pStevePlaceGhost = NULL;

//-----------------------------------------------------------------------------
// Predicted mobs. A spawn egg shows its mob at the spot the server will put it (steve_shots.h SteveMobSpawnSite) the
// moment it's used, standing there until the server's own mob arrives, which takes its place, or the server refuses
// (no nav mesh, a no-build zone) and it goes.
//-----------------------------------------------------------------------------
int SteveDrawMob( steve::MobType type, const steve::MobPose &pose, const Vector &vecLightPos, bool bHurt, bool bOnFire, float flAlpha = 1.0f );
extern int SteveEggPick();
extern void SteveEggPlaced();

class C_SteveMobGhost : public C_BaseEntity
{
public:
	DECLARE_CLASS( C_SteveMobGhost, C_BaseEntity );

	C_SteveMobGhost() : m_Type( steve::MobType::Zombie ), m_flYaw( 0.0f ), m_flMadeAt( 0.0 ) {}
	virtual bool ShouldDraw() OVERRIDE { return true; }
	virtual RenderGroup_t GetRenderGroup() OVERRIDE { return RENDER_GROUP_TRANSLUCENT_ENTITY; }
	virtual ShadowType_t ShadowCastType() OVERRIDE { return SHADOWS_NONE; }
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE
	{
		SteveMobBounds( m_Type, mins, maxs );
		const float flReach = MAX( maxs.z, STEVE_BLOCK_HU );	// as the mob's own
		mins.x = mins.y = -flReach;
		maxs.x = maxs.y = flReach;
		mins.z = m_Type == steve::MobType::Ghast ? -maxs.z : mins.z;
	}
	virtual int DrawModel( int flags ) OVERRIDE
	{
		if ( !( flags & STUDIO_RENDER ) && !( flags & STUDIO_TRANSPARENCY ) )
			return 0;
		steve::MobPose pose;
		pose.position = SourceToSteve( GetAbsOrigin() );
		pose.bodyYaw = -90.0f - m_flYaw;	// Source yaw to Minecraft yaw
		pose.ageInTicks = gpGlobals->curtime / STEVE_TICK_INTERVAL;
		pose.team = SteveTeamColor( GetTeamNumber() );
		const steve::MobStats &stats = steve::mobStats( m_Type );
		return SteveDrawMob( m_Type, pose, GetAbsOrigin() + Vector( 0, 0, stats.height * 0.5f * STEVE_BLOCK_HU ), false, false );
	}
	virtual void ClientThink() OVERRIDE
	{
		INetChannelInfo *pNet = engine->GetNetChannelInfo();
		const float flRoundTrip = pNet ? pNet->GetLatency( FLOW_OUTGOING ) + pNet->GetLatency( FLOW_INCOMING ) : 0.0f;
		if ( Plat_FloatTime() - m_flMadeAt > flRoundTrip + 0.8 )
			Release();	// the server didn't make one
	}

	steve::MobType m_Type;
	float m_flYaw;
	double m_flMadeAt;
};
static CUtlVector< EHANDLE > s_MobGhosts;

static void SteveSpawnMobGhost( C_TFPlayer *pOwner, steve::MobType type, const Vector &vecPos )
{
	C_SteveMobGhost *pGhost = new C_SteveMobGhost;
	if ( !pGhost->InitializeAsClientEntity( NULL, RENDER_GROUP_TRANSLUCENT_ENTITY ) )
	{
		pGhost->Release();
		return;
	}
	pGhost->m_Type = type;
	pGhost->m_flYaw = pOwner->EyeAngles().y;	// mobs from an egg face the way he does, as in Minecraft
	pGhost->m_flMadeAt = Plat_FloatTime();
	pGhost->ChangeTeam( pOwner->GetTeamNumber() );
	pGhost->SetOwnerEntity( pOwner );
	pGhost->SetAbsOrigin( vecPos );
	pGhost->SetAbsAngles( QAngle( 0, pGhost->m_flYaw, 0 ) );
	pGhost->SetNextClientThink( CLIENT_THINK_ALWAYS );
	s_MobGhosts.AddToTail( EHANDLE( pGhost ) );
}

//-----------------------------------------------------------------------------
// The Spawn Egg Chicken's picked mob, see-through where a right click would put it and facing away from him, as the placed
// mob does. Like C_StevePlaceGhost it draws itself in world space from wherever the player aims. Nothing shows when the
// spot is no good: the mob's whole hitbox has to fit there (SteveMobSpawnSite), so a ghast doesn't overlap a wall.
//-----------------------------------------------------------------------------
class C_SteveEggPreview : public C_BaseEntity
{
public:
	DECLARE_CLASS( C_SteveEggPreview, C_BaseEntity );

	virtual bool ShouldDraw() OVERRIDE { return true; }
	virtual const Vector &GetRenderOrigin() OVERRIDE { return MainViewOrigin(); }
	virtual const QAngle &GetRenderAngles() OVERRIDE { return vec3_angle; }
	virtual ShadowType_t ShadowCastType() OVERRIDE { return SHADOWS_NONE; }
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE
	{
		const float r = 16.0f * STEVE_BLOCK_HU;
		mins.Init( -r, -r, -r );
		maxs.Init( r, r, r );
	}
	virtual int DrawModel( int flags ) OVERRIDE
	{
		C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
		const int iMob = SteveEggPick();
		Vector vecPos;
		if ( !pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) || !SteveMobPlayable( iMob ) ||
			 SteveHeldItem() != steve::HeldItem::SpawnEggChicken || !SteveClientEggSite( pPlayer, iMob, vecPos ) )
			return 0;
		steve::MobPose pose;
		pose.position = SourceToSteve( vecPos );
		pose.bodyYaw = -90.0f - pPlayer->EyeAngles().y;	// Source yaw to Minecraft yaw
		pose.ageInTicks = gpGlobals->curtime / STEVE_TICK_INTERVAL;
		pose.team = SteveTeamColor( pPlayer->GetTeamNumber() );
		const steve::MobStats &stats = steve::mobStats( (steve::MobType)iMob );
		return SteveDrawMob( (steve::MobType)iMob, pose, vecPos + Vector( 0, 0, stats.height * 0.5f * STEVE_BLOCK_HU ), false, false, 0.5f );
	}
};
static C_SteveEggPreview *s_pSteveEggPreview = NULL;

// One of Steve's mobs has arrived from the server: if it's one this client showed at once, that one's job is done.
void SteveMobArrived( C_BaseEntity *pMob, int iType )
{
	C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
	if ( !pLocal || pMob->GetOwnerEntity() != pLocal )
		return;
	for ( int i = 0; i < s_MobGhosts.Count(); ++i )
	{
		C_SteveMobGhost *pGhost = static_cast< C_SteveMobGhost * >( s_MobGhosts[i].Get() );
		if ( !pGhost )
		{
			s_MobGhosts.Remove( i-- );
			continue;
		}
		if ( (int)pGhost->m_Type != iType || ( pGhost->GetAbsOrigin() - pMob->GetNetworkOrigin() ).Length() > 4.0f * STEVE_BLOCK_HU )
			continue;
		pGhost->Release();
		s_MobGhosts.Remove( i );
		return;
	}
}

//-----------------------------------------------------------------------------
// Predicted flint and steel (SteveServer_Ignite). Fire he lights is drawn at once, and TNT he lights is a primed
// TNT at once, standing where the block was until the server's own arrives and takes its place.
//-----------------------------------------------------------------------------
static bool SteveClientAimsRail( C_TFPlayer *pPlayer, C_SteveGrid *pGrid );

class C_SteveTntGhost : public C_BaseEntity
{
public:
	DECLARE_CLASS( C_SteveTntGhost, C_BaseEntity );

	C_SteveTntGhost() : m_flMadeAt( 0.0 ) {}
	virtual bool ShouldDraw() OVERRIDE { return true; }
	virtual RenderGroup_t GetRenderGroup() OVERRIDE { return RENDER_GROUP_TRANSLUCENT_ENTITY; }
	virtual ShadowType_t ShadowCastType() OVERRIDE { return SHADOWS_NONE; }
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE
	{
		const float h = 0.7f * STEVE_BLOCK_HU;
		mins.Init( -h, -h, -0.2f * STEVE_BLOCK_HU );
		maxs.Init( h, h, 1.2f * STEVE_BLOCK_HU );
	}
	// C_SteveTntEntity::DrawModel, with the fuse counted from when this was lit.
	virtual int DrawModel( int flags ) OVERRIDE
	{
		const double flAge = Plat_FloatTime() - m_flMadeAt;
		const int nTicks = (int)( flAge / STEVE_TICK_INTERVAL );
		const float partial = (float)( flAge / STEVE_TICK_INTERVAL - nTicks );
		const steve::PrimedTntLook look = steve::primedTntLook( MAX( 0, steve::SteveWorld::kTntFuse - nTicks ), partial );
		std::vector< steve::Quad > quads;
		steve::appendPrimedTntQuads( SourceToSteve( GetAbsOrigin() ), look.scale, quads, GetTeamNumber() == TF_TEAM_BLUE );
		const Vector center = GetAbsOrigin() + Vector( 0, 0, STEVE_BLOCK_HU * 0.5f );
		SteveDrawQuads( quads, center );
		if ( look.flashAlpha > 0.0f )
			SteveDrawQuads( quads, center, look.flashAlpha, SteveFlashMaterial() );
		return 1;
	}
	virtual void ClientThink() OVERRIDE
	{
		INetChannelInfo *pNet = engine->GetNetChannelInfo();
		const float flRoundTrip = pNet ? pNet->GetLatency( FLOW_OUTGOING ) + pNet->GetLatency( FLOW_INCOMING ) : 0.0f;
		if ( Plat_FloatTime() - m_flMadeAt > flRoundTrip + 0.8 )
			Release();	// the server didn't light it
	}

	double m_flMadeAt;
};
static CUtlVector< EHANDLE > s_TntGhosts;

static void SteveSpawnTntGhost( C_TFPlayer *pOwner, const steve::BlockPos &cell )
{
	C_SteveTntGhost *pGhost = new C_SteveTntGhost;
	if ( !pGhost->InitializeAsClientEntity( NULL, RENDER_GROUP_TRANSLUCENT_ENTITY ) )
	{
		pGhost->Release();
		return;
	}
	pGhost->m_flMadeAt = Plat_FloatTime();
	pGhost->ChangeTeam( pOwner->GetTeamNumber() );
	pGhost->SetAbsOrigin( SteveToSource( steve::Vec3d{ cell.x + 0.5, (double)cell.y, cell.z + 0.5 } ) );	// primeTnt: centred, feet at the block's floor
	pGhost->SetNextClientThink( CLIENT_THINK_ALWAYS );
	s_TntGhosts.AddToTail( EHANDLE( pGhost ) );
}

// A primed TNT has arrived from the server: the one this client showed at once, if it's that, goes.
void SteveTntArrived( C_BaseEntity *pTnt )
{
	for ( int i = 0; i < s_TntGhosts.Count(); ++i )
	{
		C_BaseEntity *pGhost = s_TntGhosts[i].Get();
		if ( !pGhost )
		{
			s_TntGhosts.Remove( i-- );
			continue;
		}
		if ( ( pGhost->GetAbsOrigin() - pTnt->GetNetworkOrigin() ).Length() > 1.5f * STEVE_BLOCK_HU )
			continue;
		pGhost->Release();
		s_TntGhosts.Remove( i );
		return;
	}
}

// SteveWorld::igniteTeam on the client's own copy of the blocks and the map's brushes, whose answer is what the server's
// will be. Its fire is drawn at once; the copy itself is left as it was, since the server's messages are what keep the fires.
static bool SteveClientLightFire( C_TFPlayer *pPlayer, C_SteveGrid *pGrid, const steve::BlockPos &cell, steve::Direction into )
{
	if ( pGrid->HasFireAt( cell ) )
		return false;
	steve::SteveWorld &world = pGrid->ClientWorld();
	world.extinguish( cell );	// whatever the copy remembers of an earlier fire here
	world.takeFireChanges();
	const bool bLit = world.igniteTeam( cell, into, steve::BlockOwner{ pPlayer->entindex(), pPlayer->GetTeamNumber() } );
	const std::vector< steve::FireChange > changes = world.takeFireChanges();
	world.extinguish( cell );
	world.takeFireChanges();
	if ( !bLit )
		return false;
	for ( size_t i = 0; i < changes.size(); ++i )
	{
		if ( changes[i].lit && changes[i].pos == cell )
			pGrid->PredictFire( changes[i] );
	}
	return true;
}

static void SteveClientIgnite( C_TFPlayer *pPlayer, C_SteveGrid *pGrid )
{
	if ( SteveClientAimsRail( pPlayer, pGrid ) || SteveClientSetupLocked( pPlayer ) )
		return;
	steve::PlacementHit hit;
	if ( !Steve_PointedAt( pPlayer, hit ) )
		return;
	bool bLit;
	Vector vecSound;
	if ( hit.layer == steve::PlacementHit::Layer::Grid )
	{
		vecSound = SteveCellCenter( hit.gridPos );
		if ( pGrid->Grid().getBlockState( hit.gridPos ).is( steve::BlockType::Tnt ) )
		{
			// TNTBlock.use with flint and steel: the block goes, and a primed TNT is there; it's heard being lit.
			pGrid->PredictBlock( hit.gridPos, steve::BlockState::air() );
			SteveSpawnTntGhost( pPlayer, hit.gridPos );
			SteveClientSound( "Steve.entity.tnt.primed", vecSound );
			bLit = true;
		}
		else
			bLit = SteveClientLightFire( pPlayer, pGrid, hit.gridPos.relative( hit.face ), steve::opposite( hit.face ) );
	}
	else
	{
		const steve::BlockPos cell = steve::targetCell( pGrid->Grid(), hit );
		vecSound = SteveCellCenter( cell );
		bLit = SteveClientLightFire( pPlayer, pGrid, cell, steve::opposite( hit.face ) );
	}
	if ( bLit )
		SteveClientSound( "Steve.item.flintandsteel.use", vecSound );
}

//-----------------------------------------------------------------------------
// Prediction of Steve's clicks. His clicks are IN_ATTACK and IN_ATTACK2 in the usercmd, and the server runs them
// in SteveServer_RunCommand (steve_weapons_server.cpp) once per command; this runs the same rules once per
// predicted command (C_TFPlayer::PostThink), so what a click does shows and sounds at once and the server's
// reply, a round trip later, only confirms it. Predicted: placing blocks, breaking blocks and the melee swing's
// sound (the server leaves the owner out of that sound and the place sound, UsePredictionRules). Everything
// else (arrows, pearls, fireballs, mobs, flint and steel, the deny sound) still waits for the server.
//-----------------------------------------------------------------------------
struct SteveClientCmd_t
{
	bool bPrimary, bSecondary;
	float flNextPlace;			// right-click repeat
	float flLastSwing;
	float flDrawStart;			// bow / crossbow draw start, 0 when not drawing
	bool bLoadStartPlayed, bLoadMidPlayed;	// the crossbow's string creaks at 20% and clicks at 50% of the charge
	bool bCrossbowSpent;		// the loaded crossbow was fired here and the server hasn't said so yet
	float flNextThrow;			// pearls, fireballs and wind charges have a cooldown
	float flFallPeakZ;			// the highest he has been since something last held him up (the mace's fall distance)
	float flNextEgg[ (int)steve::MobType::Count ];	// each mob's egg has its own
	bool bMining;
	steve::BlockPos mineCell;
	steve::BlockState mineState;
	float flMineProgress;
	float flNextMineTick;		// Minecraft mines once per 20 Hz tick
	float flMineDelayUntil;		// and waits 5 ticks after a block breaks
};
static SteveClientCmd_t s_SteveCmd;

// flPitch: 1 as recorded, 0 the soundscript's own.
static void SteveClientSound( const char *pszSound, const Vector &vecOrigin, float flPitch )
{
	CLocalPlayerFilter filter;
	EmitSound_t params;
	params.m_pSoundName = pszSound;
	params.m_pOrigin = &vecOrigin;
	if ( flPitch > 0.0f )
	{
		params.m_nPitch = clamp( (int)( flPitch * 100.0f + 0.5f ), 1, 255 );
		params.m_nFlags |= SND_CHANGE_PITCH;
	}
	C_BaseEntity::EmitSound( filter, SOUND_FROM_WORLD, params );
}

// Right-clicking a rail rides its cart (the server does that), whatever else is held, unless crouched.
static bool SteveClientAimsRail( C_TFPlayer *pPlayer, C_SteveGrid *pGrid )
{
	steve::PlacementHit aim;
	return !( pPlayer->m_nButtons & IN_DUCK ) && Steve_PointedAt( pPlayer, aim ) &&
		   aim.layer == steve::PlacementHit::Layer::Grid && pGrid->Grid().getBlockState( aim.gridPos ).isRail();
}

static void SteveClientPlace( C_TFPlayer *pPlayer, C_SteveGrid *pGrid, SteveClientCmd_t &c )
{
	if ( SteveHeldItem() == steve::HeldItem::FlintAndSteel )
	{
		if ( prediction->IsFirstTimePredicted() )
			SteveClientIgnite( pPlayer, pGrid );
		c.flNextPlace = gpGlobals->curtime + 0.1f;
		return;
	}
	steve::BlockPos cell;
	steve::BlockState state;
	bool bSilent = false;
	const int iResult = SteveClientPlacement( pPlayer, SteveTeamColor( pPlayer->GetTeamNumber() ), cell, state, &bSilent );
	if ( iResult == (int)steve::PlaceResult::Placed )
	{
		pGrid->PredictBlock( cell, state );
		SteveClientSound( SteveBlockPlaceSound( state ), SteveCellCenter( cell ) );
	}
	else if ( iResult > (int)steve::PlaceResult::Placed && !bSilent && iResult != (int)steve::PlaceResult::CannotAfford && prediction->IsFirstTimePredicted() )
	{
		// The refusal the server will make (a no-build zone, an occupied cell, a player in the way): heard at once, and the
		// server leaves him out of it. Metal it can't be sure of: the networked count lags his own placements.
		SteveClientDeny();
	}
	c.flNextPlace = gpGlobals->curtime + 0.1f;	// as the server's repeat
}

// The shots, flown at once on this client: started as the server will start its copies of them (steve_shots.h).
static void SteveClientShootArrows( C_TFPlayer *pPlayer, float flVelocity, const float *pSpread, int nArrows )
{
	C_SteveGrid *pGrid = C_SteveGrid::Get();
	int64_t seed;
	if ( !pGrid || !SteveShotSeed( seed ) )
		return;
	const SteveShot_t shot = SteveShotOf( pPlayer );
	steve::JavaRandom rng( seed );
	for ( int i = 0; i < nArrows; ++i )
	{
		SteveProjState_t st;
		st.pos = SteveShotArrowPos( shot );
		st.delta = SteveShotArrowDelta( shot, flVelocity, pSpread ? pSpread[i] : 0.0f, rng );
		SteveProjTick( pGrid, STEVE_PROJ_ARROW, st );	// the launch is an arrow's first tick, as on the server
		SteveSpawnPredictedShot( pPlayer, STEVE_PROJ_ARROW, 0, st );
	}
}

static void SteveClientThrowPearl( C_TFPlayer *pPlayer )
{
	int64_t seed;
	if ( !SteveShotSeed( seed ) )
		return;
	steve::JavaRandom rng( seed );
	SteveProjState_t st;
	SteveShotPearl( SteveShotOf( pPlayer ), rng, st.pos, st.delta );
	SteveSpawnPredictedShot( pPlayer, STEVE_PROJ_PEARL, 0, st );
}

static void SteveClientShootFireball( C_TFPlayer *pPlayer, bool bWindCharge )
{
	int64_t seed;
	if ( !SteveShotSeed( seed ) )
		return;
	steve::JavaRandom rng( seed );
	const steve::FireballState f = bWindCharge ? SteveShotWindCharge( SteveShotOf( pPlayer ), rng ) : SteveShotFireball( SteveShotOf( pPlayer ) );
	SteveProjState_t st;
	st.pos = f.pos;
	st.delta = f.delta;
	st.power = f.power;
	st.inertia = f.inertia;
	SteveSpawnPredictedShot( pPlayer, STEVE_PROJ_FIREBALL, bWindCharge ? STEVE_FIREBALL_WIND_CHARGE : STEVE_FIREBALL_STEVE, st );
}

// A right click that isn't a block: what SteveSecondaryDown does for the bow, crossbow, pearls, fireballs and wind
// charges: the sound, and the shot itself, flown at once.
static void SteveClientSecondaryDown( C_TFPlayer *pPlayer, C_SteveGrid *pGrid, SteveClientCmd_t &c, steve::HeldItem item )
{
	if ( SteveClientAimsRail( pPlayer, pGrid ) )
		return;
	if ( SteveHotbarKind( pPlayer, SteveHeldSlot() ) == STEVE_ITEM_SPAWN_EGG )
	{
		// SteveEggUse: the mob picked from the chicken's menu shows where the server will put it. Each mob has its own cooldown.
		const int iMob = SteveEggPick();
		if ( !SteveMobPlayable( iMob ) || gpGlobals->curtime < c.flNextEgg[iMob] || pPlayer->GetSteveCooldownFraction( 3 + iMob ) > 0.0f ||
			 pPlayer->GetSteveMobCount( iMob ) >= SteveMobCap( iMob ) )	// at its cap: the server refuses it
			return;
		Vector vecPos;
		if ( !SteveClientEggSite( pPlayer, iMob, vecPos ) )
			return;
		const float flLength = pPlayer->GetSteveCooldownLength( 3 + iMob );
		c.flNextEgg[iMob] = gpGlobals->curtime + ( flLength > 0.0f ? flLength : 3.0f );
		SteveSpawnMobGhost( pPlayer, (steve::MobType)iMob, vecPos );
		SteveEggPlaced();
		return;
	}
	const Vector eye = pPlayer->EyePosition();
	const char *pszThrow = NULL;
	int iAmmo = 0;
	switch ( item )
	{
	case steve::HeldItem::Crossbow:
		if ( pPlayer->IsSteveCrossbowLoaded() )
		{
			if ( !c.bCrossbowSpent )
			{
				SteveSetCrossbowLoaded( false );
				SteveClientSound( "Steve.item.crossbow.shoot", eye, 1.0f );
				SteveClientShootArrows( pPlayer, steve::kCrossbowVelocity, steve::kMultishotAngles.data(), 3 );
			}
			c.bCrossbowSpent = true;
			return;
		}
		// fall through: an unloaded crossbow draws like a bow
	case steve::HeldItem::Bow:
		c.flDrawStart = gpGlobals->curtime;
		return;
	case steve::HeldItem::EnderPearl:	pszThrow = "Steve.entity.ender_pearl.throw"; iAmmo = TF_AMMO_GRENADES1; break;	// steve_weapons_server.cpp STEVE_AMMO_PEARLS
	case steve::HeldItem::FireCharge:	pszThrow = "Steve.entity.ghast.shoot"; iAmmo = TF_AMMO_GRENADES2; break;		// STEVE_AMMO_FIREBALLS
	case steve::HeldItem::WindCharge:	pszThrow = "Steve.entity.wind_charge.throw"; iAmmo = TF_AMMO_GRENADES2; break;
	default: return;
	}
	if ( gpGlobals->curtime < c.flNextThrow || pPlayer->GetAmmoCount( iAmmo ) < 1 )
		return;
	// The cooldown the server told us the held slot has (the networked length follows its convar).
	const float flLength = pPlayer->GetSteveCooldownLength( SteveHeldSlot() );
	c.flNextThrow = gpGlobals->curtime + ( flLength > 0.0f ? flLength : 0.5f );
	SteveClientSound( pszThrow, eye );
	if ( item == steve::HeldItem::EnderPearl )
		SteveClientThrowPearl( pPlayer );
	else
		SteveClientShootFireball( pPlayer, item == steve::HeldItem::WindCharge );
}

// Letting go of a drawn bow shoots it (SteveBowUp).
static void SteveClientSecondaryUp( C_TFPlayer *pPlayer, SteveClientCmd_t &c, steve::HeldItem item )
{
	if ( c.flDrawStart <= 0.0f )
		return;
	const int ticks = (int)( ( gpGlobals->curtime - c.flDrawStart ) / STEVE_TICK_INTERVAL );
	c.flDrawStart = 0.0f;
	if ( item == steve::HeldItem::Crossbow )
	{
		// SteveBowUp: a full charge loads it (and takes a bolt); firing is the next click.
		if ( pPlayer->IsSteveCrossbowLoaded() || steve::crossbowChargeForTime( ticks ) < 1.0f || pPlayer->GetAmmoCount( TF_AMMO_SECONDARY ) < 1 )
			return;
		SteveSetCrossbowLoaded( true );
		// CrossbowItem.releaseUsing: pitch 1 / (random * 0.5 + 1) + 0.2.
		SteveClientSound( "Steve.item.crossbow.loading_end", pPlayer->EyePosition(), 1.0f / ( RandomFloat( 0.0f, 1.0f ) * 0.5f + 1.0f ) + 0.2f );
		return;
	}
	if ( item != steve::HeldItem::Bow || pPlayer->GetAmmoCount( TF_AMMO_PRIMARY ) < 1 )
		return;
	const float flPower = steve::bowPowerForTime( ticks );
	if ( !steve::bowCanFire( flPower ) )
		return;
	// BowItem.releaseUsing's pitch: 1 / (random * 0.4 + 1.2) + power * 0.5
	SteveClientSound( "Steve.entity.arrow.shoot", pPlayer->EyePosition(), 1.0f / ( RandomFloat( 0.0f, 1.0f ) * 0.4f + 1.2f ) + flPower * 0.5f );
	SteveClientShootArrows( pPlayer, steve::bowVelocity( flPower ), NULL, 1 );
}

// SteveMineStep: the block aimed at takes steve::miningProgressPerTick each tick, on top of the damage the server
// has told us it already has. The crack follows at once, and the block goes (with its sound) when it's full.
static void SteveClientMine( C_TFPlayer *pPlayer, C_SteveGrid *pGrid, SteveClientCmd_t &c )
{
	if ( gpGlobals->curtime < c.flNextMineTick )
		return;
	c.flNextMineTick = gpGlobals->curtime + STEVE_TICK_INTERVAL;
	// The server broke it first (our progress was behind): it left us out of the sound, so play it now.
	if ( c.bMining && pGrid->Grid().getBlockState( c.mineCell ).isAir() )
	{
		SteveClientSound( SteveBlockBreakSound( c.mineState ), SteveCellCenter( c.mineCell ) );
		c.bMining = false;
		c.flMineDelayUntil = gpGlobals->curtime + 5 * STEVE_TICK_INTERVAL;
	}
	steve::PlacementHit aim;
	if ( !Steve_PointedAt( pPlayer, aim ) || aim.layer != steve::PlacementHit::Layer::Grid )
	{
		c.bMining = false;
		return;
	}
	const steve::BlockState state = pGrid->Grid().getBlockState( aim.gridPos );
	if ( state.isAir() )
	{
		c.bMining = false;
		return;
	}
	if ( gpGlobals->curtime < c.flMineDelayUntil )
		return;
	if ( !c.bMining || !( c.mineCell == aim.gridPos ) )
	{
		c.bMining = true;
		c.mineCell = aim.gridPos;
		c.mineState = state;
		const std::map< steve::BlockPos, float, SteveBlockLess >::const_iterator it = s_BlockDamage.find( aim.gridPos );
		// The server rounds the damage it sends up to a percent; don't break the block a tick early for that.
		c.flMineProgress = it != s_BlockDamage.end() ? MAX( 0.0f, it->second - 0.01f ) : 0.0f;
	}
	c.flMineProgress += steve::miningProgressPerTick( state );
	if ( c.flMineProgress >= 1.0f )
	{
		SteveClientSound( SteveBlockBreakSound( state ), SteveCellCenter( aim.gridPos ) );
		pGrid->PredictBlock( aim.gridPos, steve::BlockState::air() );
		s_BlockDamage.erase( aim.gridPos );
		c.bMining = false;
		c.flMineDelayUntil = gpGlobals->curtime + 5 * STEVE_TICK_INTERVAL;
	}
	else
		s_BlockDamage[ aim.gridPos ] = MAX( s_BlockDamage[ aim.gridPos ], c.flMineProgress );
}

// SteveSwordSwing's mace smash: if the swing hits something (not the map, not a teammate) after a long enough fall, his
// fall stops and the wind burst bounces him now, in this command, as the server will in its run of it. The trace is
// against what he sees, which is what the server's lag compensation puts back, so the two mostly agree; when they don't,
// the server's word settles it (see SteveClientApplyEffects).
// When his last predicted melee swing was (real time), for the attack indicator; -1 when it isn't predicted.
static double s_flSwingRealTime = -1.0;

// How much of the held melee item's recharge is left (1 just swung, 0 ready), from his own predicted swing rather than
// the server's, so the attack indicator empties the moment he swings (hud_steve.cpp DrawAttackIndicator).
float SteveMeleeRechargeLeft( C_TFPlayer *pPlayer, int iSlot, float flRechargeTicks )
{
	if ( s_flSwingRealTime < 0.0 || flRechargeTicks <= 0.0f )
		return pPlayer->GetSteveCooldownFraction( iSlot );
	const float flLeft = 1.0f - (float)( Plat_FloatTime() - s_flSwingRealTime ) / ( flRechargeTicks * STEVE_TICK_INTERVAL );
	return clamp( flLeft, 0.0f, 1.0f );
}

static void SteveClientMaceSwing( C_TFPlayer *pPlayer, SteveClientCmd_t &c )
{
	if ( SteveHotbarKind( pPlayer, SteveHeldSlot() ) != STEVE_ITEM_MACE )
		return;
	const float flFall = SteveFallDistanceFrom( pPlayer, c.flFallPeakZ );
	if ( !steve::maceCanSmash( flFall ) )
		return;
	Vector fwd;
	AngleVectors( pPlayer->EyeAngles(), &fwd );
	const Vector start = pPlayer->EyePosition();
	const Vector end = start + fwd * steve_sword_reach.GetFloat() * STEVE_BLOCK_HU;
	const Vector ext( 10, 10, 10 );
	trace_t tr;
	CTraceFilterSimple filter( pPlayer, COLLISION_GROUP_NONE );
	UTIL_TraceHull( start, end, -ext, ext, MASK_SOLID, &filter, &tr );
	if ( !tr.m_pEnt || tr.m_pEnt->IsWorld() )
		return;
	if ( tr.m_pEnt->IsPlayer() && tr.m_pEnt->GetTeamNumber() == pPlayer->GetTeamNumber() )
		return;
	SteveSelfEffect_t e;
	e.id = e.applyCmd = pPlayer->CurrentCommandNumber();
	e.kind = STEVE_EFFECT_MACE;
	e.vecA = pPlayer->GetAbsOrigin();
	e.vecB.x = (float)SteveMaceSmashSound( tr.m_pEnt, flFall );
	SteveAddClientEffect( e, false );
	s_iPredictedSmashes[ s_iNextPredictedSmash++ % ARRAYSIZE( s_iPredictedSmashes ) ] = e.id;
	c.flFallPeakZ = pPlayer->GetAbsOrigin().z;
	SteveClientMaceVisuals( (int)e.vecB.x, e.vecA );
}

static void SteveClientClicks( C_TFPlayer *pPlayer )
{
	static ConVarRef cl_predictweapons( "cl_predictweapons" );
	if ( !pPlayer->IsLocalPlayer() || !prediction->IsFirstTimePredicted() )
		return;
	C_SteveGrid *pGrid = C_SteveGrid::Get();
	if ( !pGrid || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) || !cl_predictweapons.GetBool() )
	{
		s_SteveCmd = SteveClientCmd_t();
		s_bSteveMining = false;
		s_flSwingRealTime = -1.0;
		return;
	}
	SteveClientCmd_t &c = s_SteveCmd;
	// The losing team can't use items once the round is decided; the server reads that as released buttons.
	const bool bLoser = TFGameRules() && TFGameRules()->State_Get() == GR_STATE_TEAM_WIN && TFGameRules()->GetWinningTeam() != pPlayer->GetTeamNumber();
	const bool bSecondary = !bLoser && ( pPlayer->m_nButtons & IN_ATTACK2 ) != 0;
	const bool bPrimary = !bLoser && ( pPlayer->m_nButtons & IN_ATTACK ) != 0;
	const steve::HeldItem item = SteveHeldItem();
	const steve::MeleeTool *pTool = SteveMeleeTool( SteveHotbarKind( pPlayer, SteveHeldSlot() ) );
	if ( !pPlayer->IsSteveCrossbowLoaded() )
		c.bCrossbowSpent = false;

	// Right click first, as the server does. A press acts at once; placing then repeats while held.
	if ( bSecondary && !c.bSecondary )
		SteveClientSecondaryDown( pPlayer, pGrid, c, item );
	else if ( !bSecondary && c.bSecondary )
		SteveClientSecondaryUp( pPlayer, c, item );
	if ( bSecondary && ( !c.bSecondary || gpGlobals->curtime >= c.flNextPlace ) )
		SteveClientPlace( pPlayer, pGrid, c );
	c.bSecondary = bSecondary;

	SteveTrackFallPeak( pPlayer, c.flFallPeakZ );	// per command, as the server keeps it

	// CrossbowItem.onUseTick: the string creaks back at 20% of the charge and clicks at 50%.
	if ( item == steve::HeldItem::Crossbow && c.flDrawStart > 0.0f && !pPlayer->IsSteveCrossbowLoaded() )
	{
		const float flCharge = ( gpGlobals->curtime - c.flDrawStart ) / STEVE_TICK_INTERVAL / steve::kCrossbowChargeTicks;
		if ( flCharge < 0.2f )
			c.bLoadStartPlayed = c.bLoadMidPlayed = false;
		if ( flCharge >= 0.2f && !c.bLoadStartPlayed )
		{
			c.bLoadStartPlayed = true;
			SteveClientSound( "Steve.item.crossbow.loading_start", pPlayer->EyePosition() );
		}
		if ( flCharge >= 0.5f && !c.bLoadMidPlayed )
		{
			c.bLoadMidPlayed = true;
			SteveClientSound( "Steve.item.crossbow.loading_middle", pPlayer->EyePosition() );
		}
	}

	if ( pTool )
	{
		// Every melee item swings (SteveSwordSwing): on the press, then again each time its recharge is over.
		const float flRecharge = 20.0f / pTool->attackSpeed * STEVE_TICK_INTERVAL;
		if ( bPrimary && ( !c.bPrimary || gpGlobals->curtime - c.flLastSwing >= flRecharge ) )
		{
			c.flLastSwing = gpGlobals->curtime;
			s_flSwingRealTime = Plat_FloatTime();
			SteveClientSound( "Steve.entity.player.attack.strong", pPlayer->EyePosition() );
			SteveClientMaceSwing( pPlayer, c );
		}
		c.bMining = false;
	}
	else if ( bPrimary )
		SteveClientMine( pPlayer, pGrid, c );
	else
		c.bMining = false;
	c.bPrimary = bPrimary;
	s_bSteveMining = c.bMining;
	s_SteveMineCell = c.mineCell;
}

// The health a burst costs him that the server hasn't taken off yet, so his hearts and health drop as he's hit, not a
// round trip later. Each is dropped when his networked health falls, which is the server catching up, or after a while.
struct StevePendingDamage_t
{
	float flAmount;
	double flExpire;
};
static CUtlVector< StevePendingDamage_t > s_PendingDamage;
static int s_iHealthSeen = 0;

int C_TFPlayer::GetHealth() const
{
	if ( !s_PendingDamage.Count() || this != C_TFPlayer::GetLocalTFPlayer() || !IsPlayerClass( TF_CLASS_STEVE ) )
		return m_iHealth;
	// The server took some: what it took is no longer pending.
	float flTaken = m_iHealth < s_iHealthSeen ? (float)( s_iHealthSeen - m_iHealth ) : 0.0f;
	s_iHealthSeen = m_iHealth;
	float flPending = 0.0f;
	for ( int i = 0; i < s_PendingDamage.Count(); )
	{
		StevePendingDamage_t &d = s_PendingDamage[i];
		if ( flTaken > 0.0f )
		{
			const float flUsed = MIN( flTaken, d.flAmount );
			d.flAmount -= flUsed;
			flTaken -= flUsed;
		}
		if ( d.flAmount < 0.5f || Plat_FloatTime() > d.flExpire )
		{
			s_PendingDamage.Remove( i );
			continue;
		}
		flPending += d.flAmount;
		++i;
	}
	return MAX( 1, m_iHealth - (int)( flPending + 0.5f ) );
}

static void SteveAddPendingDamage( C_TFPlayer *pPlayer, float flAmount )
{
	if ( flAmount < 0.5f )
		return;
	INetChannelInfo *pNet = engine->GetNetChannelInfo();
	const float flRoundTrip = pNet ? pNet->GetLatency( FLOW_OUTGOING ) + pNet->GetLatency( FLOW_INCOMING ) : 0.0f;
	if ( !s_PendingDamage.Count() )
		s_iHealthSeen = pPlayer->IsSteveHealthNet();
	StevePendingDamage_t d;
	d.flAmount = flAmount;
	d.flExpire = Plat_FloatTime() + flRoundTrip + 0.6;
	s_PendingDamage.AddToTail( d );
}

// The effects of his shots' bursts that land at the end of this command. Every time it's predicted, not only the
// first: prediction re-runs the commands the server hasn't acknowledged, from the state it last sent, which has the
// effect only once the server has applied it.
//
// An effect the server hasn't confirmed yet (it hasn't burst yet, or it will apply it a command or two after this client
// works out it will) is applied at the first command of each run, if that is already past its own: the state the run starts
// from has nothing of it yet, and leaving it out would pull him back for the frames until the server's word comes (a
// "teleport"). One the server never confirms (its shot hit a player first) is dropped after the round trip.
static int s_iPrevCommand = 0;
static int s_iRunFirstCommand = 0;

static void SteveClientApplyEffects( C_TFPlayer *pPlayer )
{
	const int iCmd = pPlayer->CurrentCommandNumber();
	if ( iCmd <= s_iPrevCommand )
		s_iRunFirstCommand = iCmd;	// a new run of the unacknowledged commands: this is the first
	s_iPrevCommand = iCmd;
	if ( !s_ClientEffects.Count() )
		return;
	if ( !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
	{
		s_ClientEffects.RemoveAll();
		return;
	}
	INetChannelInfo *pNet = engine->GetNetChannelInfo();
	const double flRoundTrip = pNet ? pNet->GetLatency( FLOW_OUTGOING ) + pNet->GetLatency( FLOW_INCOMING ) : 0.0;
	for ( int i = 0; i < s_ClientEffects.Count(); )
	{
		SteveClientEffect_t &c = s_ClientEffects[i];
		const double flAge = Plat_FloatTime() - c.flAdded;
		// A smash lands in the very command it was swung in, and the server tells him before it acknowledges that command:
		// once the server's state is past it with no word, the server's swing missed.
		const bool bSmashMissed = c.e.kind == STEVE_EFFECT_MACE && !c.bConfirmed && s_iRunFirstCommand > c.e.applyCmd;
		if ( flAge > 4.0 || ( !c.bConfirmed && flAge > flRoundTrip + 0.4 ) || bSmashMissed )
		{
			s_ClientEffects.Remove( i );
			continue;
		}
		const int iAt = c.bConfirmed ? c.e.applyCmd : MAX( c.e.applyCmd, s_iRunFirstCommand );
		float flDamage = 0.0f;
		if ( iCmd == iAt && SteveApplySelfEffect( pPlayer, c.e, &flDamage ) && prediction->IsFirstTimePredicted() )
		{
			if ( c.e.kind == STEVE_EFFECT_PEARL )
				SteveClientSound( "Steve.entity.enderman.teleport", pPlayer->GetAbsOrigin() );
			if ( !c.bDamageShown )
			{
				c.bDamageShown = true;
				SteveAddPendingDamage( pPlayer, flDamage );
			}
		}
		++i;
	}
}

void SteveClient_RunCommand( C_TFPlayer *pPlayer )
{
	if ( !pPlayer->IsLocalPlayer() || !pPlayer->GetCurrentUserCommand() )
		return;
	SteveClientClicks( pPlayer );
	SteveClientApplyEffects( pPlayer );
}

static C_SteveHandEntity *s_pSteveHand = NULL;

// The client needs Steve's soundscript too: the server loads it (steve_grid_server.cpp), but sounds are resolved by name on both ends.
extern ISoundEmitterSystemBase *soundemitterbase;
class CSteveSoundOverrides : public CAutoGameSystem
{
public:
	CSteveSoundOverrides() : CAutoGameSystem( "CSteveSoundOverrides" ) {}
	virtual void LevelInitPreEntity() OVERRIDE
	{
		if ( filesystem->FileExists( "scripts/game_sounds_steve.txt", "GAME" ) )
			soundemitterbase->AddSoundOverrides( "scripts/game_sounds_steve.txt", true );
	}
};
static CSteveSoundOverrides s_SteveSoundOverrides;

class CSteveHandSystem : public CAutoGameSystemPerFrame
{
public:
	CSteveHandSystem() : CAutoGameSystemPerFrame( "CSteveHandSystem" ) {}
	// The hand and the placement previews (block and mob) sit at the camera, but the leaf system files a renderable
	// under the map leaves it was in when last told it moved, and only draws it while those leaves
	// are visible. Without this they stay filed where the camera was at level start, and show only
	// while looking toward that spot.
	virtual void PreRender() OVERRIDE
	{
		if ( s_pSteveHand && s_pSteveHand->RenderHandle() != INVALID_CLIENT_RENDER_HANDLE )
			ClientLeafSystem()->RenderableChanged( s_pSteveHand->RenderHandle() );
		if ( s_pStevePlaceGhost && s_pStevePlaceGhost->RenderHandle() != INVALID_CLIENT_RENDER_HANDLE )
			ClientLeafSystem()->RenderableChanged( s_pStevePlaceGhost->RenderHandle() );
		if ( s_pSteveEggPreview && s_pSteveEggPreview->RenderHandle() != INVALID_CLIENT_RENDER_HANDLE )
			ClientLeafSystem()->RenderableChanged( s_pSteveEggPreview->RenderHandle() );
	}
	virtual bool Init() OVERRIDE
	{
		SteveLoadSpriteMasks();
		return true;
	}
	virtual void LevelInitPostEntity() OVERRIDE
	{
		s_pSteveHand = new C_SteveHandEntity;
		if ( !s_pSteveHand->InitializeAsClientEntity( NULL, RENDER_GROUP_VIEW_MODEL_OPAQUE ) )
		{
			s_pSteveHand->Release();
			s_pSteveHand = NULL;
		}
		s_pStevePlaceGhost = new C_StevePlaceGhost;
		if ( !s_pStevePlaceGhost->InitializeAsClientEntity( NULL, RENDER_GROUP_TRANSLUCENT_ENTITY ) )
		{
			s_pStevePlaceGhost->Release();
			s_pStevePlaceGhost = NULL;
		}
		s_pSteveEggPreview = new C_SteveEggPreview;
		if ( !s_pSteveEggPreview->InitializeAsClientEntity( NULL, RENDER_GROUP_TRANSLUCENT_ENTITY ) )
		{
			s_pSteveEggPreview->Release();
			s_pSteveEggPreview = NULL;
		}
	}
	virtual void LevelShutdownPreEntity() OVERRIDE
	{
		if ( s_pSteveHand )
		{
			s_pSteveHand->Release();
			s_pSteveHand = NULL;
		}
		if ( s_pStevePlaceGhost )
		{
			s_pStevePlaceGhost->Release();
			s_pStevePlaceGhost = NULL;
		}
		if ( s_pSteveEggPreview )
		{
			s_pSteveEggPreview->Release();
			s_pSteveEggPreview = NULL;
		}
	}
};
static CSteveHandSystem s_SteveHandSystem;

//-----------------------------------------------------------------------------
// Steve as a player: Minecraft's PlayerModel drawn in place of the studio model.
// The studio model (Engineer's) still supplies the hitboxes and animation state.
//-----------------------------------------------------------------------------
extern IMaterial *SteveSkin_Get( C_TFPlayer *pPlayer, bool &bSlim );	// c_steve_skins.cpp

// LivingRenderer's hurt overlay, as on the mobs: Steve is drawn red for 10 ticks after he takes damage. TF2 sends
// every client each player's "player_hurt", so this keeps the time of the last one by player index.
class CSteveHurtFlash : public CAutoGameSystem, public CGameEventListener
{
public:
	CSteveHurtFlash() : CAutoGameSystem( "CSteveHurtFlash" ) { Reset(); }
	virtual bool Init() OVERRIDE
	{
		ListenForGameEvent( "player_hurt" );
		return true;
	}
	virtual void LevelInitPreEntity() OVERRIDE { Reset(); }
	virtual void FireGameEvent( IGameEvent *event ) OVERRIDE
	{
		const int iPlayer = engine->GetPlayerForUserID( event->GetInt( "userid" ) );
		if ( iPlayer > 0 && iPlayer <= MAX_PLAYERS && event->GetInt( "damageamount" ) > 0 )
			m_flHurtTime[iPlayer] = gpGlobals->curtime;
	}
	bool IsHurt( C_TFPlayer *pPlayer ) const
	{
		const int i = pPlayer->entindex();
		const float flSince = gpGlobals->curtime - ( i > 0 && i <= MAX_PLAYERS ? m_flHurtTime[i] : -1000.0f );
		return flSince >= 0.0f && flSince < steve::kMobHurtTicks * STEVE_TICK_INTERVAL;
	}
private:
	void Reset()
	{
		for ( int i = 0; i <= MAX_PLAYERS; ++i )
			m_flHurtTime[i] = -1000.0f;
	}
	float m_flHurtTime[ MAX_PLAYERS + 1 ];
};
static CSteveHurtFlash s_SteveHurtFlash;

// What each living Steve holds, kept every frame so his corpse can keep holding it: the server takes his
// weapons away as he dies (CTFPlayer::Event_Killed), so they can't be looked up once he's dead.
struct SteveLastHeld_t { steve::HeldItem item; bool bCrossbowLoaded; bool bValid; };
static SteveLastHeld_t s_SteveLastHeld[ MAX_PLAYERS + 1 ];
class CSteveLastHeld : public CAutoGameSystemPerFrame
{
public:
	CSteveLastHeld() : CAutoGameSystemPerFrame( "CSteveLastHeld" ) {}
	virtual void LevelInitPreEntity() OVERRIDE { memset( s_SteveLastHeld, 0, sizeof( s_SteveLastHeld ) ); }
	virtual void Update( float frametime ) OVERRIDE
	{
		for ( int i = 1; i <= MIN( gpGlobals->maxClients, MAX_PLAYERS ); ++i )
		{
			C_TFPlayer *pPlayer = ToTFPlayer( UTIL_PlayerByIndex( i ) );
			if ( !pPlayer || pPlayer->IsDormant() || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) )
				continue;
			s_SteveLastHeld[i].item = SteveHeldItemOf( pPlayer );
			s_SteveLastHeld[i].bCrossbowLoaded = pPlayer->IsSteveCrossbowLoaded();
			s_SteveLastHeld[i].bValid = true;
		}
	}
};
static CSteveLastHeld s_SteveLastHeldSystem;

// A player whose name is a Minecraft account wears that skin, with its second layer and the team's dyed leather
// armour; returns the skin, or NULL for Steve's own (and for no player).
// A Spy disguised as Steve, seen by his enemies: drawn as Steve, in his disguise's team and skin.
static bool SteveIsDisguisedSpy( C_TFPlayer *pPlayer )
{
	return !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) && pPlayer->ShouldDrawSpyAsDisguised() &&
		   pPlayer->m_Shared.GetDisguiseClass() == TF_CLASS_STEVE;
}

bool SteveDrawnAsSteve( C_TFPlayer *pPlayer )
{
	return pPlayer->IsPlayerClass( TF_CLASS_STEVE ) || SteveIsDisguisedSpy( pPlayer );
}

static IMaterial *SteveDressPose( C_TFPlayer *pPlayer, steve::PlayerPose &pose )
{
	if ( !pPlayer )
		return NULL;
	int iTeam = pPlayer->GetTeamNumber();
	C_TFPlayer *pSkinOf = pPlayer;
	if ( SteveIsDisguisedSpy( pPlayer ) )
	{
		iTeam = pPlayer->m_Shared.GetDisguiseTeam();
		pSkinOf = pPlayer->m_Shared.GetDisguiseTarget();
	}
	pose.teamColor = SteveTeamColor( iTeam );
	pose.slimArms = false;
	IMaterial *pSkin = pSkinOf ? SteveSkin_Get( pSkinOf, pose.slimArms ) : NULL;
	pose.skinOverlay = pSkin != NULL;
	C_TFPlayer *pLocal = C_TFPlayer::GetLocalTFPlayer();
	const bool bSameTeam = pLocal && pLocal->GetTeamNumber() == iTeam;
	pose.leatherArmor = pSkin != NULL && steve_leather_armor.GetBool() &&
						( bSameTeam ? steve_leather_armor_team.GetBool() : steve_leather_armor_enemy.GetBool() );
	return pSkin;
}

// Minecraft's fire on a burning entity: layers of the fire sprites turned to face the camera, getting
// narrower and higher, fullbright, alternating fire_0 and fire_1 (EntityRenderDispatcher.renderFlame).
// pos is where its feet are.
static void SteveDrawFire( const steve::Vec3d &pos, float flWidth, float flHeight, steve::DyeColor team )
{
	const steve::Vec3d cam = SourceToSteve( MainViewOrigin() );
	float cx = (float)( cam.x - pos.x ), cz = (float)( cam.z - pos.z );
	const float flLen = sqrtf( cx * cx + cz * cz );
	if ( flLen < 0.001f )
		return;
	cx /= flLen;
	cz /= flLen;
	const float rx = cz, rz = -cx;	// the camera's right
	const float s = flWidth * 1.4f;
	float flHalf = 0.5f, flRise = 0.0f, flDepth = 0.3f - (int)( flHeight / s ) * 0.02f, flLeft = flHeight / s;
	CUtlVector< SteveDrawQuad_t > batches[2];
	for ( int layer = 0; flLeft > 0.0f; ++layer, flLeft -= 0.45f, flRise += 0.45f, flHalf *= 0.9f, flDepth += 0.03f )
	{
		const float flFlip = ( layer / 2 ) % 2 == 0 ? 1.0f : 0.0f;	// every other pair of layers is mirrored
		SteveDrawQuad_t dq;
		Q_memset( &dq.quad, 0, sizeof( dq.quad ) );
		dq.quad.texture = layer % 2 ? steve::Texture::Fire1 : steve::Texture::Fire0;
		dq.quad.color = team;
		dq.quad.face = steve::Direction::Up;
		dq.quad.shade = 1.0f;
		dq.color.r = dq.color.g = dq.color.b = dq.color.a = 255;
		for ( int v = 0; v < 4; ++v )
		{
			const float flSide = ( v == 1 || v == 2 ) ? 1.0f : -1.0f;	// bottom-left, bottom-right, top-right, top-left
			const float flTop = v >= 2 ? 1.0f : 0.0f;
			steve::MeshVertex &mv = dq.quad.v[v];
			mv.x = (float)pos.x + ( rx * flSide * flHalf + cx * flDepth ) * s;
			mv.y = (float)pos.y + ( flTop * 1.4f + flRise ) * s;
			mv.z = (float)pos.z + ( rz * flSide * flHalf + cz * flDepth ) * s;
			mv.u = fabsf( flFlip - ( flSide > 0.0f ? 1.0f : 0.0f ) );
			mv.v = 1.0f - flTop;
		}
		batches[layer % 2].AddToTail( dq );
	}
	CMatRenderContextPtr pRenderContext( materials );
	SteveDrawBatch( pRenderContext, SteveMaterial( steve::Texture::Fire0, team ), batches[0].Base(), batches[0].Count() );
	SteveDrawBatch( pRenderContext, SteveMaterial( steve::Texture::Fire1, team ), batches[1].Base(), batches[1].Count() );
}

int SteveDrawPlayerModel( C_TFPlayer *pPlayer )
{
	// A cloaking Spy disguised as Steve fades out (the quads skip TF2's cloak shader).
	const float flVisible = 1.0f - pPlayer->m_Shared.GetPercentInvisible();
	if ( flVisible <= 0.0f )
		return 0;
	// Walk cycle: LivingEntity.updateLimbSwing advances the swing by roughly four
	// times the blocks walked, and eases the amount toward min(4 * speed, 1).
	struct Limb_t { float flSwing; float flAmount; float flLastTime; };
	static Limb_t s_Limbs[ MAX_PLAYERS + 1 ];
	Limb_t &limb = s_Limbs[ clamp( pPlayer->entindex(), 0, MAX_PLAYERS ) ];
	const float flNow = gpGlobals->curtime;
	const float flDt = clamp( flNow - limb.flLastTime, 0.0f, 0.1f );
	limb.flLastTime = flNow;
	const Vector vel = pPlayer->GetAbsVelocity();
	const float flBlocksPerTick = FastSqrt( vel.x * vel.x + vel.y * vel.y ) / STEVE_BLOCK_HU * STEVE_TICK_INTERVAL;
	const float flTarget = MIN( flBlocksPerTick * 4.0f, 1.0f );
	limb.flAmount += ( flTarget - limb.flAmount ) * MIN( 1.0f, flDt / STEVE_TICK_INTERVAL * 0.4f );
	limb.flSwing += limb.flAmount * ( flDt / STEVE_TICK_INTERVAL );

	// Source yaw (0 = +X, counter-clockwise) to Minecraft yaw (0 = south, +Z): mc = -90 - yaw.
	const QAngle angEye = pPlayer->EyeAngles();
	steve::PlayerPose pose;
	pose.position = SourceToSteve( pPlayer->GetRenderOrigin() );
	pose.bodyYaw = -90.0f - pPlayer->GetRenderAngles().y;
	pose.headYaw = -AngleNormalize( angEye.y - pPlayer->GetRenderAngles().y );
	pose.headPitch = angEye.x;
	pose.limbSwing = limb.flSwing;
	pose.limbSwingAmount = limb.flAmount;
	pose.ageInTicks = flNow / STEVE_TICK_INTERVAL;
	pose.riding = C_SteveCartEntity::RiddenBy( pPlayer ) != NULL;

	// Crouching is Minecraft's sneaking pose. His default taunt is the same pose toggled quickly:
	// down for the first half of each cycle, up for the second.
	static float s_flTauntStart[ MAX_PLAYERS + 1 ];
	static bool s_bTaunting[ MAX_PLAYERS + 1 ];
	const int iIndex = clamp( pPlayer->entindex(), 0, MAX_PLAYERS );
	const bool bTaunting = pPlayer->m_Shared.InCond( TF_COND_TAUNTING );
	// The model is not drawn in first person, so the end of a taunt can go unseen and s_bTaunting would
	// stay true into the next one. A gap in drawing therefore also counts as a new taunt.
	static float s_flLastDraw[ MAX_PLAYERS + 1 ];
	const bool bDrawGap = ( flNow - s_flLastDraw[iIndex] ) > 0.25f;
	s_flLastDraw[iIndex] = flNow;
	if ( bTaunting && ( !s_bTaunting[iIndex] || bDrawGap ) )
		s_flTauntStart[iIndex] = flNow;
	s_bTaunting[iIndex] = bTaunting;
	if ( bTaunting )
	{
		const float flTaunt = flNow - s_flTauntStart[iIndex];
		// A held taunt (TAUNT_LONG) has no fixed length, so he keeps going until it ends.
		const bool bLong = pPlayer->m_Shared.GetTauntIndex() == TAUNT_LONG;
		pose.sneaking = ( bLong || flTaunt < STEVE_TAUNT_DURATION ) && fmodf( flTaunt, STEVE_TAUNT_CYCLE_TIME ) < STEVE_TAUNT_CYCLE_TIME * 0.5f;
	}
	else
	{
		// The duck button, not FL_DUCKING (set only once Source's duck has finished): ours as it's pressed,
		// anyone else's from the server.
		pose.sneaking = pPlayer == C_TFPlayer::GetLocalTFPlayer() ? ( pPlayer->m_nButtons & IN_DUCK ) != 0 : pPlayer->IsSteveSneaking();
	}

	pose.swimming = !pose.riding && pPlayer->IsAlive() && pPlayer->GetWaterLevel() >= WL_Eyes;

	// The item in his hand: HeldItemLayer, drawn with the arm's ITEM pose.
	pose.holdsItem = pPlayer->IsAlive();
	pose.heldItem = SteveHeldItemOf( pPlayer );
	pose.crossbowLoaded = pPlayer->IsSteveCrossbowLoaded();
	pose.swingProgress = pPlayer->IsAlive() ? SteveSwingProgressOf( pPlayer ) : 0.0f;
	// Our own draw is known here straight away; everyone else's comes from the server.
	if ( pPlayer == C_TFPlayer::GetLocalTFPlayer() )
		pose.drawTicks = (float)SteveDrawTicks();
	else if ( pPlayer->GetSteveDrawStart() > 0.0f )
		pose.drawTicks = MAX( 0.0f, ( gpGlobals->curtime - pPlayer->GetSteveDrawStart() ) / STEVE_TICK_INTERVAL );
	IMaterial *pSkin = SteveDressPose( pPlayer, pose );

	std::vector< steve::Quad > quads;
	steve::appendPlayerQuads( pose, quads );
	SteveDrawQuads( quads, pPlayer->GetRenderOrigin() + Vector( 0, 0, STEVE_BLOCK_HU ), flVisible, NULL, s_SteveHurtFlash.IsHurt( pPlayer ), pSkin );
	if ( pPlayer->m_Shared.InCond( TF_COND_BURNING ) && flVisible >= 1.0f )
		SteveDrawFire( pose.position, 0.6f, 1.8f, pose.teamColor );
	return 1;
}

// Steve's mobs (c_steve_mob.cpp): the ported model, lit at the mob's middle, red while hurt or dying.
int SteveDrawMob( steve::MobType type, const steve::MobPose &pose, const Vector &vecLightPos, bool bHurt, bool bOnFire, float flAlpha )
{
	std::vector< steve::Quad > quads;
	steve::appendMobQuads( type, pose, quads );
	SteveDrawQuads( quads, vecLightPos, flAlpha, NULL, bHurt );
	if ( bOnFire )
	{
		const steve::MobStats &stats = steve::mobStats( type );
		const float flScale = pose.baby ? 0.5f : 1.0f;
		SteveDrawFire( pose.position, stats.width * flScale, stats.height * flScale, pose.team );
	}
	// WitherAuraLayer: the shield drawn over it, additively (its material).
	std::vector< steve::Quad > overlay;
	steve::appendMobOverlayQuads( type, pose, overlay );
	if ( !overlay.empty() )
		SteveDrawQuads( overlay, vecLightPos );
	// LivingRenderer's white overlay (the creeper's flash): the same quads again in white.
	const float flWhite = steve::mobWhiteOverlay( type, pose );
	if ( flWhite > 0.0f )
	{
		static CMaterialReference s_FlashMaterial;
		if ( !s_FlashMaterial.IsValid() )
			s_FlashMaterial.Init( "steve/mob_flash", TEXTURE_GROUP_MODEL );
		SteveDrawQuads( quads, vecLightPos, flWhite, s_FlashMaterial, false );
	}
	return 1;
}

// Steve's corpse, dying as his mobs do (c_steve_mob.cpp): red, toppling over about his feet for 20 ticks, in
// his own skin. flSeconds is the time since he died; pPlayer may be NULL.
int SteveDrawCorpse( C_TFPlayer *pPlayer, const Vector &vecOrigin, const QAngle &angBody, float flHeadPitch, float flSeconds )
{
	steve::PlayerPose pose;
	pose.position = SourceToSteve( vecOrigin );
	pose.bodyYaw = -90.0f - angBody.y;
	pose.headYaw = 0.0f;
	pose.headPitch = flHeadPitch;
	pose.limbSwing = 0.0f;
	pose.limbSwingAmount = 0.0f;
	pose.ageInTicks = 0.0f;	// no idle sway on a dead body
	pose.deathTicks = MAX( flSeconds, 0.0f ) / STEVE_TICK_INTERVAL;
	// HeldItemLayer still draws on a dying player: he falls with what he last held.
	const int iPlayer = pPlayer ? pPlayer->entindex() : 0;
	if ( iPlayer > 0 && iPlayer <= MAX_PLAYERS && s_SteveLastHeld[iPlayer].bValid )
	{
		pose.holdsItem = true;
		pose.heldItem = s_SteveLastHeld[iPlayer].item;
		pose.crossbowLoaded = s_SteveLastHeld[iPlayer].bCrossbowLoaded;
	}
	IMaterial *pSkin = SteveDressPose( pPlayer, pose );

	std::vector< steve::Quad > quads;
	steve::appendPlayerQuads( pose, quads );
	SteveDrawQuads( quads, vecOrigin + Vector( 0, 0, STEVE_BLOCK_HU ), 1.0f, NULL, true, pSkin );
	return 1;
}

CON_COMMAND( steve_client_status, "Print Steve's client-side grid state." )
{
	C_SteveGrid *pGrid = C_SteveGrid::Get();
	if ( !pGrid )
	{
		Msg( "steve_client_status: no grid entity\n" );
		return;
	}
	int blocks = 0;
	const std::vector< steve::BlockPos > sections = pGrid->Grid().nonEmptySections();
	for ( size_t i = 0; i < sections.size(); ++i )
		blocks += pGrid->Grid().section( sections[i] )->nonEmptyBlockCount();
	Msg( "steve_client_status: client sections=%d blocks=%d\n", (int)sections.size(), blocks );
}

//-----------------------------------------------------------------------------
// Class select: Steve's blocky model, drawn by a vgui panel in place of the studio model panel.
// The quads are projected with a small orthographic camera and painted back to front.
//-----------------------------------------------------------------------------
extern IMaterial *SteveSkin_GetLocal( bool &bSlim );	// c_steve_skins.cpp

class CSteveModelPanel : public vgui::Panel
{
	DECLARE_CLASS_SIMPLE( CSteveModelPanel, vgui::Panel );
public:
	CSteveModelPanel( vgui::Panel *pParent, const char *pszName ) : BaseClass( pParent, pszName ), m_iTexture( -1 ), m_iTeam( TF_TEAM_BLUE )
	{
		SetPaintBackgroundEnabled( false );
		SetMouseInputEnabled( false );
	}

	virtual void Paint() OVERRIDE
	{
		if ( m_iTexture == -1 )
		{
			m_iTexture = vgui::surface()->CreateNewTextureID();
			vgui::surface()->DrawSetTextureFile( m_iTexture, "steve/blocks/steve", true, false );
			m_iTextureRed = vgui::surface()->CreateNewTextureID();
			vgui::surface()->DrawSetTextureFile( m_iTextureRed, "steve/blocks/steve_red", true, false );
		}

		// Like another class's cosmetics, the local player's account skin (and its second layer) is worn here.
		// Leather armour isn't drawn: it needs textures of its own, and this panel paints with a single one.
		steve::PlayerPose pose;
		bool bSlim = false;
		IMaterial *pSkin = SteveSkin_GetLocal( bSlim );
		pose.slimArms = bSlim;
		pose.skinOverlay = pSkin != NULL;
		pose.position = steve::Vec3d{ 0, 0, 0 };
		pose.bodyYaw = sinf( gpGlobals->realtime * 0.8f ) * 28.0f - 20.0f;
		pose.headYaw = 0.0f;
		pose.headPitch = 0.0f;
		pose.limbSwing = 0.0f;
		pose.limbSwingAmount = 0.0f;
		pose.ageInTicks = gpGlobals->realtime * 20.0f;
		std::vector< steve::Quad > quads;
		steve::appendPlayerQuads( pose, quads );

		int w, h;
		GetSize( w, h );
		// Steve is 1.8 blocks tall; the panel is sized for TF2's big class models, so draw him at about half its height.
		const float flScale = h / 3.6f;
		const float cx = w * 0.5f, cy = h * 0.82f;

		// Back to front by the face's mean depth (+z is toward the viewer).
		std::vector< std::pair< float, size_t > > order;
		for ( size_t i = 0; i < quads.size(); ++i )
		{
			const steve::Quad &q = quads[i];
			float z = 0.0f;
			for ( int v = 0; v < 4; ++v )
				z += q.v[v].z;
			order.push_back( std::make_pair( z * 0.25f, i ) );
		}
		std::sort( order.begin(), order.end() );

		if ( pSkin )
		{
			if ( m_iTextureSkin == -1 )
				m_iTextureSkin = vgui::surface()->CreateNewTextureID();
			g_pMatSystemSurface->DrawSetTextureMaterial( m_iTextureSkin, pSkin );
			vgui::surface()->DrawSetTexture( m_iTextureSkin );
		}
		else
			vgui::surface()->DrawSetTexture( m_iTeam == TF_TEAM_RED ? m_iTextureRed : m_iTexture );
		for ( size_t k = 0; k < order.size(); ++k )
		{
			const steve::Quad &q = quads[ order[k].second ];
			// Counter-clockwise on screen (y up) faces the viewer.
			const float ax = q.v[1].x - q.v[0].x, ay = q.v[1].y - q.v[0].y;
			const float bx = q.v[2].x - q.v[0].x, by = q.v[2].y - q.v[0].y;
			if ( !q.doubleSided && ax * by - ay * bx <= 0.0f )
				continue;
			vgui::Vertex_t verts[4];
			for ( int v = 0; v < 4; ++v )
			{
				verts[v].Init( Vector2D( cx + q.v[v].x * flScale, cy - q.v[v].y * flScale ), Vector2D( q.v[v].u, q.v[v].v ) );
			}
			const int c = (int)clamp( q.shade * 255.0f, 0.0f, 255.0f );
			vgui::surface()->DrawSetColor( c, c, c, 255 );
			vgui::surface()->DrawTexturedPolygon( 4, verts );
		}
	}

	void SetTeam( int iTeam ) { m_iTeam = iTeam; }

private:
	int m_iTexture;
	int m_iTextureRed;
	int m_iTextureSkin = -1;
	int m_iTeam;
};

vgui::Panel *SteveCreateModelPanel( vgui::Panel *pParent )
{
	return new CSteveModelPanel( pParent, "SteveModel" );
}

void SteveSetModelPanelTeam( vgui::Panel *pPanel, int iTeam )
{
	static_cast< CSteveModelPanel * >( pPanel )->SetTeam( iTeam );
}

//-----------------------------------------------------------------------------
// The goat horn's Target marker (steve_mob_server.cpp GetCommandWalkTo): a team-coloured ring on the ground, 2 blocks across
// (how close the mobs get before they stop), with an arrow bobbing over it. Drawn here rather than from TF2's models and
// particles, whose circle is tiny and whose arrows are map scenery. Only the owner sees it, and only while the horn is held
// (SteveHornMarkerPoint); the mobs' commands are server-side.
//-----------------------------------------------------------------------------
bool SteveHornMarkerPoint( Vector &vecAt );	// hud_steve.cpp

class C_SteveHornMarkerEnt : public C_BaseEntity
{
public:
	DECLARE_CLASS( C_SteveHornMarkerEnt, C_BaseEntity );

	C_SteveHornMarkerEnt() : m_iTeam( 0 ) {}
	void SetTeam( int iTeam ) { m_iTeam = iTeam; }
	virtual bool ShouldDraw() OVERRIDE { return true; }
	virtual RenderGroup_t GetRenderGroup() OVERRIDE { return RENDER_GROUP_TRANSLUCENT_ENTITY; }
	virtual ShadowType_t ShadowCastType() OVERRIDE { return SHADOWS_NONE; }
	virtual void GetRenderBounds( Vector &mins, Vector &maxs ) OVERRIDE
	{
		const float r = 2.0f * STEVE_BLOCK_HU;
		mins.Init( -r, -r, 0.0f );
		maxs.Init( r, r, 4.0f * STEVE_BLOCK_HU );
	}

	virtual int DrawModel( int flags ) OVERRIDE
	{
		if ( !( flags & STUDIO_RENDER ) && !( flags & STUDIO_TRANSPARENCY ) )
			return 0;
		static IMaterial *s_pRing = SteveHornMaterial( "steve_horn_ring", "vgui/white", false );
		static IMaterial *s_pArrow = SteveHornMaterial( "steve_horn_arrow", "hud/arrow_big_down", true );
		if ( !s_pRing || !s_pArrow )
			return 0;
		const byte r = m_iTeam == TF_TEAM_BLUE ? 90 : 255, g = m_iTeam == TF_TEAM_BLUE ? 140 : 70, b = m_iTeam == TF_TEAM_BLUE ? 255 : 50;
		const Vector vecAt = GetAbsOrigin();
		const float flOuter = 2.0f * STEVE_BLOCK_HU, flInner = flOuter - 0.2f * STEVE_BLOCK_HU;
		const int kSegments = 48;

		CMatRenderContextPtr pRenderContext( materials );
		pRenderContext->Bind( s_pRing );
		IMesh *pMesh = pRenderContext->GetDynamicMesh();
		CMeshBuilder mb;
		mb.Begin( pMesh, MATERIAL_TRIANGLES, kSegments );
		for ( int k = 0; k < kSegments; ++k )
		{
			// A faint disc (the area the mobs gather in)...
			const float a0 = 2.0f * M_PI * k / kSegments, a1 = 2.0f * M_PI * ( k + 1 ) / kSegments;
			const Vector p0 = vecAt + Vector( cosf( a0 ) * flInner, sinf( a0 ) * flInner, 0 ), p1 = vecAt + Vector( cosf( a1 ) * flInner, sinf( a1 ) * flInner, 0 );
			for ( int v = 0; v < 3; ++v )
			{
				mb.Position3fv( ( v == 0 ? vecAt : v == 1 ? p0 : p1 ).Base() );
				mb.Color4ub( r, g, b, 45 );
				mb.TexCoord2f( 0, 0, 0 );
				mb.AdvanceVertex();
			}
		}
		mb.End();
		pMesh->Draw();
		pMesh = pRenderContext->GetDynamicMesh();
		mb.Begin( pMesh, MATERIAL_QUADS, kSegments );
		for ( int k = 0; k < kSegments; ++k )
		{
			// ...and its solid rim.
			const float a0 = 2.0f * M_PI * k / kSegments, a1 = 2.0f * M_PI * ( k + 1 ) / kSegments;
			const float c0 = cosf( a0 ), s0 = sinf( a0 ), c1 = cosf( a1 ), s1 = sinf( a1 );
			const Vector q[4] = { vecAt + Vector( c0 * flInner, s0 * flInner, 0 ), vecAt + Vector( c0 * flOuter, s0 * flOuter, 0 ),
								  vecAt + Vector( c1 * flOuter, s1 * flOuter, 0 ), vecAt + Vector( c1 * flInner, s1 * flInner, 0 ) };
			for ( int v = 0; v < 4; ++v )
			{
				mb.Position3fv( q[v].Base() );
				mb.Color4ub( r, g, b, 220 );
				mb.TexCoord2f( 0, 0, 0 );
				mb.AdvanceVertex();
			}
		}
		mb.End();
		pMesh->Draw();

		// The arrow: a sprite that turns to face him but stays upright, its tip a little over the spot, bobbing.
		const float flSize = 0.9f * STEVE_BLOCK_HU;
		const Vector vecRight = MainViewRight() * flSize * 0.5f;
		const Vector vecTip = vecAt + Vector( 0, 0, 0.4f * STEVE_BLOCK_HU + 0.15f * STEVE_BLOCK_HU * sinf( gpGlobals->curtime * 3.0f ) );
		const Vector vecTop = vecTip + Vector( 0, 0, flSize );
		pRenderContext->Bind( s_pArrow );
		pMesh = pRenderContext->GetDynamicMesh();
		mb.Begin( pMesh, MATERIAL_QUADS, 1 );
		const Vector corners[4] = { vecTop - vecRight, vecTop + vecRight, vecTip + vecRight, vecTip - vecRight };
		const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
		for ( int v = 0; v < 4; ++v )
		{
			mb.Position3fv( corners[v].Base() );
			mb.Color4ub( r, g, b, 255 );
			mb.TexCoord2f( 0, uv[v][0], uv[v][1] );
			mb.AdvanceVertex();
		}
		mb.End();
		pMesh->Draw();
		return 1;
	}

private:
	// An unlit translucent material, tinted by vertex colour; bIgnoreZ shows the arrow through walls too.
	static IMaterial *SteveHornMaterial( const char *pszName, const char *pszTexture, bool bIgnoreZ )
	{
		KeyValues *pKV = new KeyValues( "UnlitGeneric" );
		pKV->SetString( "$basetexture", pszTexture );
		pKV->SetInt( "$translucent", 1 );
		pKV->SetInt( "$vertexalpha", 1 );
		pKV->SetInt( "$vertexcolor", 1 );
		pKV->SetInt( "$nocull", 1 );
		pKV->SetInt( "$ignorez", bIgnoreZ ? 1 : 0 );
		IMaterial *pMaterial = materials->CreateMaterial( pszName, pKV );
		if ( pMaterial )
			pMaterial->IncrementReferenceCount();
		return pMaterial;
	}

	int m_iTeam;
};

class CSteveHornMarker : public CAutoGameSystemPerFrame
{
public:
	CSteveHornMarker() : CAutoGameSystemPerFrame( "CSteveHornMarker" ), m_pMarker( NULL ) {}

	virtual void LevelShutdownPreEntity() OVERRIDE { Clear(); }
	virtual void Shutdown() OVERRIDE { Clear(); }

	virtual void Update( float frametime ) OVERRIDE
	{
		C_TFPlayer *pPlayer = C_TFPlayer::GetLocalTFPlayer();
		Vector vecAt;
		if ( !pPlayer || !pPlayer->IsAlive() || !pPlayer->IsPlayerClass( TF_CLASS_STEVE ) || !SteveHornMarkerPoint( vecAt ) )
		{
			Clear();	// no Steve, the horn isn't held, or the mobs aren't on Target
			return;
		}
		if ( !m_pMarker )
		{
			m_pMarker = new C_SteveHornMarkerEnt;
			if ( !m_pMarker->InitializeAsClientEntity( NULL, RENDER_GROUP_TRANSLUCENT_ENTITY ) )
			{
				m_pMarker->Release();
				m_pMarker = NULL;
				return;
			}
		}
		m_pMarker->SetTeam( pPlayer->GetTeamNumber() );
		m_pMarker->SetAbsOrigin( vecAt );
		if ( m_pMarker->RenderHandle() != INVALID_CLIENT_RENDER_HANDLE )
			ClientLeafSystem()->RenderableChanged( m_pMarker->RenderHandle() );
	}

private:
	void Clear()
	{
		if ( m_pMarker )
			m_pMarker->Release();
		m_pMarker = NULL;
	}

	C_SteveHornMarkerEnt *m_pMarker;
};
static CSteveHornMarker s_SteveHornMarker;
