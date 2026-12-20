#include <windows.h>

#include <sim/sim.h>
#include <core/logger.h>

BOOL IsFuncPrologue(PBYTE p) {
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