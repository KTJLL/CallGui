#include <windows.h>
#include <main.h>
#include <pe.h>

BOOL GetSSSDTData();
BOOL GetSSDTData(peImage& krnl);
BOOL GetObjectData(peImage& krnl);