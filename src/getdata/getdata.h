#ifndef _GETDATA_H_
#define _GETDATA_H_

#include <windows.h>

#define SSDT_NUMBERS	401
#define SSSDT_NUMBERS	827

typedef struct _PROCEDURE_NAMES {
    const char *ObjectName;
    const WCHAR *ShortName;
    const char *ProcedureName[8];
    //char *DumpProcedure, *OpenProcedure, *CloseProcedure, *DeleteProcedure, *ParseProcedure, *SecurityProcedure, *QueryNameProcedure, *OkayToCloseProcedure;
} PROCEDURE_NAMES, *PPROCEDURE_NAMES;

extern ULONG64 OriginSSDTData[SSDT_NUMBERS];
extern const char* ssdtfunc[SSDT_NUMBERS];

extern ULONG64 OriginSSSDTData[SSSDT_NUMBERS];
extern const char* sssdtfunc[SSSDT_NUMBERS];

extern const PROCEDURE_NAMES procedureNames[42];
extern ULONG64 procedureVAs[42][8];

#endif