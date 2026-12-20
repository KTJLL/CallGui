#include <windows.h>

#include "sim/sim.h"
#include "object.h"
#include "getdata/getdata.h"

#include "pe.h"

BOOL QueryProcedures(CPU& cpu, PBYTE pTarget, ULONG TargetRva, PBYTE Buffer, \
        PIMAGE_NT_HEADERS64 ntHeader, PIMAGE_SECTION_HEADER pSection, ULONG64 KernelBase, \
        peImage& pe){
    PRUNTIME_FUNCTION pFunc = pe.FindFunction(TargetRva);

    // 用"函数起始 VA"作为去重 key；fallback 时退化用 pTarget
    ULONG64 funcStart = pFunc ? (KernelBase + pFunc->BeginAddress) : (ULONG64)pTarget;
    static ULONG64 g_seenFuncStart[256];
    static int     g_seenFuncCount = 0;

    for (int i = 0; i < g_seenFuncCount; i++) {
        if (g_seenFuncStart[i] == funcStart) {
            SIM_LOG("[QueryProcedures] skip already-simulated func 0x%llX",
                    (unsigned long long)funcStart);
            return TRUE;
        }
    }
    if (g_seenFuncCount < (int)(sizeof(g_seenFuncStart)/sizeof(g_seenFuncStart[0])))
        g_seenFuncStart[g_seenFuncCount++] = funcStart;

    PBYTE pStart = 0;
    ULONG Size = 0;
    //memset(&cpu.globalSlots, 0, sizeof(cpu.globalSlots)); // 全部清零，包括所有寄存器、gslots
    //memset(&cpu.regs, 0, sizeof(cpu.regs));
    //memset(&cpu->host_stack, 0, STACK_SIZE);
	if (!pFunc){
        for (PBYTE i = pTarget; i > pTarget - 0x800; i--){
            if (IsFuncPrologue(i)){
                pStart = i;
                Size = pTarget - i;
                cpu.virtualCodeBase = KernelBase + i-Buffer;
                break;
            }
        }
    } else {
        pStart = Buffer + pFunc->BeginAddress;
        Size = pFunc->EndAddress - pFunc->BeginAddress;
        cpu.virtualCodeBase = KernelBase + pFunc->BeginAddress;
    }

    if (!pStart) return FALSE;

    cpu.codeBuffer = pStart;
    cpu.codeSize = Size;
    cpu.rip = cpu.virtualCodeBase;
    cpu.regs.values[ZYDIS_REGISTER_RSP] = cpu.stack_high - 0x100;
    //cpu.used_slots_count = 0;

    cpu.sim_run();

    return TRUE;
}

BOOL GetObjectFromFltMgr(ULONG64 Base){
	CHAR Path[MAX_PATH];
	GetSystemDirectoryA(Path, MAX_PATH);
	strcat(Path, "\\drivers\\fltmgr.sys");

	peImage fltmgr (Path);

    PIMAGE_THUNK_DATA64 pImpObCreateObjectTypeThunk = fltmgr.GetImportThunk("ntoskrnl.exe", "ObCreateObjectType");

    CPU cpu (fltmgr);
    cpu.realStart = Base;
    cpu.insertThunkHook(cpu.fullVirtualStart + (ULONG64)pImpObCreateObjectTypeThunk - (ULONG64)fltmgr.Buffer, SimObCreateObjectTypeEx);
    cpu.insertThunkHookImport("ntoskrnl.exe", "RtlInitUnicodeString", SimRtlInitUnicodeString);
    cpu.insertThunkHookImport("ntoskrnl.exe", "ExAllocatePoolWithTag", SimExAllocatePoolWithTag);
    cpu.insertThunkHookImport("ntoskrnl.exe", "memset", SimMemset);

    PIMAGE_SECTION_HEADER pEachSection = fltmgr.sections;
	for (int s = 0; s < fltmgr.ntHeaders->FileHeader.NumberOfSections; s++, pEachSection++) {
		if (pEachSection->SizeOfRawData == 0) continue;
		if (!(pEachSection->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;

        PBYTE sectionStart = fltmgr.Buffer + pEachSection->VirtualAddress;
        PBYTE sectionEnd = sectionStart + pEachSection->Misc.VirtualSize;

        for (PBYTE i=sectionStart;i<sectionEnd-6;i++){
            if (*i != 0xFF) continue;
            if (*(i+1) != 0x15) continue;

            if (*(PLONG)(i+2) + i + 6 == (PBYTE)&pImpObCreateObjectTypeThunk->u1.Function){
                SIM_LOG("[ FLT ] addr at 0x%lld\n", fltmgr.ntHeaders->OptionalHeader.ImageBase + i - fltmgr.Buffer);
                QueryProcedures(cpu, i, i-fltmgr.Buffer, fltmgr.Buffer, fltmgr.ntHeaders, pEachSection, fltmgr.ntHeaders->OptionalHeader.ImageBase, fltmgr);
            }
        }
    }

    return TRUE;
}

BOOL GetObjectFromPcwImage(ULONG64 Base){
	CHAR Path[MAX_PATH];
	GetSystemDirectoryA(Path, MAX_PATH);
	strcat(Path, "\\drivers\\pcw.sys");

	peImage pcw (Path);

    PIMAGE_THUNK_DATA64 pImpObCreateObjectTypeThunk = pcw.GetImportThunk("ntoskrnl.exe", "ObCreateObjectType");

    CPU cpu (pcw);
    cpu.realStart = Base;
    cpu.insertThunkHook(cpu.fullVirtualStart + (ULONG64)pImpObCreateObjectTypeThunk - (ULONG64)pcw.Buffer, SimObCreateObjectTypeEx);
    cpu.insertThunkHookImport("ntoskrnl.exe", "RtlInitUnicodeString", SimRtlInitUnicodeString);
    cpu.insertThunkHookImport("ntoskrnl.exe", "ExAllocatePoolWithTag", SimExAllocatePoolWithTag);
    cpu.insertThunkHookImport("ntoskrnl.exe", "memset", SimMemset);

    PIMAGE_SECTION_HEADER pEachSection = pcw.sections;
	for (int s = 0; s < pcw.ntHeaders->FileHeader.NumberOfSections; s++, pEachSection++) {
		if (pEachSection->SizeOfRawData == 0) continue;
		if (!(pEachSection->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;

        PBYTE sectionStart = pcw.Buffer + pEachSection->VirtualAddress;
        PBYTE sectionEnd = sectionStart + pEachSection->Misc.VirtualSize;

        for (PBYTE i=sectionStart;i<sectionEnd-6;i++){
            if (*i != 0xFF) continue;
            if (*(i+1) != 0x15) continue;

            if (*(PLONG)(i+2) + i + 6 == (PBYTE)&pImpObCreateObjectTypeThunk->u1.Function){
                SIM_LOG("[ PCW ] addr at 0x%lld\n", pcw.ntHeaders->OptionalHeader.ImageBase + i - pcw.Buffer);
                QueryProcedures(cpu, i, i-pcw.Buffer, pcw.Buffer, pcw.ntHeaders, pEachSection, pcw.ntHeaders->OptionalHeader.ImageBase, pcw);
            }
        }
    }

    return TRUE;
}

BOOL GetObjectFromNtosKrnl(peImage& krnl, ULONG64 realKernelBase){
	PIMAGE_SECTION_HEADER pSection = krnl.sections;

    ULONG ObCreateObjectTypeRVA = krnl.GetExportRva("ObCreateObjectType");
	
	ULONG ObCreateObjectTypeExRVA = 0;
	for(PBYTE i=krnl.Buffer+ObCreateObjectTypeRVA;i<krnl.Buffer+ObCreateObjectTypeRVA+0x20;i++){
		if(*(PULONG)i == 0xe8c93345){
			ObCreateObjectTypeExRVA = (ULONG)(*(PLONG)(i+4)+i-krnl.Buffer+8);
			break;
        }
	}

	ULONG64 KernelBase = krnl.ntHeaders->OptionalHeader.ImageBase;

    CPU cpu (krnl);

    cpu.realStart = realKernelBase;
    cpu.insertCallHook(KernelBase + ObCreateObjectTypeExRVA, SimObCreateObjectTypeEx);
    cpu.insertCallHookExport("ExAllocatePoolWithTag", SimExAllocatePoolWithTag);
    cpu.insertCallHookExport("memset", SimMemset);
    cpu.insertCallHookExport("RtlInitUnicodeString", SimRtlInitUnicodeString);

    PIMAGE_SECTION_HEADER pEachSection = pSection;
    PBYTE pLastTarget = 0;
	for (int s = 0; s < krnl.ntHeaders->FileHeader.NumberOfSections; s++, pEachSection++) {
		if (pEachSection->SizeOfRawData == 0) continue;
		if (!(pEachSection->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;

        PBYTE sectionStart = krnl.Buffer + pEachSection->VirtualAddress;
        PBYTE sectionEnd = sectionStart + pEachSection->Misc.VirtualSize;

        //uNameRVA = sectionStart - Buffer - pEachSection->PointerToRawData + pEachSection->VirtualAddress;
        LONG Pattern = ObCreateObjectTypeExRVA - pEachSection->VirtualAddress - 5;

        for (PBYTE i=sectionStart;i<sectionEnd-4;i++){
            if (*(PLONG)(i+1) == Pattern){
                if (*i == 0xe8){
					if ((ULONG)(i - krnl.Buffer - ObCreateObjectTypeRVA) < 0x20) {
                        Pattern--;
                        continue;
                    }
                    //printf("\ncalling at 0x%X ", FoaToRva(ntHeaders, pSection, i-Buffer));
					
                    QueryProcedures(cpu, i, i-krnl.Buffer, krnl.Buffer, krnl.ntHeaders, pSection, KernelBase, krnl);
                }
            }

            Pattern--;
        }
    }
	
	ULONG SeDefaultObjectMethodRVA = 0;
	PBYTE SeDefault = 0;
	PBYTE pObCreateObjectTypeEx = krnl.Buffer + ObCreateObjectTypeExRVA;
	for(PBYTE i=pObCreateObjectTypeEx;i<pObCreateObjectTypeEx+0x1000;i++){
		if(*(PULONG)i == 0x98838948 && *(PUSHORT)(i+4) == 0x0 && *(PUCHAR)(i+6) == 0x0){
			SeDefault = i;
		}
	}
	
	ULONG64 SeDefaultObjectMethod = 0;
	for(PBYTE i=SeDefault;i>(SeDefault-0x40);i--){
		if(*(PUSHORT)i == 0x8d48 && *(PUCHAR)(i+2) == 0x05){
			SeDefaultObjectMethodRVA = (ULONG)(*(PLONG)(i+3)+i-krnl.Buffer+7);
			SeDefaultObjectMethod = SeDefaultObjectMethodRVA + realKernelBase;
		}
	}

	for(int i=0;i<42;i++){
		if(procedureVAs[i][5] == 0){
			procedureVAs[i][5] = SeDefaultObjectMethod;
		}
	}
	return TRUE;
}

BOOL GetObjectData(peImage& krnl){
    int successcode = 0;

	DWORD dwReturn;
	PQUERY_DRIVERS_INFORMATION pQinf = (PQUERY_DRIVERS_INFORMATION)malloc(sizeof(QUERY_DRIVERS_INFORMATION));
	if (DeviceIoControl(hSys, CTL_CODE_QUERY_DRIVER_INFORMATION, NULL, 0, pQinf, sizeof(QUERY_DRIVERS_INFORMATION), &dwReturn, NULL)){
		for (int i=0;i<pQinf->numberOfDrivers;i++){
			if(_wcsnicmp(pQinf->infos[i].Name, L"pcw.sys", sizeof(pQinf->infos[i].Name)) == 0){
				if (GetObjectFromPcwImage(pQinf->infos[i].Base)) successcode ++;
			}
			if (_wcsnicmp(pQinf->infos[i].Name, L"FltMgr.sys", sizeof(pQinf->infos[i].Name)) == 0){
				if (GetObjectFromFltMgr(pQinf->infos[i].Base)) successcode ++;
			}
			if (_wcsnicmp(pQinf->infos[i].Name, L"ntoskrnl.exe", sizeof(pQinf->infos[i].Name)) == 0){
				if (GetObjectFromNtosKrnl(krnl, pQinf->infos[i].Base)) successcode ++;
			}
		}
	}

    return successcode == 3;
}