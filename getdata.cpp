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

int QueryProcedures(PBYTE Buffer, PIMAGE_SECTION_HEADER pTargetSection, PBYTE pTarget, ULONG SizeOfFile,\
					PIMAGE_NT_HEADERS64 ntHeaders, PIMAGE_SECTION_HEADER pSection, ULONG64 KernelBase, ULONG RtlInitUnicodeStringRVA){
	ULONG pTextStartFOA = pTargetSection->PointerToRawData;
	ULONG pTextStartRVA = pTargetSection->VirtualAddress;
	LONG pTextLoadOffset = pTextStartRVA - pTextStartFOA;
	
	PBYTE pFuncStart = 0;
	for(PBYTE i=(PBYTE)pTarget;i>pTarget-0x800;i--){        // 查找函数序言
		if(*(PULONG)i == 0x8148f3ff && *(PUCHAR)(i+4) == 0xec){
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
		return 1;
	}

    ULONG procedureNameFOA = 0;
    ULONG USNameStackOffset = 0;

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
            procedureNameFOA = (ULONG64)GlobalUS->Buffer - ntHeaders->OptionalHeader.ImageBase - pTextLoadOffset;
			if (procedureNameFOA + sizeof(UNICODE_STRING) > SizeOfFile){
				procedureNameFOA = 0;
				continue;
			}
            break;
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
					bFindString = TRUE;
					break;
				}
				if (bFindString) break;
			}
			if (bFindString) break;
		}
	}

	/*CHAR procedureName[24];
	if (!procedureNameFOA || procedureNameFOA > SizeOfFile) {
		printf("Unknown: ");
	} else {
		LPCWCHAR procedureNameWide = (LPCWCHAR)(Buffer + procedureNameFOA);

		size_t cap = 24 - 1;                 // 留给 '\0' 的最后一个字节
		size_t n = 0;
		while (n < cap && n < SizeOfFile-procedureNameFOA) {
			wchar_t wc = procedureNameWide[n];

			// ★关键：即便 src 里没有 '\0'，也会被 n < srcChars 截断
			if (wc == L'\0') break;

			if (wc >= 0x20 && wc <= 0x7E)
				procedureName[n] = (char)wc;                // 可打印 ASCII 原样保留
			else
				procedureName[n] = '?';                     // 其它字符统一替换

			n++;
		}
		procedureName[n] = '\0'; 
		printf("%s: ", procedureName);
	}*/
	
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
			continue;
		}

		LPCWCHAR procedureNameWide = (LPCWCHAR)(Buffer + procedureNameFOA);
		if (wcscmp(procedureNameWide, procedureNames[j].ShortName) == 0){
			for(int i=0;i<8;i++){
				procedureVAs[j][i] = Procedures[i] + KernelBase;
			}
			break;
		}
	}
    return 0;
}

static int is_pad(UINT8 b) { return b == 0x00 || b == 0x90; }
static int verify_struct_name(const UINT8 *i, size_t L,
                              const UINT8 *pStart, const UINT8 *pEnd)
{
    size_t S = ((L + 15) / 16) * 16;

    if (L == S) return 1;                       /* 无填充，不验证 */
    if (i + S > pEnd) return 0;                 /* 越界 */

    for (size_t k = L; k < S; ++k)              /* 尾部必须全为 00 或 90 */
        if (!is_pad(i[k])) return 0;

    return 1;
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
	strcat(NtOsKrnlPath, "\\..\\system32\\ntoskrnl.exe");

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
		return 1;
	}
	
	PIMAGE_EXPORT_DIRECTORY ExportDir = (PIMAGE_EXPORT_DIRECTORY)(Buffer+exportDirFOA);
	
	DWORD* AddrFunctions = (DWORD*)(Buffer + RvaToFoa(ntHeaders, pSection, ExportDir->AddressOfFunctions));
	DWORD* AddrNames = (DWORD*)(Buffer + RvaToFoa(ntHeaders, pSection, ExportDir->AddressOfNames));
	WORD* AddrOrdinals = (WORD*)(Buffer + RvaToFoa(ntHeaders, pSection, ExportDir->AddressOfNameOrdinals));
	
	ULONG ObCreateObjectTypeFOA = 0;
	ULONG RtlInitUnicodeStringRVA = 0;
	for(int i=0;i<ExportDir->NumberOfNames;i++){
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "ObCreateObjectType") == 0){
			ObCreateObjectTypeFOA = RvaToFoa(ntHeaders, pSection, AddrFunctions[AddrOrdinals[i]]);
			continue;
		}
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "RtlInitUnicodeString") == 0){
			RtlInitUnicodeStringRVA = AddrFunctions[AddrOrdinals[i]];
			continue;
		}
	}
	if(!ObCreateObjectTypeFOA || !RtlInitUnicodeStringRVA){
		return 1;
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

        PBYTE sectionStart = Buffer + pEachSection->PointerToRawData;
        PBYTE sectionEnd = sectionStart + pEachSection->SizeOfRawData;

        //uNameRVA = sectionStart - Buffer - pEachSection->PointerToRawData + pEachSection->VirtualAddress;
        LONG Pattern = ObCreateObjectTypeExRVA - pEachSection->VirtualAddress - 5;

        for (PBYTE i=sectionStart;i<sectionEnd-4;i++){
            if (*(PLONG)(i+1) == Pattern){
                if (*i == 0xe8){
                    //printf("\ncalling at 0x%X ", FoaToRva(ntHeaders, pSection, i-Buffer));
					QueryProcedures(Buffer, pEachSection, i, fileSize, ntHeaders, pSection, qsinf.KernelBase, RtlInitUnicodeStringRVA);
                }
            }

            Pattern--;
        }
    }
	
	ULONG SeDefaultObjectMethodRVA = 0;
	PBYTE SetDefault = 0;
	PBYTE pObCreateObjectTypeEx = Buffer + RvaToFoa(ntHeaders, pSection, ObCreateObjectTypeExRVA);
	for(PBYTE i=pObCreateObjectTypeEx;i<pObCreateObjectTypeEx+0x1000;i++){
		if(*(PULONG)i == 0x98838948 && *(PUSHORT)(i+4) == 0x0 && *(PUCHAR)(i+6) == 0x0){
			SetDefault = i;
		}
	}
	
	for(PBYTE i=SetDefault;i>(SetDefault-0x40);i--){
		if(*(PUSHORT)i == 0x8d48 && *(PUCHAR)(i+2) == 0x05){
			SeDefaultObjectMethodRVA = (ULONG)(*(PLONG)(i+3)+FoaToRva(ntHeaders, pSection, i-Buffer)+7);
			printf("0x%X\n", SeDefaultObjectMethodRVA);
		}
	}
	/*
	//PBYTE pStart = Buffer + pINIT->PointerToRawData;
	//PBYTE pEnd = pStart + pINIT->SizeOfRawData;
    PBYTE pStart = Buffer;
    PBYTE pEnd = pStart + fileSize;
	LONG uNameRVA = 0;

    for (int i=0;i<42;i++){
        procedureNames[i].Length = (wcslen(procedureNames[i].ShortName) + 1) * sizeof(WCHAR);
    }

    // 直接扫所有内存太慢了，使用位图加速
    PBYTE pBitmap = (PBYTE)malloc(8192);
    memset(pBitmap, 0, 8192);
    for (int i=0;i<42;i++){
        UINT8* d = (UINT8*)procedureNames[i].ShortName;
        UINT16 Pattern = (UINT16)(d[0] | (d[2] << 8)); // 取前2个字节
        BM_SET(pBitmap, Pattern);
    }

    pEachSection = pSection;
	for (int s = 0; s < ntHeaders->FileHeader.NumberOfSections; s++, pEachSection++) {
		if (pEachSection->SizeOfRawData == 0) continue;

        PBYTE sectionStart = Buffer + pEachSection->PointerToRawData;
        PBYTE sectionEnd = sectionStart + pEachSection->SizeOfRawData;

        uNameRVA = sectionStart - Buffer - pEachSection->PointerToRawData + pEachSection->VirtualAddress;
        for (PBYTE i = sectionStart; i < sectionEnd - 0x20; i += 0x1, uNameRVA ++) {
            if (*(i+1) != 0x00) continue;
            if (*(i+3) != 0x00) continue;
            PULONG Target = (PULONG)i;
            
            UINT16 key = (unsigned)i[0] | (unsigned)(i[2] << 8);
            if (!BM_TEST(pBitmap, key)) continue;

            //uNameRVA = i-Buffer-pINIT->PointerToRawData+pINIT->VirtualAddress;

            for (int j=0;j<42;j++){
                if (!verify_struct_name(i, procedureNames[j].Length, pStart, pEnd)) continue;

                if (memcmp(Target, procedureNames[j].ShortName, procedureNames[j].Length) == 0){
                    int result = QueryProcedures(uNameRVA, Buffer, pEachSection, pSection, ntHeaders, ObCreateObjectTypeExRVA, i, j, qsinf.KernelBase);
                    if (result == 1) printf("误报 0x%X\n", uNameRVA);        
                }
            }
        }
	}*/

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
	strcat(Win32kPath, "\\..\\SysNative\\win32k.sys");
	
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
	
	/*DWORD importDirRVA = ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
	if(importDirRVA == 0){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	PIMAGE_IMPORT_DESCRIPTOR importDir = (PIMAGE_IMPORT_DESCRIPTOR)(Buffer + RvaToFoa(ntHeaders, pSection, importDirRVA));  // 获取 _imp_KeAddSystemServiceTable 的 RVA
	DWORD64 _imp_KeAddSystemServiceTableRVA = 0;
	for(int i=0;importDir[i].Name;i++){
		LPCSTR importDllName = (LPCSTR)(Buffer + RvaToFoa(ntHeaders, pSection, importDir[i].Name));
		if(strcmp(importDllName, "ntoskrnl.exe") == 0){
			PIMAGE_THUNK_DATA64 pIAT = (PIMAGE_THUNK_DATA64)(Buffer + RvaToFoa(ntHeaders, pSection, importDir->FirstThunk));
			for(int j=0;pIAT[j].u1.AddressOfData;j++){
				if ((pIAT[j].u1.AddressOfData && 0x1000000000000000) == 1) continue;
				PIMAGE_IMPORT_BY_NAME pIibn = (PIMAGE_IMPORT_BY_NAME)(Buffer + RvaToFoa(ntHeaders, pSection, pIAT[j].u1.AddressOfData));
				if (strcmp((LPCSTR)&pIibn->Name[0], "KeAddSystemServiceTable") == 0){
					DWORD64 _imp_KeAddSystemServiceTableFOA = (PBYTE)&pIAT[j] - Buffer;
					_imp_KeAddSystemServiceTableRVA = FoaToRva(ntHeaders, pSection, _imp_KeAddSystemServiceTableFOA);
					break;
				}
			}
			break;
		}
	}*/
	
	//ULONG64 _imp_KeAddSystemServiceTableVA = _imp_KeAddSystemServiceTableRVA + qsinf.Win32kBase;
	//DWORD PatternDWORD9 = 0xffffffff && (_imp_KeAddSystemServiceTableRVA + qsinf->Win32kBase);
	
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
				//printf("0x%X 0x%X 0x%X\n", v3, W32pServiceTableRVA, W32pServiceTable);
				//CHAR buffer[260];
				//sprintf(buffer, "0x%016llX 0x%016llX 0x%016llX", PatternDWORD13, v13, _imp_KeAddSystemServiceTableRVA);
				//MessageBox(NULL, buffer, "", MB_OK);
				break;
			}
		}
	}
	
	if(!W32pServiceTable){
		return FALSE;
	}
	
	for(int i=0;i<SSSDT_NUMBERS;i++){
		OriginSSSDTData[i] = W32pServiceTable[i] - ntHeaders->OptionalHeader.ImageBase + qsinf.Win32kBase;
	}
	
	VirtualFree(Buffer, 0, MEM_RELEASE);
    return 0;
}