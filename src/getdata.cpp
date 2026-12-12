#include <stdio.h>
#include <wchar.h>
#include <windows.h>

#include "defines.h"
#include "main.h"
#include "getdata.h"
#include "sim.h"

void hexdump(const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;

    for (size_t i = 0; i < len; i += 16) {
        /* 1. 偏移 */
        printf("%08zx  ", i);

        /* 2. 十六进制部分 */
        for (size_t j = 0; j < 16; j++) {
            if (i + j < len)
                printf("%02x ", p[i + j]);
            else
                printf("   ");          /* 不足的用空格补 */
            if (j == 7) printf(" ");    /* 中间多一个空格，方便眼睛分组 */
        }

        /* 3. ASCII 部分 */
        printf(" |");
        for (size_t j = 0; j < 16 && i + j < len; j++) {
            unsigned char c = p[i + j];
            putchar((c >= 0x20 && c <= 0x7e) ? c : '.');
        }
        printf("|\n");
    }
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

void SimObCreateObjectTypeEx(CPU& cpu){
    // ---------- 打印 RCX 指向的 UNICODE_STRING 及其字符串 ----------
    ULONG64 rcx = cpu.readRegister(ZYDIS_REGISTER_RCX, 8);
    SIM_LOG("[ObCreateObjectTypeEx] RCX=0x%llX Called at 0x%llX\n", (unsigned long long)rcx, cpu.rip);

    if (rcx) {
        UNICODE_STRING us = {0};
        if (cpu.readVirtualMemory(rcx, sizeof(us), &us)) {
            SIM_LOG("  UNICODE_STRING { Length=0x%X, MaximumLength=0x%X, Buffer=0x%llX }\n",
                us.Length, us.MaximumLength, (unsigned long long)us.Buffer);

            if (us.Buffer && us.Length > 0) {
                // 限长防止读到非字符串区域后被 %ls 拉爆
                UINT maxBytes = us.Length;
                if (maxBytes > 256 * sizeof(WCHAR)) maxBytes = 256 * sizeof(WCHAR);
                WCHAR wbuf[257] = {0};
                if (cpu.readVirtualMemory((ULONG64)us.Buffer, maxBytes, wbuf)) {
                    wbuf[maxBytes / sizeof(WCHAR)] = L'\0';
                    // MSVC 下 printf 的 %ls 即宽字符串（等价 C99 的 %ls）
                    SIM_LOG("  TypeName = \"%ls\"\n", wbuf);
                } else {
                    SIM_LOG("  [ERR] read UNICODE_STRING.Buffer @0x%llX failed\n",
                        (unsigned long long)us.Buffer);
                }

                BOOL bEscape = FALSE;
                for (int i=0;i<42;i++){
                    if (wcscmp(procedureNames[i].ShortName, wbuf) == 0){
                        ULONG64 rdx = cpu.readRegister(ZYDIS_REGISTER_RDX, 8);
                        ULONG64 procedures[8];
                        for (int j=0;j<8;j++){
                            if (cpu.readVirtualMemory(rdx+0x30+j*8, 8, &procedures[j])){
                                if (procedures[j] != 0){
                                    procedures[j] = procedures[j] - cpu.fullVirtualStart + cpu.realStart;
                                }
                            } else {
                                procedures[j] = 0;
                                SIM_ERR("  Cannot access memory at 0x%llX calling at 0x%llX", rdx+0x30+j*8, cpu.rip);
                            }
                        }

                        memcpy(&procedureVAs[i], procedures, sizeof(procedures));
                        bEscape = TRUE;
                        break;
                    }
                }
                if (!bEscape){
                    SIM_ERR("  Cannot match name at 0x%llX calling at 0x%llX", (ULONG64)us.Buffer, cpu.rip);
                    //hexdump(wbuf, sizeof(wbuf));
                }
            } else {
                SIM_LOG("  TypeName = <NULL or empty>\n");
            }
        } else {
            SIM_LOG("  [ERR] read UNICODE_STRING @0x%llX failed\n",
                (unsigned long long)rcx);
        }
    }

    ULONG64 rdx = cpu.readRegister(ZYDIS_REGISTER_RDX, 8);
    SIM_LOG("[ObCreateObjectTypeEx] RDX=0x%llX\n", (unsigned long long)rdx);

    // ---------- dump [RDX+0x30] 起连续 8 个 ULONG64 ----------
    SIM_LOG("  Dump [RDX+0x30 .. RDX+0x70], 8 x ULONG64:\n");
    for (int k = 0; k < 8; ++k) {
        ULONG64 addr = rdx + 0x30 + (ULONG64)k * 8;
        ULONG64 v    = 0;
        if (cpu.readVirtualMemory(addr, sizeof(v), &v))
            SIM_LOG("    [RDX+0x%02X] = 0x%016llX\n", 0x30 + k * 8, (unsigned long long)v);
        else
            SIM_LOG("    [RDX+0x%02X] = <read failed>\n", 0x30 + k * 8);
    }
}

#define POOL_START  0xD000000000000000
ULONG UsedPoolSize = 0;

void SimExAllocatePoolWithTag(CPU& cpu){
    ULONG64 size  = cpu.readRegister(ZYDIS_REGISTER_RDX, 8);
    cpu.writeRegister(ZYDIS_REGISTER_RAX, 8, POOL_START + UsedPoolSize);
    UsedPoolSize += size;
}

void SimMemset(CPU& cpu) {
    ULONG64 dest = cpu.readRegister(ZYDIS_REGISTER_RCX, 8);
    ULONG64 val  = cpu.readRegister(ZYDIS_REGISTER_RDX, 8) & 0xFF;
    ULONG64 size = cpu.readRegister(ZYDIS_REGISTER_R8,  8);

    // 把 val 复制成 8 字节的填充值
    ULONG64 fill = 0x0101010101010101ULL * val;

    ULONG64 p = dest, remain = size;
    while (remain > 0) {
        UINT chunk = (remain > 8) ? 8 : (UINT)remain;
        if (!cpu.writeVirtualMemory(p, chunk, &fill)) {
            SIM_ERR("[memset] write fail @0x%llX", (ULONG64)p);
            break;
        }
        p      += chunk;
        remain -= chunk;
    }

    // 返回值 = dest（RCX 原值）
    cpu.writeRegister(ZYDIS_REGISTER_RAX, 8, dest);

    SIM_LOG("[memset] dest=0x%llX val=0x%02llX size=0x%llX",
            (ULONG64)dest, (ULONG64)val, (ULONG64)size);
}

void SimRtlInitUnicodeString(CPU& cpu){
    ULONG64 destAddr = cpu.readRegister(ZYDIS_REGISTER_RCX, 8);
    ULONG64 srcAddr  = cpu.readRegister(ZYDIS_REGISTER_RDX, 8);

    UNICODE_STRING us;
    memset(&us, 0, sizeof(us));

    if (srcAddr != 0) {
        // 逐 WCHAR 扫描源字符串（模拟器不执行真实实现，只能扫描）
        USHORT length = 0;
        const USHORT kMaxLen = 0xFFFE;           // MaximumLength 是 USHORT
        ULONG64 p = srcAddr;
        for (;;) {
            WCHAR ch = 0;
            if (!cpu.readVirtualMemory(p, sizeof(WCHAR), &ch)) {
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
    if (!cpu.writeVirtualMemory(destAddr, sizeof(UNICODE_STRING), &us)) {
        SIM_ERR("[SimRtlInitUnicodeString] write dest UNICODE_STRING failed @0x%llX", destAddr);
        return;
    }

    // 日志（可选）
    SIM_LOG("[SimRtlInitUnicodeString] dest=0x%llX src=0x%llX len=%u maxlen=%u",
            (ULONG64)destAddr,(ULONG64)srcAddr, us.Length, us.MaximumLength);
}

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
    memset(&cpu.globalSlots, 0, sizeof(cpu.globalSlots)); // 全部清零，包括所有寄存器、gslots
    memset(&cpu.regs, 0, sizeof(cpu.regs));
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
    cpu.used_slots_count = 0;

    cpu.sim_run();

    return TRUE;
}

BOOL GetOriginDataFromFltMgrImage(){
	CHAR Path[MAX_PATH];
	GetSystemDirectoryA(Path, MAX_PATH);
	strcat(Path, "\\drivers\\fltmgr.sys");

	peImage fltmgr (Path);

    PIMAGE_THUNK_DATA64 pImpObCreateObjectTypeThunk = fltmgr.GetImportThunk("ntoskrnl.exe", "ObCreateObjectType");

    CPU cpu (fltmgr);
    cpu.realStart = 0;      // 待获取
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
                printf("[ FLT ] addr at 0x%lld\n", fltmgr.ntHeaders->OptionalHeader.ImageBase + i - fltmgr.Buffer);
                g_verbose = 1;
                QueryProcedures(cpu, i, i-fltmgr.Buffer, fltmgr.Buffer, fltmgr.ntHeaders, pEachSection, fltmgr.ntHeaders->OptionalHeader.ImageBase, fltmgr);
                g_verbose = 0;
            }
        }
    }

    return 0;
}

BOOL GetOriginDataFromPcwImage(){
	CHAR Path[MAX_PATH];
	GetSystemDirectoryA(Path, MAX_PATH);
	strcat(Path, "\\drivers\\pcw.sys");

	peImage pcw (Path);

    PIMAGE_THUNK_DATA64 pImpObCreateObjectTypeThunk = pcw.GetImportThunk("ntoskrnl.exe", "ObCreateObjectType");

    CPU cpu (pcw);
    cpu.realStart = 0;      // 待获取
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
                printf("[ PCW ] addr at 0x%lld\n", pcw.ntHeaders->OptionalHeader.ImageBase + i - pcw.Buffer);
                g_verbose = 1;
                QueryProcedures(cpu, i, i-pcw.Buffer, pcw.Buffer, pcw.ntHeaders, pEachSection, pcw.ntHeaders->OptionalHeader.ImageBase, pcw);
                g_verbose = 0;
            }
        }
    }

    return 0;
}

BOOL GetOriginDataFromNtOsKrnlImage() {
	QUERY_SSDT_INFORMATION qsinf;
	ULONG64 ssdtNumber = SSDT_NUMBERS;
	DWORD dwReturn;
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_SSDT_DATA, (PVOID)&ssdtNumber, sizeof(ULONG64), (PVOID)&qsinf, sizeof(QUERY_SSDT_INFORMATION), &dwReturn, NULL)) {
		return FALSE;
	}

	CHAR Path[MAX_PATH];
	GetSystemDirectoryA(Path, MAX_PATH);
	strcat(Path, "\\ntoskrnl.exe");

	peImage krnl (Path);

	ULONG32 KiServiceTableRVA = qsinf.KiServiceTableAddr - qsinf.KernelBase;
	PULONG64 KiServiceTableImage = (PULONG64)(krnl.Buffer + KiServiceTableRVA);
	ULONG64 KernelImageBase = krnl.ntHeaders->OptionalHeader.ImageBase;
	for (int i = 0; i < SSDT_NUMBERS; i++) {
		ULONG OriginKiServiceTableEntryRVA = KiServiceTableImage[i] - KernelImageBase;
		ULONG64 OriginKiServiceTableEntryVA = OriginKiServiceTableEntryRVA + qsinf.KernelBase;
		OriginSSDTData[i] = OriginKiServiceTableEntryVA;
	}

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

    cpu.realStart = qsinf.KernelBase;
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
			SeDefaultObjectMethod = SeDefaultObjectMethodRVA + qsinf.KernelBase;
		}
	}

	for(int i=0;i<42;i++){
		if(procedureVAs[i][5] == 0){
			procedureVAs[i][5] = SeDefaultObjectMethod;
		}
	}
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
	
	peImage win32k (Win32kPath);
	
	INT8* pDriverEntry = (INT8*)(win32k.Buffer + win32k.ntHeaders->OptionalHeader.AddressOfEntryPoint);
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
				DWORD W32pServiceTableRVA = v3 + i - (INT8*)win32k.Buffer + 7;
				W32pServiceTable = (PULONG64)(win32k.Buffer + W32pServiceTableRVA);
				break;
			}
		}
	}
	
	if(!W32pServiceTable){
		return FALSE;
	}
	
	for(int i=0;i<SSSDT_NUMBERS;i++){
		OriginSSSDTData[i] = W32pServiceTable[i] - win32k.ntHeaders->OptionalHeader.ImageBase + qsinf.Win32kBase;
	}
	
    return TRUE;
}