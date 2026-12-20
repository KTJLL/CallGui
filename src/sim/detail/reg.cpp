#include <windows.h>

#include "core/logger.h"
#include "sim/sim.h"

// 读取寄存器值 (处理 EAX -> RAX 等宽泛化)
ULONG64 CPU::readRegister(ZydisRegister reg, unsigned bytesCount) {
    // 统一获取父级 64 位寄存器 (如 EAX 会获取 RAX)
    ZydisRegister parent = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, reg);
    if (parent == ZYDIS_REGISTER_NONE || parent > ZYDIS_REGISTER_R15) return 0;
    
    ULONG64 value = regs.values[parent];
    
    // 如果是读 AL/AX/EAX，截断高位
    if (bytesCount < 8) {
        value &= (1ULL << (bytesCount * 8)) - 1;
    }
    return value;
}

// 写入寄存器值 (严格遵循 x86-64 零扩展规则)
void CPU::writeRegister(ZydisRegister reg, unsigned size_bytes, ULONG64 val) {
    ZydisRegister parent = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, reg);
    if (parent == ZYDIS_REGISTER_NONE || parent > ZYDIS_REGISTER_R15) return;
    
    if (size_bytes == 4) {
        // 32 位写：高位自动清零 (x86 硬性规则)
        regs.values[parent] = val & 0xFFFFFFFFULL;
    } else if (size_bytes == 8) {
        // 64 位写：完整覆盖
        regs.values[parent] = val;
    } else {
        // 8/16 位写：掩码覆写低位
        ULONG64 mask = (1ULL << (size_bytes * 8)) - 1;
        regs.values[parent] = (regs.values[parent] & ~mask) | (val & mask);
    }
}