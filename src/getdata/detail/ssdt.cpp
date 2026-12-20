#include <windows.h>

#include "getdata/getdata.h"
#include <pe.h>

#include <main.h>

BOOL GetSSDTData(peImage& krnl){
	QUERY_SSDT_INFORMATION qsinf;
	ULONG64 ssdtNumber = SSDT_NUMBERS;
	DWORD dwReturn;
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_SSDT_DATA, (PVOID)&ssdtNumber, sizeof(ULONG64), (PVOID)&qsinf, sizeof(QUERY_SSDT_INFORMATION), &dwReturn, NULL)) {
		return FALSE;
	}

    ULONG32 KiServiceTableRVA = qsinf.KiServiceTableAddr - qsinf.KernelBase;
	PULONG64 KiServiceTableImage = (PULONG64)(krnl.Buffer + KiServiceTableRVA);
	ULONG64 KernelImageBase = krnl.ntHeaders->OptionalHeader.ImageBase;
	for (int i = 0; i < SSDT_NUMBERS; i++) {
		ULONG OriginKiServiceTableEntryRVA = KiServiceTableImage[i] - KernelImageBase;
		ULONG64 OriginKiServiceTableEntryVA = OriginKiServiceTableEntryRVA + qsinf.KernelBase;
		OriginSSDTData[i] = OriginKiServiceTableEntryVA;
	}

    return TRUE;
}