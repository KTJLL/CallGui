#ifndef _PE_H_
#define _PE_H_

#include <windows.h>
#include <string.h>

class peImage {
public:
    PBYTE Buffer;                       /* 展开后的映像基址 */
    PIMAGE_DOS_HEADER dosHeader;
    PIMAGE_NT_HEADERS64 ntHeaders;

    PIMAGE_SECTION_HEADER sections;     /* 指向 Buffer 内部，随 Buffer 释放 */
    WORD  numberOfSections;
    DWORD sizeOfImage;

    PIMAGE_DATA_DIRECTORY exportDir;
    PIMAGE_DATA_DIRECTORY importDir;
    PIMAGE_DATA_DIRECTORY exceptionDir;

    PIMAGE_EXPORT_DIRECTORY       exports;
    PIMAGE_IMPORT_DESCRIPTOR      imports;
    PIMAGE_RUNTIME_FUNCTION_ENTRY pdata;
    DWORD                         pdataCount;

    peImage(const peImage &) = delete;              // 拷贝构造
    peImage &operator=(const peImage &) = delete;   // 拷贝赋值

    peImage(PCSTR Path);
    ~peImage();

    bool IsValid() const { return Buffer != NULL; }

    DWORD GetExportRva(PCSTR name) const;
    PIMAGE_THUNK_DATA64 GetImportThunk(PCSTR module, PCSTR funcName) const;
    PRUNTIME_FUNCTION FindFunction(DWORD rva) const;

private:
    PBYTE PeRva(DWORD rva) const { return Buffer + rva; }
    static BOOL ReadAt(HANDLE hFile, DWORD64 off, void *buf, DWORD size);
    BOOL Load(HANDLE hFile);
};

#endif