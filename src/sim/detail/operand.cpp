#include <windows.h>

#include "core/logger.h"
#include "sim/sim.h"

// 计算内存操作数地址 (直接调用 Zydis 原生 API)
ULONG64 CPU::calcMemAddr(const ZydisDecodedInstruction* instruction, const ZydisDecodedOperand* operands) {
    ULONG64 addr = 0;
    // 传入当前 RIP 和 寄存器上下文，Zydis 自动处理 RIP 相对寻址和 Base+Index*Scale+Disp
    ZyanStatus status = ZydisCalcAbsoluteAddressEx(instruction, operands, rip, &regs, &addr);
    if (ZYAN_SUCCESS(status)) {
        return addr;
    }
    return 0;
}

ULONG64 CPU::operandDataRead(const ZydisDecodedInstruction* instruction, \
                                const ZydisDecodedOperand* operand) {
    if (operand->visibility != ZYDIS_OPERAND_VISIBILITY_EXPLICIT) return 0;
    unsigned size = operand->size / 8;
    if (size > 8) return 0;

    switch (operand->type) {
        case ZYDIS_OPERAND_TYPE_REGISTER:
            return readRegister(operand->reg.value, size);
            
        case ZYDIS_OPERAND_TYPE_IMMEDIATE:
            return (ULONG64)operand->imm.value.s;
            
        case ZYDIS_OPERAND_TYPE_MEMORY: {
            ULONG64 Value = 0;
			readVirtualMemory(calcMemAddr(instruction, operand), size, &Value);
			return Value;
        }
            
        default:
            return 0;
    }
}

void CPU::operandDataWrite(const ZydisDecodedInstruction* instruction, \
                            const ZydisDecodedOperand* operand, ULONG64 value) {
    if (operand->visibility != ZYDIS_OPERAND_VISIBILITY_EXPLICIT) return;
    unsigned size = operand->size / 8;
    if (size > 8) return;

    switch (operand->type) {
        case ZYDIS_OPERAND_TYPE_REGISTER:
            writeRegister(operand->reg.value, size, value);
            break;
            
        case ZYDIS_OPERAND_TYPE_MEMORY:
            writeVirtualMemory(calcMemAddr(instruction, operand), size, &value);
            break;
            
        default:
            break;
    }
}