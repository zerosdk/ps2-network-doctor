#ifndef P2ND_HDD_IRX_IMPORTS_H
#define P2ND_HDD_IRX_IMPORTS_H

#include <irx.h>
#include <sifman.h>
#include <sysclib.h>
#include <thbase.h>

/* sceAtaInit's function index is stable from ATAD 1.x; ask for the minimum
   compatible library version so launcher-resident ATAD variants can link. */
#define atad_IMPORTS_start DECLARE_IMPORT_TABLE(atad, 1, 0)
#define atad_IMPORTS_end   END_IMPORT_TABLE
#define I_sceAtaInit       DECLARE_IMPORT(4, sceAtaInit)

#endif
