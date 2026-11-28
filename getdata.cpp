#include <stdio.h>
#include <wchar.h>
#include <windows.h>

#include "defines.h"
#include "main.h"
#include "getdata.h"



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

PBYTE QueryGlobalUSInit(ULONG UnicodeStringRVA, PBYTE Buffer, PIMAGE_NT_HEADERS64 ntHeaders, \
					PIMAGE_SECTION_HEADER pSection);

BOOL QueryProcedures(PBYTE Buffer, PIMAGE_SECTION_HEADER pTargetSection, PBYTE pTarget, ULONG SizeOfFile,\
					PIMAGE_NT_HEADERS64 ntHeaders, PIMAGE_SECTION_HEADER pSection, ULONG64 KernelBase, \
					ULONG RtlInitUnicodeStringRVA){
	ULONG pTextStartFOA = pTargetSection->PointerToRawData;
	ULONG pTextStartRVA = pTargetSection->VirtualAddress;
	LONG pTextLoadOffset = pTextStartRVA - pTextStartFOA;
	
	PBYTE pFuncStart = 0;
	for(PBYTE i=(PBYTE)pTarget;i>pTarget-0x800;i--){        // 查找函数序言
		if(IsFuncPrologue(i)){
			pFuncStart = i;
			break;
		}
	}
	
	if(!pFuncStart){
		pFuncStart = pTarget - 0x800;
	}
	
	ULONG StackStartOffset = 0;
	for(PBYTE i=pTarget;i>=(PBYTE)pFuncStart;i--){
		if(*(PULONG)i == 0x24548d48){						// 查找初始化结构的栈起始偏移 lea rdx, [rsp+base]
			StackStartOffset = (ULONG)*(PUCHAR)(i+4);
            break;
		}

		if(*(PULONG)i == 0x24948d48){						// 32位偏移版本
			StackStartOffset = *(PULONG)(i+4);
			break;
		}
	}

	if (!StackStartOffset) {
		printf("No Stack variable found\n");
		return FALSE;
	}

    ULONG procedureNameFOA = 0;
    ULONG USNameStackOffset = 0;
	LPCWCHAR procedureNameWide;
	PBYTE pLoadStackUSString = 0;
	for(PBYTE i=pTarget;i>=pFuncStart;i--){
		if(*(PULONG)i == 0x244c8d48){                       // 查找lea rcx, [rsp+xx]
			USNameStackOffset = (ULONG)*(PUCHAR)(i+4);
			pLoadStackUSString = i;
			break;
		}
	
		if(*(PULONG)i == 0x248c8d48){						// 32位偏移版本
			USNameStackOffset = *(PULONG)(i+4);
			pLoadStackUSString = i;
			break;
		}

		if(*(PUSHORT)i == 0x8d48 && *(i+2) == 0x0d){        // 引用全局变量，查找lea rcx, [rip+offset]
            ULONG TargetRVA = i - Buffer + pTextLoadOffset;
            ULONG GlobalUSStructFOA = RvaToFoa(ntHeaders, pSection, *(PLONG)(i+3) + TargetRVA + 7);
            if (GlobalUSStructFOA + sizeof(UNICODE_STRING) > SizeOfFile)
                continue;
            
            PUNICODE_STRING GlobalUS = (PUNICODE_STRING)(Buffer + GlobalUSStructFOA);
            procedureNameFOA = RvaToFoa(ntHeaders, pSection, (ULONG64)GlobalUS->Buffer - ntHeaders->OptionalHeader.ImageBase);
			if (procedureNameFOA + sizeof(UNICODE_STRING) < SizeOfFile){
				if (GlobalUS->Length != 0 && GlobalUS->MaximumLength != 0){
					procedureNameWide = (LPCWCHAR)(Buffer + procedureNameFOA); // 找到了
					break;
				}
			}



			continue;
		}
	}
	
	if (pLoadStackUSString) {
		for(PBYTE pLdStr=pLoadStackUSString;pLdStr>=pFuncStart;pLdStr--){				// 查找 call RtlInitUnicodeString
			if(*pLdStr != 0xe8) continue;
			
			ULONG CurRVA = pLdStr - Buffer + pTextLoadOffset;
			if(*(PLONG)(pLdStr+1) != RtlInitUnicodeStringRVA - CurRVA - 5) continue;	// 调用的不是RtlInitUnicodeString

			BOOL bFindString = FALSE;
			for(PBYTE i=pLdStr;i>=pLdStr-0x100;i--){		// 查找对rcx写入 即传第一个参数
				if (*(PUSHORT)i != 0x8d48 || *(i+3) != 0x24) continue;

				ULONG StackReferenceOffset = 0;
				switch(*(i+2)){
					case 0x4c: {				// lea rcx, [rsp + 8]
						StackReferenceOffset = (ULONG)*(i+4);
						break;
					}
					case 0x8c: {				// lea rcx, [rsp + 32]
						StackReferenceOffset = *(PULONG)(i+4);
						break;
					}
				}
				//if (StackReferenceOffset != USNameStackOffset) continue; // 没有找到引用 说明调用点找错了 返回上一步继续查找调用点
				
				for(PBYTE j=pLdStr;j>=pLdStr-0x100;j--){		// 查找对rdx写入 即传第二个参数
					if (*(PUSHORT)j != 0x8d48 || *(j+2) != 0x15) continue;

					//procedureNameFOA = *(PLONG)(j+3) + j - Buffer + 7;
					ULONG procedureRVA = *(PLONG)(j+3) + j - Buffer + pTextLoadOffset + 7;
					procedureNameFOA = RvaToFoa(ntHeaders, pSection, procedureRVA);
					procedureNameWide = (LPCWCHAR)(Buffer + procedureNameFOA);
					bFindString = TRUE;
					break;
				}
				if (bFindString) break;
			}
			if (bFindString) break;
		}
	}
	
	ULONG64 rax = 0, rcx = 0, rbp = 0;
	ULONG64 Procedures[8];
	memset(Procedures, 0, sizeof(Procedures));
	for(PBYTE i=pFuncStart;i<pTarget-4;i++){
		if(*(PUSHORT)i == 0x8d48){				// 模拟lea rax/rcx/rbp, [rip+off]对寄存器的写入
			LONG OffsetProcedure = *(PLONG)(i+3);
			ULONG64 Procedure = OffsetProcedure+i-Buffer+pTextLoadOffset+7;
			switch (*(PUCHAR)(i+2)) {
				case 0x05: rax = Procedure; break;
				case 0x0d: rcx = Procedure; break;
				case 0x2d: rbp = Procedure; break;
			}
		}

		if(*(PUSHORT)i == 0x8948 && *(PUCHAR)(i+3) == 0x24){	// 模拟 mov [rsp+off], rax/rcx/rbp对栈上procedure的写入
			ULONG StackOffset = 0;
			ULONG StructOffset = 0;
			switch (*(PUCHAR)(i+2) & 0xC0) { // 1100 0000
				case 0x40:  // 0100 0000  - 8bit offset
					StackOffset = (ULONG)*(PUCHAR)(i+4);
					break;
				case 0x80:  // 1000 0000  - 32bit offset
					StackOffset = *(PULONG)(i+4);
					break;
			}
			if (StackOffset == 0 || StackOffset < StackStartOffset){
				continue;
			}
			StructOffset = StackOffset - (ULONG)StackStartOffset;
			ULONG64 Procedure = 0;
			if(!(StructOffset & 0x7) && StructOffset >= 0x30 && StructOffset < 0x30 + sizeof(Procedures)){
				switch (*(PUCHAR)(i+2) & 0x3F) {
					case 0x04: Procedure = rax; break;
					case 0x0c: Procedure = rcx; break;
					case 0x2c: Procedure = rbp; break;
					default: continue;
				}		
				Procedures[(StructOffset-0x30) >> 3] = Procedure;	
			}
		}
		
		if (*(PUSHORT)i == 0x8348){
			ULONG StackOffset = 0;
			ULONG StructOffset = 0;
			
			BOOL bZeroOperation = FALSE;
			switch (*(PUCHAR)(i+2)) {
				case 0x64:
					StackOffset = (ULONG)*(PUCHAR)(i+4);
					bZeroOperation = *(PUCHAR)(i+5) == 0;
					break;
				case 0xa4:
					StackOffset = *(PULONG)(i+4);
					bZeroOperation = *(PUCHAR)(i+8) == 0;
					break;
			}
			if(!bZeroOperation){
				continue;
			}
			if (StackOffset == 0 || StackOffset < StackStartOffset){
				continue;
			}
			StructOffset = StackOffset - (ULONG)StackStartOffset;
            if (StructOffset < 0x30 || StructOffset > 0x30 + sizeof(Procedures)) continue;
			if (StructOffset & 7) continue;
			Procedures[(StructOffset-0x30) >> 3] = 0;
		}
	}
	
	//printf("0x%llX 0x%llX 0x%llX 0x%llX 0x%llX 0x%llX 0x%llX 0x%llX\n", DumpProcedure, OpenProcedure, CloseProcedure, DeleteProcedure, ParseProcedure, SecurityProcedure, QueryNameProcedure, OkayToCloseProcedure);

	ULONG DataIndex = 0;
	for(int j=0;j<42;j++){
		if (!procedureNameFOA || procedureNameFOA > SizeOfFile) {
			break;
		}

		if (wcscmp(procedureNameWide, procedureNames[j].ShortName) == 0){
			for(int i=0;i<8;i++){
				if (Procedures[i] == 0) continue;
				procedureVAs[j][i] = Procedures[i] + KernelBase;
			}
			break;
		}
	}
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
	//printf("0x%016llX 0x%016llX 0x%08X 0x%08X 0x%08X 0x%016llX\n", qsinf.KiServiceTableAddr, qsinf.KernelBase, KiServiceTableRVA, KiServiceTableFOA, KiServiceTableImage, KernelImageBase);
	for (int i = 0; i < SSDT_NUMBERS; i++) {
		ULONG32 OriginKiServiceTableEntryRVA = KiServiceTableImage[i] - KernelImageBase;
		ULONG64 OriginKiServiceTableEntryVA = OriginKiServiceTableEntryRVA + qsinf.KernelBase;
		//printf("0x%08X 0x%016llX\n", OriginKiServiceTableEntryRVA, OriginKiServiceTableEntryVA);
		OriginSSDTData[i] = OriginKiServiceTableEntryVA;
	}

	PIMAGE_SECTION_HEADER pINIT, pPAGE, pRdata, pText;
	for (int i = 0; i < ntHeaders->FileHeader.NumberOfSections; i++, pSection++) {
		if(strcmp((LPCSTR)pSection->Name, "INIT") == 0){
			pINIT = pSection;
			continue;
		}
		if(strcmp((LPCSTR)pSection->Name, "PAGE") == 0){
			pPAGE = pSection;
			continue;
		}
		if(strcmp((LPCSTR)pSection->Name, ".rdata") == 0){
			pRdata = pSection;
			continue;
		}
		if(strcmp((LPCSTR)pSection->Name, ".text") == 0){
			pText = pSection;
			continue;
		}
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

    PIMAGE_SECTION_HEADER pEachSection = pSection;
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
					if ((ULONG)(i - Buffer - ObCreateObjectTypeFOA) < 0x20) continue;
                    //printf("\ncalling at 0x%X ", FoaToRva(ntHeaders, pSection, i-Buffer));
					QueryProcedures(Buffer, pEachSection, i, fileSize, ntHeaders, pSection, qsinf.KernelBase, RtlInitUnicodeStringRVA);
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