#include <windows.h>
#include "pe.h"

peImage::peImage(PCSTR Path)
    : Buffer(NULL), dosHeader(NULL), ntHeaders(NULL),
      sections(NULL), numberOfSections(0), sizeOfImage(0),
      exportDir(NULL), importDir(NULL), exceptionDir(NULL),
      exports(NULL), imports(NULL), pdata(NULL), pdataCount(0)
{
    HANDLE hFile = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ, NULL,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;

    Load(hFile);                  /* 失败时内部已清理，Buffer 保持 NULL */
    CloseHandle(hFile);
}

peImage::~peImage()
{
    if (Buffer)
        VirtualFree(Buffer, 0, MEM_RELEASE);
    /* sections/exports/imports/pdata 都指向 Buffer 内部，无需单独释放 */
}

BOOL peImage::ReadAt(HANDLE hFile, DWORD64 off, void *buf, DWORD size)
{
    LARGE_INTEGER li; li.QuadPart = (LONGLONG)off;
    if (!SetFilePointerEx(hFile, li, NULL, FILE_BEGIN))
        return FALSE;

    DWORD done = 0, n;
    while (done < size) {
        if (!ReadFile(hFile, (PBYTE)buf + done, size - done, &n, NULL) || n == 0)
            return FALSE;
        done += n;
    }
    return TRUE;
}

BOOL peImage::Load(HANDLE hFile)
{
    IMAGE_DOS_HEADER   dos;
    IMAGE_NT_HEADERS64 nt;

    if (!ReadAt(hFile, 0, &dos, sizeof(dos)))                       return FALSE;
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0)    return FALSE;
    if (!ReadAt(hFile, dos.e_lfanew, &nt, sizeof(nt)))               return FALSE;
    if (nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)          return FALSE;

    DWORD soi = nt.OptionalHeader.SizeOfImage;
    DWORD soh = nt.OptionalHeader.SizeOfHeaders;
    if (!soi || !soh)                                               return FALSE;

    Buffer = (PBYTE)VirtualAlloc(NULL, soi, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Buffer)                                                    return FALSE;

    if (!ReadAt(hFile, 0, Buffer, soh))                             goto fail;

    dosHeader        = (PIMAGE_DOS_HEADER)Buffer;
    ntHeaders        = (PIMAGE_NT_HEADERS64)(Buffer + dos.e_lfanew);
    sections         = (PIMAGE_SECTION_HEADER)
        ((PBYTE)&ntHeaders->OptionalHeader + ntHeaders->FileHeader.SizeOfOptionalHeader);
    numberOfSections = ntHeaders->FileHeader.NumberOfSections;
    sizeOfImage      = soi;

    /* 展开节 */
    for (WORD i = 0; i < numberOfSections; i++) {
        PIMAGE_SECTION_HEADER s = &sections[i];
        DWORD va      = s->VirtualAddress;
        DWORD rawOff  = s->PointerToRawData;
        DWORD rawSize = s->SizeOfRawData;
        DWORD vsize   = s->Misc.VirtualSize;

        if (!rawSize || !rawOff)    continue;
        if (vsize && vsize < rawSize) rawSize = vsize;
        if (va >= sizeOfImage)      continue;
        if (va + rawSize > sizeOfImage) rawSize = sizeOfImage - va;

        if (rawSize && !ReadAt(hFile, rawOff, Buffer + va, rawSize))
            goto fail;
    }

    /* 数据目录定位 */
    {
        PIMAGE_DATA_DIRECTORY dirs = ntHeaders->OptionalHeader.DataDirectory;
        DWORD n = ntHeaders->OptionalHeader.NumberOfRvaAndSizes;
        if (n > IMAGE_DIRECTORY_ENTRY_EXPORT)    exportDir    = &dirs[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (n > IMAGE_DIRECTORY_ENTRY_IMPORT)    importDir    = &dirs[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (n > IMAGE_DIRECTORY_ENTRY_EXCEPTION) exceptionDir = &dirs[IMAGE_DIRECTORY_ENTRY_EXCEPTION];

        if (exportDir && exportDir->VirtualAddress)
            exports = (PIMAGE_EXPORT_DIRECTORY)PeRva(exportDir->VirtualAddress);
        if (importDir && importDir->VirtualAddress)
            imports = (PIMAGE_IMPORT_DESCRIPTOR)PeRva(importDir->VirtualAddress);
        if (exceptionDir && exceptionDir->VirtualAddress && exceptionDir->Size) {
            pdata      = (PIMAGE_RUNTIME_FUNCTION_ENTRY)PeRva(exceptionDir->VirtualAddress);
            pdataCount = exceptionDir->Size / sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY);
        }
    }
    return TRUE;

fail:
    VirtualFree(Buffer, 0, MEM_RELEASE);
    Buffer = NULL;
    return FALSE;
}

DWORD peImage::GetExportRva(PCSTR name) const
{
    if (!exports || !name) return 0;

    PIMAGE_EXPORT_DIRECTORY e = exports;
    PDWORD funcs = (PDWORD)PeRva(e->AddressOfFunctions);
    PDWORD names = (PDWORD)PeRva(e->AddressOfNames);
    PWORD  ords  = (PWORD )PeRva(e->AddressOfNameOrdinals);

    for (DWORD i = 0; i < e->NumberOfNames; i++) {
        PCSTR n = (PCSTR)PeRva(names[i]);
        if (strcmp(n, name) == 0) {
            DWORD rva = funcs[ords[i]];
            /* 落在导出目录区间内 = 转发导出字符串，不是代码 RVA */
            if (exportDir && rva >= exportDir->VirtualAddress &&
                             rva <  exportDir->VirtualAddress + exportDir->Size)
                return 0;
            return rva;
        }
    }
    return 0;
}

PIMAGE_THUNK_DATA64 peImage::GetImportThunk(PCSTR module, PCSTR funcName) const
{
    if (!imports || !module || !funcName) return NULL;

    for (PIMAGE_IMPORT_DESCRIPTOR d = imports; d->Name; d++) {
        if (_stricmp((PCSTR)PeRva(d->Name), module) != 0)
            continue;

        PIMAGE_THUNK_DATA64 int_ = d->OriginalFirstThunk
            ? (PIMAGE_THUNK_DATA64)PeRva(d->OriginalFirstThunk)
            : (PIMAGE_THUNK_DATA64)PeRva(d->FirstThunk);
        PIMAGE_THUNK_DATA64 iat  = (PIMAGE_THUNK_DATA64)PeRva(d->FirstThunk);

        for (DWORD i = 0; int_[i].u1.AddressOfData; i++) {
            if (IMAGE_SNAP_BY_ORDINAL64(int_[i].u1.Ordinal))
                continue;
            PIMAGE_IMPORT_BY_NAME ibn = (PIMAGE_IMPORT_BY_NAME)
                PeRva((DWORD)int_[i].u1.AddressOfData);
            if (strcmp((PCSTR)ibn->Name, funcName) == 0)
                return &iat[i];
        }
        return NULL;
    }
    return NULL;
}

PRUNTIME_FUNCTION peImage::FindFunction(DWORD rva) const
{
    DWORD lo = 0, hi = pdataCount;
    while (pdata && lo < hi) {
        DWORD mid = (lo + hi) / 2;
        PRUNTIME_FUNCTION rf = (PRUNTIME_FUNCTION)&pdata[mid];
        if (rva < rf->BeginAddress)      hi = mid;
        else if (rva >= rf->EndAddress)  lo = mid + 1;
        else                             return rf;
    }
    return NULL;
}