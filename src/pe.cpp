#include <windows.h>
#include <stdlib.h>

#include "pe.h"

/* RVA → 指针 */
static inline PVOID rvaPtr(PPE_DESCRIPTOR pe, DWORD rva)
{
    return (PVOID)(pe->Buffer + rva);
}

/* 填充描述符；Buffer 必须是已按 SizeOfImage 展开的映像 */
BOOL PeParse(PPE_DESCRIPTOR pe, PBYTE buffer)
{
    memset(pe, 0, sizeof(*pe));
    pe->Buffer = buffer;

    pe->dosHeader = (PIMAGE_DOS_HEADER)buffer;
    if (pe->dosHeader->e_magic != IMAGE_DOS_SIGNATURE)
        return FALSE;

    pe->ntHeaders = (PIMAGE_NT_HEADERS64)(buffer + pe->dosHeader->e_lfanew);
    if (pe->ntHeaders->Signature != IMAGE_NT_SIGNATURE)
        return FALSE;

    pe->numberOfSections = pe->ntHeaders->FileHeader.NumberOfSections;
    pe->sizeOfImage      = pe->ntHeaders->OptionalHeader.SizeOfImage;
    /* 64 位头下不能直接用 IMAGE_FIRST_SECTION(nt)（它是 32 位版），手工算 */
    pe->sections = (PIMAGE_SECTION_HEADER)
        ((PBYTE)&pe->ntHeaders->OptionalHeader +
         pe->ntHeaders->FileHeader.SizeOfOptionalHeader);

    PIMAGE_DATA_DIRECTORY dirs = pe->ntHeaders->OptionalHeader.DataDirectory;
    DWORD n = pe->ntHeaders->OptionalHeader.NumberOfRvaAndSizes;
    if (n > IMAGE_DIRECTORY_ENTRY_EXPORT)    pe->exportDir    = &dirs[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (n > IMAGE_DIRECTORY_ENTRY_IMPORT)    pe->importDir    = &dirs[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (n > IMAGE_DIRECTORY_ENTRY_EXCEPTION) pe->exceptionDir = &dirs[IMAGE_DIRECTORY_ENTRY_EXCEPTION];

    if (pe->exportDir && pe->exportDir->VirtualAddress)
        pe->exports = (PIMAGE_EXPORT_DIRECTORY)rvaPtr(pe, pe->exportDir->VirtualAddress);

    if (pe->importDir && pe->importDir->VirtualAddress)
        pe->imports = (PIMAGE_IMPORT_DESCRIPTOR)rvaPtr(pe, pe->importDir->VirtualAddress);

    if (pe->exceptionDir && pe->exceptionDir->VirtualAddress && pe->exceptionDir->Size) {
        pe->pdata      = (PIMAGE_RUNTIME_FUNCTION_ENTRY)rvaPtr(pe, pe->exceptionDir->VirtualAddress);
        pe->pdataCount = pe->exceptionDir->Size / sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY);
    }
    return TRUE;
}

/* 找到返回函数 RVA；未找到、转发导出、或该节区越界返回 0 */
DWORD PeGetExportRva(PPE_DESCRIPTOR pe, PCSTR name)
{
    if (!pe->exports) return 0;

    PIMAGE_EXPORT_DIRECTORY e = pe->exports;
    PDWORD funcs = (PDWORD)rvaPtr(pe, e->AddressOfFunctions);
    PDWORD names = (PDWORD)rvaPtr(pe, e->AddressOfNames);
    PWORD  ords  = (PWORD )rvaPtr(pe, e->AddressOfNameOrdinals);

    for (DWORD i = 0; i < e->NumberOfNames; i++) {
        PCSTR n = (PCSTR)rvaPtr(pe, names[i]);
        if (strcmp(n, name) == 0) {
            DWORD rva = funcs[ords[i]];
            /* 落在导出目录区间内的是转发导出（字符串 "DLL.Func"），不是代码 RVA */
            if (rva >= pe->exportDir->VirtualAddress &&
                rva <  pe->exportDir->VirtualAddress + pe->exportDir->Size)
                return 0;
            return rva;
        }
    }
    return 0;
}

/* 返回指向该函数 IAT 槽（IMAGE_THUNK_DATA64）的指针；未找到返回 NULL。
   *stub 就是运行时会被系统填成函数地址的那个 8 字节桩。 */
PIMAGE_THUNK_DATA64 PeGetImportThunk(PPE_DESCRIPTOR pe,
                                     PCSTR module, PCSTR funcName)
{
    if (!pe->imports || !module || !funcName) return NULL;

    for (PIMAGE_IMPORT_DESCRIPTOR d = pe->imports; d->Name; d++) {
        if (_stricmp((PCSTR)rvaPtr(pe, d->Name), module) != 0)
            continue;

        /* INT（OriginalFirstThunk）存名字；没有则退化为 FirstThunk */
        PIMAGE_THUNK_DATA64 int_ = d->OriginalFirstThunk
            ? (PIMAGE_THUNK_DATA64)rvaPtr(pe, d->OriginalFirstThunk)
            : (PIMAGE_THUNK_DATA64)rvaPtr(pe, d->FirstThunk);
        PIMAGE_THUNK_DATA64 iat  = (PIMAGE_THUNK_DATA64)rvaPtr(pe, d->FirstThunk);

        for (DWORD i = 0; int_[i].u1.AddressOfData; i++) {
            if (IMAGE_SNAP_BY_ORDINAL64(int_[i].u1.Ordinal))
                continue;   /* 按序号导入，跳过 */
            PIMAGE_IMPORT_BY_NAME ibn = (PIMAGE_IMPORT_BY_NAME)
                rvaPtr(pe, (DWORD)int_[i].u1.AddressOfData);
            if (strcmp((PCSTR)ibn->Name, funcName) == 0)
                return &iat[i];                 /* ← IAT 桩 */
        }
        return NULL;                            /* 模块命中但函数没找到 */
    }
    return NULL;
}

/* .pdata 按 BeginAddress 升序，二分查找包含 rva 的函数条目 */
PRUNTIME_FUNCTION PeFindFunction(PPE_DESCRIPTOR pe, DWORD rva)
{
    DWORD lo = 0, hi = pe->pdataCount;
    while (pe->pdata && lo < hi) {
        DWORD mid = (lo + hi) / 2;
        PRUNTIME_FUNCTION rf = (PRUNTIME_FUNCTION)&pe->pdata[mid];
        if (rva < rf->BeginAddress)      hi = mid;
        else if (rva >= rf->EndAddress)  lo = mid + 1;
        else                             return rf;
    }
    return NULL;
}

/* 从文件指定偏移读取 size 字节 */
static BOOL ReadAt(HANDLE hFile, DWORD64 off, void *buffer, DWORD size)
{
    LARGE_INTEGER li; li.QuadPart = off;
    if (!SetFilePointerEx(hFile, li, NULL, FILE_BEGIN)) return FALSE;

    DWORD done = 0, n;
    while (done < size) {
        if (!ReadFile(hFile, (BYTE *)buffer + done, size - done, &n, NULL) || n == 0)
            return FALSE;
        done += n;
    }
    return TRUE;
}

/* 展开 PE，成功返回映像基址（须 VirtualFree 释放），失败返回 NULL */
PVOID LoadPeImage(HANDLE hFile)
{
    IMAGE_DOS_HEADER dosHeader;
    if (!ReadAt(hFile, 0, &dosHeader, sizeof(dosHeader)) || dosHeader.e_magic != IMAGE_DOS_SIGNATURE)
        return NULL;

    IMAGE_NT_HEADERS64 ntHeaders;
    if (!ReadAt(hFile, dosHeader.e_lfanew, &ntHeaders, sizeof(ntHeaders)) ||
        ntHeaders.Signature != IMAGE_NT_SIGNATURE ||
        ntHeaders.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
        return NULL;

    DWORD sizeOfImage   = ntHeaders.OptionalHeader.SizeOfImage;
    DWORD sizeOfHeaders = ntHeaders.OptionalHeader.SizeOfHeaders;
    WORD  numSections   = ntHeaders.FileHeader.NumberOfSections;

    /* 读节表：位置 = e_lfanew + 4 + FileHeader + SizeOfOptionalHeader */
    DWORD64 secOff = dosHeader.e_lfanew + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER)
                     + ntHeaders.FileHeader.SizeOfOptionalHeader;
    DWORD secBytes = numSections * sizeof(IMAGE_SECTION_HEADER);
    IMAGE_SECTION_HEADER *secs = (IMAGE_SECTION_HEADER *)malloc(secBytes);
    if (!secs) return NULL;
    if (!ReadAt(hFile, secOff, secs, secBytes)) { free(secs); return NULL; }

    /* 按内存布局申请整块映像 */
    PVOID base = VirtualAlloc(NULL, sizeOfImage, MEM_COMMIT | MEM_RESERVE,
                              PAGE_READWRITE);
    if (!base) { free(secs); return NULL; }

    /* 1) 复制 PE 头 */
    if (!ReadAt(hFile, 0, base, sizeOfHeaders))
        goto fail;

    /* 2) 逐节展开 */
    for (WORD i = 0; i < numSections; i++) {
        DWORD va      = secs[i].VirtualAddress;
        DWORD rawOff  = secs[i].PointerToRawData;
        DWORD rawSize = secs[i].SizeOfRawData;
        DWORD vsize   = secs[i].Misc.VirtualSize;

        if (rawSize == 0 || rawOff == 0) continue;      /* .bss 之类 */
        if (vsize && vsize < rawSize) rawSize = vsize;  /* 只拷有效部分 */
        if (va >= sizeOfImage) continue;
        if (va + rawSize > sizeOfImage) rawSize = sizeOfImage - va;

        if (rawSize && !ReadAt(hFile, rawOff, (BYTE *)base + va, rawSize))
            goto fail;
        /* VirtualSize > SizeOfRawData 的尾部已由 VirtualAlloc 清零 */
    }

    free(secs);
    return base;

fail:
    VirtualFree(base, 0, MEM_RELEASE);
    free(secs);
    return NULL;
}