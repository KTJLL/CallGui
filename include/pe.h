#include <windows.h>

typedef struct _PE_DESCRIPTOR {
    PBYTE Buffer;                       /* 展开后的映像基址，RVA 即相对此指针的偏移 */
    PIMAGE_DOS_HEADER dosHeader;
    PIMAGE_NT_HEADERS64 ntHeaders;

    PIMAGE_SECTION_HEADER sections;     /* 节表首项 */
    WORD  numberOfSections;
    DWORD sizeOfImage;

    /* 数据目录便捷指针（指向 OptionalHeader.DataDirectory[]） */
    PIMAGE_DATA_DIRECTORY exportDir;    /* .edata */
    PIMAGE_DATA_DIRECTORY importDir;    /* .idata */
    PIMAGE_DATA_DIRECTORY exceptionDir; /* .pdata */

    /* 已定位的目录结构 */
    PIMAGE_EXPORT_DIRECTORY       exports;
    PIMAGE_IMPORT_DESCRIPTOR      imports;   /* 以全零项结尾 */
    PIMAGE_RUNTIME_FUNCTION_ENTRY pdata;     /* x64 异常处理表 */
    DWORD                         pdataCount;
} PE_DESCRIPTOR, *PPE_DESCRIPTOR;

extern PVOID LoadPeImage(HANDLE hFile);
extern BOOL PeParse(PPE_DESCRIPTOR pe, PBYTE buffer);
extern DWORD PeGetExportRva(PPE_DESCRIPTOR pe, PCSTR name);
PIMAGE_THUNK_DATA64 PeGetImportThunk(PPE_DESCRIPTOR pe,
                                     PCSTR module, PCSTR funcName);
PRUNTIME_FUNCTION PeFindFunction(PPE_DESCRIPTOR pe, DWORD rva);

