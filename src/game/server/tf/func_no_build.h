//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Place where we can't build things.
//
// $NoKeywords: $
//=============================================================================//

#ifndef TF_FUNC_NO_BUILD_H
#define TF_FUNC_NO_BUILD_H

#ifdef _WIN32
#pragma once
#endif

#include "steve/steve_shots.h"

class CBaseObject;
class Vector;

//-----------------------------------------------------------------------------
// Is a given point contained within any construction yard?
//-----------------------------------------------------------------------------
bool PointInNoBuild( const Vector &vecBuildOrigin, const CBaseObject* pObj );
bool PointInNoBuildForSteve( const Vector &vecPoint, int iBuilderTeam );
// The active no-build zones and respawn rooms, as boxes, for Steve's clients (SteveZone_t).
void Steve_CollectNoBuildZones( CUtlVector< SteveZone_t > &zones );

#endif // TF_FUNC_NO_BUILD_H
