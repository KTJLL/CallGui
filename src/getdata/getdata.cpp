#include <stdio.h>
#include <wchar.h>
#include <windows.h>

#include "defines.h"
#include "main.h"
#include "getdata.h"

#include <sim/sim.h>
#include <core/logger.h>

#include "detail/details.h"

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

BOOL GetOriginData() {
    CHAR Path[MAX_PATH];
	GetSystemDirectoryA(Path, MAX_PATH);
	strncat(Path, "\\ntoskrnl.exe", MAX_PATH-strlen(Path)-1);

	peImage krnl (Path);
    return GetSSDTData(krnl) && GetObjectData(krnl) && GetSSSDTData();
}

