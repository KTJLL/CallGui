#include <windows.h>
#include <stdlib.h>

#include "pe.h"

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