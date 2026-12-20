#include <windows.h>

#include <main.h>

BOOL IsFuncPrologue(PBYTE p);

void SimObCreateObjectTypeEx(CPU& cpu);
void SimExAllocatePoolWithTag(CPU& cpu);
void SimMemset(CPU& cpu);
void SimRtlInitUnicodeString(CPU& cpu);
