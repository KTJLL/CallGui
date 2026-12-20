#include <windows.h>
#include <ntsecapi.h>

#include <sim/sim.h>
#include <core/logger.h>
#include <getdata/getdata.h>

#include "object.h"

void SimObCreateObjectTypeEx(CPU& cpu){
    // ---------- 打印 RCX 指向的 UNICODE_STRING 及其字符串 ----------
    ULONG64 rcx = cpu.readRegister(ZYDIS_REGISTER_RCX, 8);
    SIM_LOG("[ObCreateObjectTypeEx] RCX=0x%llX Called at 0x%llX", (unsigned long long)rcx, cpu.rip);

    if (rcx) {
        UNICODE_STRING us = {0};
        if (cpu.readVirtualMemory(rcx, sizeof(us), &us)) {
            SIM_INF("  UNICODE_STRING { Length=0x%X, MaximumLength=0x%X, Buffer=0x%llX }",
                us.Length, us.MaximumLength, (unsigned long long)us.Buffer);

            if (us.Buffer && us.Length > 0) {
                // 限长防止读到非字符串区域后被 %ls 拉爆
                UINT maxBytes = us.Length;
                if (maxBytes > 256 * sizeof(WCHAR)) maxBytes = 256 * sizeof(WCHAR);
                WCHAR wbuf[257] = {0};
                if (cpu.readVirtualMemory((ULONG64)us.Buffer, maxBytes, wbuf)) {
                    wbuf[maxBytes / sizeof(WCHAR)] = L'\0';
                    // MSVC 下 printf 的 %ls 即宽字符串（等价 C99 的 %ls）
                    SIM_LOG("  TypeName = \"%ls\"", wbuf);
                } else {
                    SIM_INF("  [ERR] read UNICODE_STRING.Buffer @0x%llX failed",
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
                                    procedureVAs[i][j] = procedures[j] - cpu.fullVirtualStart + cpu.realStart;
                                }
                            } else {
                                SIM_ERR("  Cannot access memory at 0x%llX calling at 0x%llX", rdx+0x30+j*8, cpu.rip);
                            }
                        }
                        bEscape = TRUE;
                        break;
                    }
                }
                if (!bEscape){
                    SIM_ERR("  Cannot match name at 0x%llX calling at 0x%llX", (ULONG64)us.Buffer, cpu.rip);
                    //hexdump(wbuf, sizeof(wbuf));
                }
            } else {
                SIM_LOG("  TypeName = <NULL or empty>");
            }
        } else {
            SIM_ERR("  read UNICODE_STRING @0x%llX failed",
                (unsigned long long)rcx);
        }
    }

    ULONG64 rdx = cpu.readRegister(ZYDIS_REGISTER_RDX, 8);
    SIM_INF("[ObCreateObjectTypeEx] RDX=0x%llX", (unsigned long long)rdx);

    // ---------- dump [RDX+0x30] 起连续 8 个 ULONG64 ----------
    SIM_INF("  Dump [RDX+0x30 .. RDX+0x70], 8 x ULONG64:\n");
    for (int k = 0; k < 8; ++k) {
        ULONG64 addr = rdx + 0x30 + (ULONG64)k * 8;
        ULONG64 v    = 0;
        if (cpu.readVirtualMemory(addr, sizeof(v), &v))
            SIM_INF("    [RDX+0x%02X] = 0x%016llX", 0x30 + k * 8, (unsigned long long)v);
        else
            SIM_INF("    [RDX+0x%02X] = <read failed>", 0x30 + k * 8);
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

    SIM_INF("[memset] dest=0x%llX val=0x%02llX size=0x%llX",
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
    SIM_INF("[SimRtlInitUnicodeString] dest=0x%llX src=0x%llX len=%u maxlen=%u",
            (ULONG64)destAddr,(ULONG64)srcAddr, us.Length, us.MaximumLength);
}