#include <stdio.h>
#include <wchar.h>
#include <windows.h>

#include "defines.h"
#include "main.h"
#include "getdata.h"
#include "sim.h"
#include "pe.h"

DWORD RvaToFoa(PIMAGE_NT_HEADERS64 ntHeader, PIMAGE_SECTION_HEADER pSection, DWORD RVA) {
	for (int i = 0; i < ntHeader->FileHeader.NumberOfSections; i++, pSection++) {
		if (RVA >= pSection->VirtualAddress && RVA < pSection->VirtualAddress + pSection->Misc.VirtualSize) {
			return (RVA - pSection->VirtualAddress) + pSection->PointerToRawData;
		}
	}
	return 0;
}

DWORD FoaToRva(PIMAGE_NT_HEADERS64 ntHeaders, PIMAGE_SECTION_HEADER pSection, DWORD FOA) {
	for (int i = 0; i < ntHeaders->FileHeader.NumberOfSections; i++, pSection++) {
		if (FOA >= pSection->PointerToRawData && 
			FOA < pSection->PointerToRawData + pSection->SizeOfRawData) {
			return (FOA - pSection->PointerToRawData) + pSection->VirtualAddress;
		}
	}
	return 0;
}

static BOOL IsFuncPrologue(PBYTE p) {
    /* ---- 形式 1: push <reg>; sub rsp, imm32/imm8 ---- */
    /* push rbx/rbp/rsi/rdi 的长编码 FF F3/F5/F6/F7 + 48 81/83 EC */
    if ((p[0] == 0xFF &&
         (p[1] == 0xF3 || p[1] == 0xF5 || p[1] == 0xF6 || p[1] == 0xF7)) &&
        p[2] == 0x48 && (p[3] == 0x81 || p[3] == 0x83) && p[4] == 0xEC)
        return TRUE;

    /* push rbx/rbp/rsi/rdi 的短编码 53/55/56/57 + 48 81/83 EC */
    if ((p[0] == 0x53 || p[0] == 0x55 || p[0] == 0x56 || p[0] == 0x57) &&
        p[1] == 0x48 && (p[2] == 0x81 || p[2] == 0x83) && p[3] == 0xEC)
        return TRUE;

    /* push r12-r15: 41 54/55/56/57 + 48 81/83 EC */
    if (p[0] == 0x41 &&
        (p[1] == 0x54 || p[1] == 0x55 || p[1] == 0x56 || p[1] == 0x57) &&
        p[2] == 0x48 && (p[3] == 0x81 || p[3] == 0x83) && p[4] == 0xEC)
        return TRUE;

    /* ---- 形式 2: mov [rsp+8], rbx/rbp/rsi/rdi; sub rsp, imm ---- */
    if (p[0] == 0x48 && p[1] == 0x89 &&
        (p[2] == 0x5C || p[2] == 0x6C || p[2] == 0x74 || p[2] == 0x7C) &&
        p[3] == 0x24 && p[4] == 0x08 &&
        p[5] == 0x48 && (p[6] == 0x81 || p[6] == 0x83) && p[7] == 0xEC)
        return TRUE;

    /* mov [rsp+8], r12-r15: 4C 89 64/6C/74/7C 24 08 ... */
    if (p[0] == 0x4C && p[1] == 0x89 &&
        (p[2] == 0x64 || p[2] == 0x6C || p[2] == 0x74 || p[2] == 0x7C) &&
        p[3] == 0x24 && p[4] == 0x08)
        return TRUE;

    /* ---- 形式 3: mov rax, rsp（帧指针式序言） ---- */
    if (p[0] == 0x48 && p[1] == 0x8B && p[2] == 0xC4)
        return TRUE;

    /* ---- 形式 4: 纯 sub rsp, imm（无保存寄存器） ---- */
    if (p[0] == 0x48 && p[1] == 0x83 && p[2] == 0xEC)
        return TRUE;
    if (p[0] == 0x48 && p[1] == 0x81 && p[2] == 0xEC)
        return TRUE;

    return FALSE;
}

PRUNTIME_FUNCTION FindLastRuntimeFuncBefore(
    PVOID Buffer, PIMAGE_NT_HEADERS ntHeaders, DWORD targetRva, PIMAGE_SECTION_HEADER pSection)
{
    PIMAGE_DATA_DIRECTORY dir =
        &ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (dir->VirtualAddress == 0 || dir->Size == 0) return NULL;

    DWORD tableOffset = RvaToFoa(ntHeaders, pSection, dir->VirtualAddress);
    if (!tableOffset)
        return NULL;

    // 计算文件内实际可读的字节数，避免越过 SizeOfRawData
    DWORD rawAvail = dir->Size;
    {
        // 定位所在节，取 raw 尾部限制
        PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(ntHeaders);
        for (WORD i = 0; i < ntHeaders->FileHeader.NumberOfSections; ++i, ++sec) {
            if (dir->VirtualAddress >= sec->VirtualAddress &&
                dir->VirtualAddress < sec->VirtualAddress + (sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData))
            {
                DWORD rawRemain = sec->PointerToRawData + sec->SizeOfRawData - tableOffset;
                if (rawRemain < rawAvail) rawAvail = rawRemain;
                break;
            }
        }
    }

    DWORD numEntries = rawAvail / sizeof(RUNTIME_FUNCTION);
    if (numEntries == 0) return NULL;

    PRUNTIME_FUNCTION pTable = (PRUNTIME_FUNCTION)((PBYTE)Buffer + tableOffset);

    // 二分查找：找最后一个 BeginAddress <= targetRva
    DWORD left = 0, right = numEntries, result = (DWORD)-1;
    while (left < right) {
        DWORD mid = left + (right - left) / 2;
        if (pTable[mid].BeginAddress <= targetRva) {
            result = mid;
            left = mid + 1;
        } else {
            right = mid;
        }
    }
    return (result == (DWORD)-1) ? NULL : &pTable[result];
}

BOOL QueryProcedures(CPU* cpu, PBYTE pTarget, ULONG TargetRva, PBYTE Buffer, \
        PIMAGE_NT_HEADERS64 ntHeader, PIMAGE_SECTION_HEADER pSection, ULONG64 KernelBase){
    PRUNTIME_FUNCTION pFunc = FindLastRuntimeFuncBefore(Buffer, ntHeader, TargetRva, pSection);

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
    memset(&cpu->globalSlots, 0, sizeof(cpu->globalSlots)); // 全部清零，包括所有寄存器、gslots
    memset(&cpu->regs, 0, sizeof(cpu->regs));
    //memset(&cpu->host_stack, 0, STACK_SIZE);
	if (!pFunc){
        for (PBYTE i = pTarget; i > pTarget - 0x800; i--){
            if (IsFuncPrologue(i)){
                pStart = i;
                Size = pTarget - i;
                cpu->virtualCodeBase = KernelBase + FoaToRva(ntHeader, pSection, i-Buffer);
                break;
            }
        }
    } else {
        pStart = Buffer + RvaToFoa(ntHeader, pSection, pFunc->BeginAddress);
        Size = pFunc->EndAddress - pFunc->BeginAddress;
        cpu->virtualCodeBase = KernelBase + pFunc->BeginAddress;
    }

    if (!pStart) return FALSE;

    cpu->codeBuffer = pStart;
    cpu->codeSize = Size;
    cpu->rip = cpu->virtualCodeBase;
    cpu->regs.values[ZYDIS_REGISTER_RSP] = cpu->stack_high - 0x100;
    cpu->used_slots_count = 0;

    sim_run(cpu);

    return TRUE;
}

BOOL GetOriginDataFromNtOsKrnlImage() {
	QUERY_SSDT_INFORMATION qsinf;
	ULONG64 ssdtNumber = SSDT_NUMBERS;
	DWORD dwReturn;
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_SSDT_DATA, (PVOID)&ssdtNumber, sizeof(ULONG64), (PVOID)&qsinf, sizeof(QUERY_SSDT_INFORMATION), &dwReturn, NULL)) {
		return FALSE;
	}

	CHAR NtOsKrnlPath[MAX_PATH];
	GetSystemDirectoryA(NtOsKrnlPath, MAX_PATH);
	strcat(NtOsKrnlPath, "\\ntoskrnl.exe");

	HANDLE hFile = CreateFileA(NtOsKrnlPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE) return FALSE;

	DWORD fileSize = GetFileSize(hFile, NULL);
	if (fileSize == INVALID_FILE_SIZE) {
		CloseHandle(hFile);
		return FALSE;
	}

	PBYTE Buffer = (PBYTE)VirtualAlloc(NULL, fileSize, MEM_COMMIT, PAGE_READWRITE);
	if (!Buffer) {
		CloseHandle(hFile);
		return FALSE;
	}

	DWORD bytesRead;
	if (!ReadFile(hFile, Buffer, fileSize, &bytesRead, NULL)) {
		CloseHandle(hFile);
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}

	CloseHandle(hFile);

	PIMAGE_DOS_HEADER dosHeader = (PIMAGE_DOS_HEADER)Buffer;
	if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE) {
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}

	PIMAGE_NT_HEADERS64 ntHeaders = (PIMAGE_NT_HEADERS64)(Buffer + dosHeader->e_lfanew);
	if (ntHeaders->Signature != IMAGE_NT_SIGNATURE) {
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	PIMAGE_SECTION_HEADER pSection = IMAGE_FIRST_SECTION(ntHeaders);

	ULONG32 KiServiceTableRVA = qsinf.KiServiceTableAddr - qsinf.KernelBase;
	PULONG64 KiServiceTableImage = (PULONG64)(Buffer + RvaToFoa(ntHeaders, pSection, KiServiceTableRVA));
	ULONG64 KernelImageBase = ntHeaders->OptionalHeader.ImageBase;
	for (int i = 0; i < SSDT_NUMBERS; i++) {
		ULONG OriginKiServiceTableEntryRVA = KiServiceTableImage[i] - KernelImageBase;
		ULONG64 OriginKiServiceTableEntryVA = OriginKiServiceTableEntryRVA + qsinf.KernelBase;
		OriginSSDTData[i] = OriginKiServiceTableEntryVA;
	}

	pSection = IMAGE_FIRST_SECTION(ntHeaders);
	
	ULONG exportDirFOA = RvaToFoa(ntHeaders, pSection, ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress);
	if (!exportDirFOA){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	PIMAGE_EXPORT_DIRECTORY ExportDir = (PIMAGE_EXPORT_DIRECTORY)(Buffer+exportDirFOA);
	
	DWORD* AddrFunctions = (DWORD*)(Buffer + RvaToFoa(ntHeaders, pSection, ExportDir->AddressOfFunctions));
	DWORD* AddrNames = (DWORD*)(Buffer + RvaToFoa(ntHeaders, pSection, ExportDir->AddressOfNames));
	WORD* AddrOrdinals = (WORD*)(Buffer + RvaToFoa(ntHeaders, pSection, ExportDir->AddressOfNameOrdinals));
	
	ULONG ObCreateObjectTypeFOA = 0;
	ULONG RtlInitUnicodeStringRVA = 0;
	ULONG RtlDuplicateUnicodeStringRVA = 0;
    ULONG memsetRVA = 0;
	for(int i=0;i<ExportDir->NumberOfNames;i++){
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "ObCreateObjectType") == 0){
			ObCreateObjectTypeFOA = RvaToFoa(ntHeaders, pSection, AddrFunctions[AddrOrdinals[i]]);
			continue;
		}
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "RtlInitUnicodeString") == 0){
			RtlInitUnicodeStringRVA = AddrFunctions[AddrOrdinals[i]];
			continue;
		}
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "RtlDuplicateUnicodeString") == 0){
			RtlDuplicateUnicodeStringRVA = AddrFunctions[AddrOrdinals[i]];
			continue;
		}
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "memset") == 0){
			memsetRVA = AddrFunctions[AddrOrdinals[i]];
			continue;
		}
	}
	if(!ObCreateObjectTypeFOA || !RtlInitUnicodeStringRVA){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	ULONG ObCreateObjectTypeExRVA = 0;
	for(PBYTE i=Buffer+ObCreateObjectTypeFOA;i<Buffer+ObCreateObjectTypeFOA+0x20;i++){
		if(*(PULONG)i == 0xe8c93345){
			ObCreateObjectTypeExRVA = (ULONG)(*(PLONG)(i+4)+FoaToRva(ntHeaders, pSection, i-Buffer)+8);
			break;
			//printf("0x%X 0x%X\n", ObCreateObjectTypeExRVA, FoaToRva(ntHeaders, pSection, i-Buffer));
		}
	}

	ULONG64 KernelBase = ntHeaders->OptionalHeader.ImageBase;

    static uint8_t stack_mem[STACK_SIZE]; 	// 放静态区，避免爆栈

    static CPU cpu;
    memset(&cpu, 0, sizeof(CPU));
    cpu.host_stack = stack_mem;                        // 映射到主机的栈缓冲区
    cpu.stack_low = KERNEL_STACK_BASE;                  // 0xC000000000000000
    cpu.stack_high = KERNEL_STACK_BASE + STACK_SIZE;     // 0xC000000000010000

    cpu.call_hooks[cpu.n_call_hooks++] = (CallHook){
        KernelBase + ObCreateObjectTypeExRVA,
        [] (CPU* cpu) {
            // ---------- 打印 RCX 指向的 UNICODE_STRING 及其字符串 ----------
            ULONG64 rcx = readRegister(cpu, ZYDIS_REGISTER_RCX, 8);
            printf("[ObCreateObjectTypeEx] RCX=0x%llX Called at 0x%llX\n", (unsigned long long)rcx, cpu->rip);

            if (rcx) {
                UNICODE_STRING us = {0};
                if (readVirtualMemory(cpu, rcx, sizeof(us), &us)) {
                    printf("  UNICODE_STRING { Length=0x%X, MaximumLength=0x%X, Buffer=0x%llX }\n",
                        us.Length, us.MaximumLength, (unsigned long long)us.Buffer);

                    if (us.Buffer && us.Length > 0) {
                        // 限长防止读到非字符串区域后被 %ls 拉爆
                        UINT maxBytes = us.Length;
                        if (maxBytes > 256 * sizeof(WCHAR)) maxBytes = 256 * sizeof(WCHAR);
                        WCHAR wbuf[257] = {0};
                        if (readVirtualMemory(cpu, (ULONG64)us.Buffer, maxBytes, wbuf)) {
                            wbuf[maxBytes / sizeof(WCHAR)] = L'\0';
                            // MSVC 下 printf 的 %ls 即宽字符串（等价 C99 的 %ls）
                            printf("  TypeName = \"%ls\"\n", wbuf);
                        } else {
                            printf("  [ERR] read UNICODE_STRING.Buffer @0x%llX failed\n",
                                (unsigned long long)us.Buffer);
                        }
                    } else {
                        printf("  TypeName = <NULL or empty>\n");
                    }
                } else {
                    printf("  [ERR] read UNICODE_STRING @0x%llX failed\n",
                        (unsigned long long)rcx);
                }
            }

            ULONG64 rdx = readRegister(cpu, ZYDIS_REGISTER_RDX, 8);
            printf("[ObCreateObjectTypeEx] RDX=0x%llX\n", (unsigned long long)rdx);

            // ---------- dump [RDX+0x30] 起连续 8 个 ULONG64 ----------
            printf("  Dump [RDX+0x30 .. RDX+0x70], 8 x ULONG64:\n");
            for (int k = 0; k < 8; ++k) {
                ULONG64 addr = rdx + 0x30 + (ULONG64)k * 8;
                ULONG64 v    = 0;
                if (readVirtualMemory(cpu, addr, sizeof(v), &v))
                    printf("    [RDX+0x%02X] = 0x%016llX\n", 0x30 + k * 8, (unsigned long long)v);
                else
                    printf("    [RDX+0x%02X] = <read failed>\n", 0x30 + k * 8);
            }
        }
    };

    cpu.call_hooks[cpu.n_call_hooks++] = (CallHook){
        KernelBase + memsetRVA,
        [] (CPU* cpu) {
            ULONG64 dest = readRegister(cpu, ZYDIS_REGISTER_RCX, 8);
            ULONG64 val  = readRegister(cpu, ZYDIS_REGISTER_RDX, 8) & 0xFF;
            ULONG64 size = readRegister(cpu, ZYDIS_REGISTER_R8,  8);

            // 把 val 复制成 8 字节的填充值
            ULONG64 fill = 0x0101010101010101ULL * val;

            ULONG64 p = dest, remain = size;
            while (remain > 0) {
                UINT chunk = (remain > 8) ? 8 : (UINT)remain;
                if (!writeVirtualMemory(cpu, p, chunk, &fill)) {
                    SIM_ERR("[memset] write fail @0x%llX", (unsigned long long)p);
                    break;
                }
                p      += chunk;
                remain -= chunk;
            }

            // 返回值 = dest（RCX 原值）
            writeRegister(cpu, ZYDIS_REGISTER_RAX, 8, dest);

            SIM_LOG("[memset] dest=0x%llX val=0x%02llX size=0x%llX",
                    (unsigned long long)dest, (unsigned long long)val,
                    (unsigned long long)size);
        }
    };

    cpu.call_hooks[cpu.n_call_hooks++] = (CallHook){ KernelBase + RtlInitUnicodeStringRVA, [] (CPU* cpu){
        ULONG64 destAddr = readRegister(cpu, ZYDIS_REGISTER_RCX, 8);
        ULONG64 srcAddr  = readRegister(cpu, ZYDIS_REGISTER_RDX, 8);

        UNICODE_STRING us;
        memset(&us, 0, sizeof(us));

        if (srcAddr != 0) {
            // 逐 WCHAR 扫描源字符串（模拟器不执行真实实现，只能扫描）
            USHORT length = 0;
            const USHORT kMaxLen = 0xFFFE;           // MaximumLength 是 USHORT
            ULONG64 p = srcAddr;
            for (;;) {
                WCHAR ch = 0;
                if (!readVirtualMemory(cpu, p, sizeof(WCHAR), &ch)) {
                    SIM_ERR("[SimRtlInitUnicodeString] read source WCHAR failed @0x%llX", p);
                    return;                          // 源不可读，直接放弃（真实实现在这里也是 UB）
                }
                if (ch == L'\0') break;
                length += sizeof(WCHAR);
                p      += sizeof(WCHAR);
                if (length >= kMaxLen) break;        // 防止 USHORT 溢出
            }
            us.Length        = length;
            us.MaximumLength = (USHORT)(length + sizeof(WCHAR));
            us.Buffer        = (PWSTR)srcAddr;       // 只存指针
        }

        // 写回目标 UNICODE_STRING（16 字节）
        if (!writeVirtualMemory(cpu, destAddr, sizeof(UNICODE_STRING), &us)) {
            SIM_ERR("[SimRtlInitUnicodeString] write dest UNICODE_STRING failed @0x%llX", destAddr);
            return;
        }

        // 日志（可选）
        SIM_LOG("[SimRtlInitUnicodeString] dest=0x%llX src=0x%llX len=%u maxlen=%u",
                (unsigned long long)destAddr,
                (unsigned long long)srcAddr,
                us.Length, us.MaximumLength);
    }};

    cpu.ntHeaders = ntHeaders;
    cpu.ImageBuffer = Buffer;
    cpu.fullVirtualStart = KernelBase;
    cpu.fullVirtualSize = 0x20000000;

    PIMAGE_SECTION_HEADER pEachSection = pSection;
    PBYTE pLastTarget = 0;
	for (int s = 0; s < ntHeaders->FileHeader.NumberOfSections; s++, pEachSection++) {
		if (pEachSection->SizeOfRawData == 0) continue;
		if (!(pEachSection->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;

        PBYTE sectionStart = Buffer + pEachSection->PointerToRawData;
        PBYTE sectionEnd = sectionStart + pEachSection->SizeOfRawData;

        //uNameRVA = sectionStart - Buffer - pEachSection->PointerToRawData + pEachSection->VirtualAddress;
        LONG Pattern = ObCreateObjectTypeExRVA - pEachSection->VirtualAddress - 5;

        for (PBYTE i=sectionStart;i<sectionEnd-4;i++){
            if (*(PLONG)(i+1) == Pattern){
                if (*i == 0xe8){
					if ((ULONG)(i - Buffer - ObCreateObjectTypeFOA) < 0x20) {
                        Pattern--;
                        continue;
                    }
                    //printf("\ncalling at 0x%X ", FoaToRva(ntHeaders, pSection, i-Buffer));
					
                    QueryProcedures(&cpu, i, FoaToRva(ntHeaders, pSection, i-Buffer), Buffer, ntHeaders, pSection, KernelBase);
                }
            }

            Pattern--;
        }
    }
	
	ULONG SeDefaultObjectMethodRVA = 0;
	PBYTE SeDefault = 0;
	PBYTE pObCreateObjectTypeEx = Buffer + RvaToFoa(ntHeaders, pSection, ObCreateObjectTypeExRVA);
	for(PBYTE i=pObCreateObjectTypeEx;i<pObCreateObjectTypeEx+0x1000;i++){
		if(*(PULONG)i == 0x98838948 && *(PUSHORT)(i+4) == 0x0 && *(PUCHAR)(i+6) == 0x0){
			SeDefault = i;
		}
	}
	
	ULONG64 SeDefaultObjectMethod = 0;
	for(PBYTE i=SeDefault;i>(SeDefault-0x40);i--){
		if(*(PUSHORT)i == 0x8d48 && *(PUCHAR)(i+2) == 0x05){
			SeDefaultObjectMethodRVA = (ULONG)(*(PLONG)(i+3)+FoaToRva(ntHeaders, pSection, i-Buffer)+7);
			//printf("0x%X\n", SeDefaultObjectMethodRVA);
			SeDefaultObjectMethod = SeDefaultObjectMethodRVA + qsinf.KernelBase;
		}
	}

	for(int i=0;i<42;i++){
		if(procedureVAs[i][5] == 0){
			procedureVAs[i][5] = SeDefaultObjectMethod;
		}
	}

	VirtualFree(Buffer, 0, MEM_RELEASE);
	return TRUE;
}

BOOL GetOriginSSSDTData(){
	QUERY_SSSDT_INFORMATION qsinf;
	ULONG64 sssdtNumber = SSSDT_NUMBERS;
	DWORD dwReturn;
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_SSSDT_DATA, (PVOID)&sssdtNumber, sizeof(ULONG64), (PVOID)&qsinf, sizeof(QUERY_SSSDT_INFORMATION), &dwReturn, NULL)) {
		return FALSE;
	}
	
	CHAR Win32kPath[MAX_PATH];
	GetSystemDirectoryA(Win32kPath, MAX_PATH);
	strcat(Win32kPath, "\\win32k.sys");
	
	HANDLE hFile = CreateFileA(Win32kPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE) return FALSE;
	
	DWORD fileSize = GetFileSize(hFile, NULL);
	if (fileSize == INVALID_FILE_SIZE){
		CloseHandle(hFile);
		return FALSE;
	}
	
	PBYTE Buffer = (PBYTE)VirtualAlloc(NULL, fileSize, MEM_COMMIT, PAGE_READWRITE);
	if (!Buffer){
		CloseHandle(hFile);
		return FALSE;
	}
	
	DWORD bytesRead;
	if(!ReadFile(hFile, Buffer, fileSize, &bytesRead, NULL)){
		CloseHandle(hFile);
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	CloseHandle(hFile);
	
	PIMAGE_DOS_HEADER dosHeader = (PIMAGE_DOS_HEADER)Buffer;
	if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	PIMAGE_NT_HEADERS64 ntHeaders = (PIMAGE_NT_HEADERS64)(Buffer + dosHeader->e_lfanew);
	if (ntHeaders->Signature != IMAGE_NT_SIGNATURE){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	PIMAGE_SECTION_HEADER pSection = IMAGE_FIRST_SECTION(ntHeaders);
	
	INT8* pDriverEntry = (INT8*)(Buffer + RvaToFoa(ntHeaders, pSection, ntHeaders->OptionalHeader.AddressOfEntryPoint));
	PULONG64 W32pServiceTable = NULL;
	for(INT8* i=pDriverEntry;i<pDriverEntry + 0x500;i++){		// 从DriverEntry开始搜索w32pServiceTable的引用 0x500字节即可
		UINT8 v0 = *i;
		if (v0 != 0x48) continue;
		
		UINT16 v1, v11;
		UINT32 v7, v13;
		v1 = *(PWORD)(i+1);
		v7 = *(PDWORD)(i+7);
		v11 = *(PWORD)(i+11);
		
		if(v1 == 0x0d8d && v7 == 0x20246c89 && v11 == 0x15ff){
			//INT32 PatternDWORD13 = (ULONG64)i - (ULONG64)Buffer - _imp_KeAddSystemServiceTableRVA;
			
			if(1){
				INT32 v13 = *(PDWORD)(i+13);
				INT32 v3 = *(PDWORD)(i+3);
				DWORD W32pServiceTableRVA = v3 + FoaToRva(ntHeaders, pSection, (DWORD)(i - (INT8*)Buffer)) + 7;
				W32pServiceTable = (PULONG64)(Buffer + RvaToFoa(ntHeaders, pSection, W32pServiceTableRVA));
				break;
			}
		}
	}
	
	if(!W32pServiceTable){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	for(int i=0;i<SSSDT_NUMBERS;i++){
		OriginSSSDTData[i] = W32pServiceTable[i] - ntHeaders->OptionalHeader.ImageBase + qsinf.Win32kBase;
	}
	
	VirtualFree(Buffer, 0, MEM_RELEASE);
    return TRUE;
}