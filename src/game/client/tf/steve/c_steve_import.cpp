//========= Steve (TF2 Realms) ================================================
//
// First-run screen: the Crafter's textures and sounds are Mojang's, so they are never shipped. When the
// main menu first shows and the imported assets are missing, this dialog offers to run
// bin/minecraft_import/minecraft_import.exe (tools/minecraft_import.py), shows its progress from
// minecraft_import/status.txt, then restarts the game with the command in minecraft_import/relaunch.txt
// (the search path for custom/ is only read at start-up).
//
// Skip it with -steve_noimport (development folders keep the assets in the mod root).
//
//=============================================================================
#include "cbase.h"
#include "ienginevgui.h"
#include "filesystem.h"
#include "icommandline.h"
#include "vgui/ISystem.h"
#include "vgui/IVGui.h"
#include <vgui/ISurface.h>
#include <vgui_controls/Frame.h>
#include <vgui_controls/Label.h>
#include <vgui_controls/Button.h>
#include <vgui_controls/ProgressBar.h>
#include <vgui_controls/TextEntry.h>

#ifdef _WIN32
#include <windows.h>
#undef ShellExecuteEx	// shellapi.h's macro would rename vgui::ISystem::ShellExecuteEx to ...ExA
#define STEVE_IMPORTER "bin/minecraft_import/minecraft_import.exe"
#else
#include <spawn.h>
#include <sys/stat.h>
extern char **environ;
#define STEVE_IMPORTER "bin/minecraft_import/minecraft_import"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;

static const char *s_pszManifest = "steve_assets_manifest.json";
static const char *s_pszStatus = "minecraft_import/status.txt";
static const char *s_pszRelaunch = "minecraft_import/relaunch.txt";

// Where the importer looks for Minecraft; empty means its default (.minecraft in the user's profile). Under Proton the game's
// own profile is a Wine prefix, so players point this at the real folder.
static ConVar steve_minecraft_dir( "steve_minecraft_dir", "", FCVAR_ARCHIVE, "Folder holding Minecraft's versions/ (the .minecraft folder) for the first-run importer. Empty: the default." );

// An import from before the goat horn has no horn sounds (and its old soundscript hides the new one), so it counts as not
// imported: the importer opens again and fills them in.
static bool SteveAssetsCurrent()
{
	CUtlBuffer buf( 0, 0, CUtlBuffer::TEXT_BUFFER );
	if ( !g_pFullFileSystem->ReadFile( "scripts/game_sounds_steve.txt", "GAME", buf ) )
		return false;
	buf.PutChar( '\0' );
	return V_strstr( (const char *)buf.Base(), "Steve.item.goat_horn.sound.0" ) != NULL;
}

static bool SteveAssetsImported()
{
	return ( g_pFullFileSystem->FileExists( CFmtStr( "custom/minecraft/%s", s_pszManifest ), "MOD" ) ||
			 g_pFullFileSystem->FileExists( s_pszManifest, "MOD" ) ) && SteveAssetsCurrent();
}

// Reads "key value" lines out of a small text file.
static bool SteveReadLines( const char *pszFile, CUtlVector< CUtlString > &lines )
{
	CUtlBuffer buf( 0, 0, CUtlBuffer::TEXT_BUFFER );
	if ( !g_pFullFileSystem->ReadFile( pszFile, "MOD", buf ) )
		return false;
	char line[1024];
	while ( buf.IsValid() && buf.GetBytesRemaining() > 0 )
	{
		buf.GetLine( line, sizeof( line ) );
		V_StripTrailingWhitespace( line );
		lines.AddToTail( line );
	}
	return true;
}

class CSteveImportDialog : public Frame
{
	DECLARE_CLASS_SIMPLE( CSteveImportDialog, Frame );

public:
	CSteveImportDialog() : BaseClass( NULL, "SteveImportDialog" )
	{
		SetParent( enginevgui->GetPanel( PANEL_GAMEUIDLL ) );
		SetTitle( "tf2_steve: Minecraft assets", false );
		SetSizeable( false );
		SetDeleteSelfOnClose( true );
		SetSize( 520, 285 );

		m_pMessage = new Label( this, "message", "" );
		m_pMessage->SetBounds( 20, 40, 480, 80 );
		m_pMessage->SetWrap( true );
		m_pMessage->SetContentAlignment( Label::a_northwest );
		m_pDetail = new Label( this, "detail", "" );
		m_pDetail->SetBounds( 20, 125, 480, 20 );
		m_pProgress = new ProgressBar( this, "progress" );
		m_pProgress->SetBounds( 20, 150, 480, 16 );
		m_pDirLabel = new Label( this, "dirlabel", "Minecraft folder (the one with versions/ in it; empty = default):" );
		m_pDirLabel->SetBounds( 20, 150, 480, 20 );
		m_pDir = new TextEntry( this, "dir" );
		m_pDir->SetBounds( 20, 172, 480, 24 );
		m_pDir->SetText( steve_minecraft_dir.GetString() );
		m_pAction = new Button( this, "action", "Import", this, "import" );
		m_pAction->SetBounds( 300, 240, 95, 28 );
		m_pClose = new Button( this, "close", "Not now", this, "close" );
		m_pClose->SetBounds( 405, 240, 95, 28 );

		// MoveToCenterOfScreen uses the parent's size, which is still 0 here: it put the dialog off the top left.
		int sw, sh;
		surface()->GetScreenSize( sw, sh );
		SetPos( ( sw - 520 ) / 2, ( sh - 285 ) / 2 );
		ShowPrompt();
		SetVisible( true );
		Activate();
	}

	virtual void OnCommand( const char *command ) OVERRIDE
	{
		if ( FStrEq( command, "import" ) )
			StartImport();
		else if ( FStrEq( command, "close" ) )
			Close();
		else
			BaseClass::OnCommand( command );
	}

	virtual void OnThink() OVERRIDE
	{
		BaseClass::OnThink();
		if ( m_State != STATE_RUNNING || Plat_FloatTime() < m_flNextPoll )
			return;
		m_flNextPoll = Plat_FloatTime() + 0.25f;

		CUtlVector< CUtlString > lines;
		if ( !SteveReadLines( s_pszStatus, lines ) )
		{
			if ( Plat_FloatTime() - m_flStarted > 15.0f )
				Fail( "The importer did not start. Run " STEVE_IMPORTER " by hand." );
			return;
		}
		const char *pszState = "", *pszMessage = "", *pszDetail = "";
		float flProgress = 0.0f;
		for ( int i = 0; i < lines.Count(); ++i )
		{
			const char *p = lines[i].Get();
			if ( !V_strncmp( p, "state ", 6 ) )		pszState = p + 6;
			else if ( !V_strncmp( p, "progress ", 9 ) )	flProgress = atof( p + 9 );
			else if ( !V_strncmp( p, "message ", 8 ) )	pszMessage = p + 8;
			else if ( !V_strncmp( p, "detail ", 7 ) )	pszDetail = p + 7;
		}
		if ( FStrEq( pszState, "done" ) )
			Finish();
		else if ( FStrEq( pszState, "failed" ) )
			Fail( pszMessage );
		else
		{
			m_pMessage->SetText( pszMessage );
			m_pDetail->SetText( pszDetail );
			m_pProgress->SetProgress( flProgress );
		}
	}

private:
	enum State_t { STATE_PROMPT, STATE_RUNNING, STATE_DONE, STATE_FAILED };

	void ShowPrompt()
	{
		m_State = STATE_PROMPT;
		m_pMessage->SetText( "The Crafter's textures and sounds come from your own copy of Minecraft: Java Edition (1.14.4 or newer; the newest installed version that has everything is used). "
							 "Nothing from Minecraft is included with this mod. Import them now? It takes about a minute, "
							 "and the game restarts afterwards." );
		m_pDetail->SetText( "" );
		m_pProgress->SetVisible( false );
		ShowDir( true );
		m_pAction->SetVisible( true );
		m_pAction->SetText( "Import" );
		m_pClose->SetText( "Not now" );
	}

	void StartImport()
	{
		char szMod[MAX_PATH], szSdk[MAX_PATH] = "", szDir[MAX_PATH];
		m_pDir->GetText( szDir, sizeof( szDir ) );
		V_StripTrailingWhitespace( szDir );
		V_StripTrailingSlash( szDir );	// a trailing backslash would escape the closing quote on the Windows command line
		steve_minecraft_dir.SetValue( szDir );
		V_strncpy( szMod, engine->GetGameDirectory(), sizeof( szMod ) );
		V_StripTrailingSlash( szMod );
#ifdef _WIN32
		GetModuleFileNameA( NULL, szSdk, sizeof( szSdk ) );	// <Steam>/.../Source SDK Base 2013 Multiplayer/hl2_win64.exe
		V_StripFilename( szSdk );
#endif
		char szExe[MAX_PATH];
		V_ComposeFileName( szMod, STEVE_IMPORTER, szExe, sizeof( szExe ) );
		if ( !g_pFullFileSystem->FileExists( szExe ) )
		{
			Fail( CFmtStr( "The importer is missing (%s). Use a release build of the mod.", szExe ) );
			return;
		}

		g_pFullFileSystem->RemoveFile( s_pszStatus, "MOD" );	// a stale "done" must not be read as ours
#ifdef _WIN32
		system()->ShellExecuteEx( "open", szExe, CFmtStr( "--mod \"%s\" --sdk \"%s\"%s%s%s", szMod, szSdk, *szDir ? " --minecraft-dir \"" : "", szDir, *szDir ? "\"" : "" ) );
#else
		chmod( szExe, 0755 );	// a zip made on Windows has no exec bit; ShellExecuteEx would hand it to xdg-open instead of running it
		char *argv[] = { szExe, (char *)"--mod", szMod, (char *)"--sdk", szSdk, (char *)"--minecraft-dir", szDir, NULL };
		if ( !*szDir )
			argv[5] = NULL;	// leave the importer's default
		pid_t pid;
		if ( posix_spawn( &pid, szExe, NULL, NULL, argv, environ ) != 0 )
		{
			Fail( CFmtStr( "Could not start the importer (%s).", szExe ) );
			return;
		}
#endif

		m_State = STATE_RUNNING;
		m_flStarted = Plat_FloatTime();
		m_flNextPoll = 0.0f;
		m_pMessage->SetText( "Starting the importer..." );
		ShowDir( false );
		m_pProgress->SetVisible( true );
		m_pProgress->SetProgress( 0.0f );
		m_pAction->SetVisible( false );
		m_pClose->SetText( "Hide" );	// the import carries on; this only closes the window
	}

	void Fail( const char *pszWhy )
	{
		m_State = STATE_FAILED;
		m_pMessage->SetText( pszWhy );
		m_pDetail->SetText( "The log is in minecraft_import/import.log." );
		m_pProgress->SetVisible( false );
		ShowDir( true );
		m_pAction->SetVisible( true );
		m_pAction->SetText( "Retry" );
		m_pClose->SetText( "Close" );
	}

	void Finish()
	{
		m_State = STATE_DONE;
		m_pProgress->SetProgress( 1.0f );
		m_pAction->SetVisible( false );
		m_pClose->SetVisible( false );

		CUtlVector< CUtlString > lines;
		if ( !SteveReadLines( s_pszRelaunch, lines ) || lines.Count() < 2 )
		{
			m_pMessage->SetText( "The Minecraft assets are ready. Restart the game to load them." );
			m_pClose->SetVisible( true );
			m_pClose->SetText( "Close" );
			return;
		}
		m_pMessage->SetText( "The Minecraft assets are ready. Restarting..." );
#ifdef _WIN32
		// A detached helper waits 10 s for this process to exit (Steam still thinks the game runs for a while after it closes), then starts the game again.
		char szCmd[2048];
		V_snprintf( szCmd, sizeof( szCmd ), "cmd.exe /c \"ping -n 11 127.0.0.1 >nul && %s\"", lines[1].Get() );
		STARTUPINFOA si = { sizeof( si ) };
		PROCESS_INFORMATION pi = {};
		if ( CreateProcessA( NULL, szCmd, NULL, NULL, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, NULL, NULL, &si, &pi ) )
		{
			CloseHandle( pi.hThread );
			CloseHandle( pi.hProcess );
			engine->ClientCmd_Unrestricted( "quit" );
			return;
		}
#endif
		m_pMessage->SetText( "The Minecraft assets are ready. Restart the game to load them." );
		m_pClose->SetVisible( true );
		m_pClose->SetText( "Close" );
	}

	void ShowDir( bool bShow )
	{
		m_pDirLabel->SetVisible( bShow );
		m_pDir->SetVisible( bShow );
	}

	Label *m_pMessage, *m_pDetail, *m_pDirLabel;
	TextEntry *m_pDir;
	ProgressBar *m_pProgress;
	Button *m_pAction, *m_pClose;
	State_t m_State;
	float m_flStarted, m_flNextPoll;
};

bool SteveValidMinecraftName( const char *psz );	// c_steve_skins.cpp

// Asked once, on the first start after the import: which Minecraft account's skin should the Crafter wear?
static ConVar steve_skin_asked( "steve_skin_asked", "0", FCVAR_ARCHIVE, "Set once the Minecraft username window has been shown." );

class CSteveSkinDialog : public Frame
{
	DECLARE_CLASS_SIMPLE( CSteveSkinDialog, Frame );

public:
	CSteveSkinDialog() : BaseClass( NULL, "SteveSkinDialog" )
	{
		SetParent( enginevgui->GetPanel( PANEL_GAMEUIDLL ) );
		SetTitle( "tf2_steve: your skin", false );
		SetSizeable( false );
		SetDeleteSelfOnClose( true );
		SetSize( 520, 200 );

		Label *pMessage = new Label( this, "message", "What is your Minecraft username? The Crafter will wear that account's skin, with team-coloured armour "
													  "so everyone can still tell the teams apart. The skin is fetched from Mojang by name; nothing is verified." );
		pMessage->SetBounds( 20, 40, 480, 60 );
		pMessage->SetWrap( true );
		pMessage->SetContentAlignment( Label::a_northwest );
		m_pName = new TextEntry( this, "name" );
		m_pName->SetBounds( 20, 105, 480, 24 );
		m_pName->SetMaximumCharCount( 16 );
		m_pError = new Label( this, "error", "" );
		m_pError->SetBounds( 20, 132, 480, 20 );
		m_pError->SetFgColor( Color( 255, 120, 120, 255 ) );
		Button *pOk = new Button( this, "ok", "Use this skin", this, "ok" );
		pOk->SetBounds( 270, 160, 125, 28 );
		Button *pNo = new Button( this, "no", "No thanks", this, "no" );
		pNo->SetBounds( 405, 160, 95, 28 );

		// MoveToCenterOfScreen uses the parent's size, which is still 0 here.
		int sw, sh;
		surface()->GetScreenSize( sw, sh );
		SetPos( ( sw - 520 ) / 2, ( sh - 200 ) / 2 );
		SetVisible( true );
		Activate();
		m_pName->RequestFocus();
	}

	virtual void OnCommand( const char *command ) OVERRIDE
	{
		ConVarRef skin( "steve_skin_name" );
		if ( FStrEq( command, "ok" ) )
		{
			char szName[64];
			m_pName->GetText( szName, sizeof( szName ) );
			V_StripTrailingWhitespace( szName );
			if ( !SteveValidMinecraftName( szName ) )
			{
				m_pError->SetText( "A Minecraft username is 3 to 16 letters, digits or underscores." );
				return;
			}
			skin.SetValue( szName );
			Close();
		}
		else if ( FStrEq( command, "no" ) )
		{
			skin.SetValue( "default" );	// keep the original Steve skin
			Close();
		}
		else
			BaseClass::OnCommand( command );
	}

private:
	TextEntry *m_pName;
	Label *m_pError;
};

// Called once from the main menu's OnTick, which only runs when the menu is showing.
void SteveImport_Check()
{
	if ( CommandLine()->FindParm( "-steve_noimport" ) )
		return;
	if ( SteveAssetsImported() )
	{
		// The first start with the assets (the one after the import): ask for a username, unless one is already chosen.
		if ( !steve_skin_asked.GetBool() )
		{
			steve_skin_asked.SetValue( 1 );
			if ( !ConVarRef( "steve_skin_name" ).GetString()[0] )
				new CSteveSkinDialog();
		}
		return;
	}
	new CSteveImportDialog();
}

// Opens the import dialog even when the assets are already there (to import again from another version).
CON_COMMAND( steve_import, "Open the Minecraft asset import dialog." )
{
	static vgui::DHANDLE<CSteveImportDialog> s_hDialog;
	if ( s_hDialog.Get() )
	{
		s_hDialog->Activate();
		return;
	}
	s_hDialog = new CSteveImportDialog();
}
