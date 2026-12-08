/******************************************************************************
Module:  MdAssoc.h
Notices: MD Viewer
Purpose: Per-user file association (HKCU only, no elevation needed).
******************************************************************************/


#pragma once

#include "..\CmnHdr.h"


///////////////////////////////////////////////////////////////////////////////


BOOL MdAssoc_Register(void);         // ProgId, extensions, Applications key
BOOL MdAssoc_Unregister(void);       // removes everything, restores previous
BOOL MdAssoc_IsRegistered(void);     // our ProgId exists
BOOL MdAssoc_IsCurrent(void);        // ... and points to this executable
BOOL MdAssoc_IsDefault(void);        // .md actually opens with this executable


//////////////////////////////// End of File //////////////////////////////////
