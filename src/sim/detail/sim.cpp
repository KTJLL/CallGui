#include <stdio.h>
#include <wchar.h>
#include <windows.h>

#include "sim/sim.h"
#include "core/logger.h"

int g_verbose = 0;

CPU::CPU(peImage& pe, bool defaultStack){
    //memset(this, 0, sizeof(*this));
    fullVirtualSize = pe.sizeOfImage;
    fullVirtualStart = pe.ntHeaders->OptionalHeader.ImageBase;

    n_call_hooks = 0;
    CurFuncThunkAddr = 0xE000000000000000;
    memset(call_hooks, 0, sizeof(call_hooks));

    used_slots_count = 0;
    memset(globalSlots, 0, sizeof(globalSlots));

    ntHeaders = pe.ntHeaders;
    ImageBuffer = pe.Buffer;
    this->pe = &pe;

    bDefaultStack = defaultStack;
    if (bDefaultStack){
        uint8_t *stack_mem = (uint8_t*)malloc(STACK_SIZE);
        memset(stack_mem, 0, STACK_SIZE);
        stack(KERNEL_STACK_BASE, KERNEL_STACK_BASE + STACK_SIZE, stack_mem);
    }

    MemAllocate();
}

CPU::~CPU(){
    if (bDefaultStack){
        free(host_stack);
    }
    MemFree();
}

// ==============================================================================
// 指令执行
// ==============================================================================
int CPU::execStep(const ZydisDecodedInstruction* instruction, const ZydisDecodedOperand* operands) {
    ULONG64 next_rip = rip + instruction->length;
    unsigned operand_count = instruction->operand_count;

// 获取当前栈指针值的快捷宏
#define RSP (regs.values[ZYDIS_REGISTER_RSP])

    switch (instruction->mnemonic) {
        case ZYDIS_MNEMONIC_MOV:
            if (operand_count >= 2) 
                operandDataWrite(instruction, &operands[0], \
                    operandDataRead(instruction, &operands[1]));
            break;

        case ZYDIS_MNEMONIC_LEA:
            if (operand_count >= 2 && operands[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                // LEA 只是算地址，不真正读取内存
                ULONG64 addr = calcMemAddr(instruction, &operands[1]);
                operandDataWrite(instruction, &operands[0], addr);
            }
            break;

        case ZYDIS_MNEMONIC_XOR:
        case ZYDIS_MNEMONIC_AND:
            if (operand_count >= 2) {
                ULONG64 a = operandDataRead(instruction, &operands[0]);
                ULONG64 b = operandDataRead(instruction, &operands[1]);
                ULONG64 result = (instruction->mnemonic == ZYDIS_MNEMONIC_XOR) ? (a ^ b) : (a & b);
                operandDataWrite(instruction, &operands[0], result);
            }
            break;

        case ZYDIS_MNEMONIC_PUSH:
            if (operand_count >= 1) {
                ULONG64 value = operandDataRead(instruction, &operands[0]);
                RSP -= 8;
                writeVirtualMemory(RSP, 8, &value);
            }
            break;

        case ZYDIS_MNEMONIC_POP:
            if (operand_count >= 1) {
                ULONG64 value = 0;
				readVirtualMemory(RSP, 8, &value);
                operandDataWrite(instruction, &operands[0], value);
                RSP += 8;
            }
            break;

        case ZYDIS_MNEMONIC_SUB:
        case ZYDIS_MNEMONIC_ADD:
            // 只处理 rsp, imm 的栈指针调整
            if (operand_count >= 2 && operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER && operands[0].reg.value == ZYDIS_REGISTER_RSP) {
                ULONG64 delta = operandDataRead(instruction, &operands[1]);
                RSP = (instruction->mnemonic == ZYDIS_MNEMONIC_SUB) ? (RSP - delta) : (RSP + delta);
            }
            break;
        
        /*case ZYDIS_MNEMONIC_JMP:
            if (operand_count >= 1) {
                // 如果是 IMMEDIATE（相对跳转）
                if (operands[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    ULONG64 target = 0;
                    // Zydis 会自动处理 next_rip + imm 的逻辑
                    ZydisCalcAbsoluteAddress(instruction, &operands[0], rip, &target);
                    next_rip = target;
                } else {
                    // 绝对跳转依然直接读值
                    next_rip = operandDataRead(instruction, &operands[0]);
                }
            }
            break;*/

        case ZYDIS_MNEMONIC_CALL:
            if (operand_count >= 1) {
                ULONG64 target = 0;
                CallHookFn targetHookFunction = 0;
                // 解析目标地址
                if (operands[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE){
                    ZydisCalcAbsoluteAddress(instruction, &operands[0], rip, &target);
                    targetHookFunction = find_call_hook(target);
                }
                else if (operands[0].type == ZYDIS_OPERAND_TYPE_MEMORY){
                    ULONG64 ThunkAddr = calcMemAddr(instruction, &operands[0]);
                    readVirtualMemory(ThunkAddr, 8, &target);
                    targetHookFunction = find_call_hook(target);
                    if (!targetHookFunction) {
                        Logger::info("sim", "Failed to read extern func at thunk 0x%llX", ThunkAddr);
                    }
                }
                else if (operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER){
                    target = operandDataRead(instruction, &operands[0]);
                    targetHookFunction = find_call_hook(target);
                }
                
                if (targetHookFunction) {
                    ULONG64 saved_rsp = RSP;
                    RSP -= 8;
                    writeVirtualMemory(RSP, 8, &next_rip); // 压返回地址
                    targetHookFunction(*this);                   // 执行 Hook
                    RSP = saved_rsp;                           // 模拟 ret 恢复栈
                    //Logger::info("sim", "  -> CallHook @0x%llx", (unsigned long long)target);
                }
            }
            break;

        case ZYDIS_MNEMONIC_RET:
            rip = next_rip;
            //return 1; // 结束模拟
            return 0;

        default: 
            break;
    }

    rip = next_rip;
    return 0;

    #undef RSP
}

// ==============================================================================
// 主循环
// ==============================================================================
int CPU::sim_run() {
    ZydisDecoder dec;
    ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
    
    ZydisFormatter fmt;
    ZydisFormatterInit(&fmt, ZYDIS_FORMATTER_STYLE_INTEL);

    int n = 0;
    while (1) {
        if (rip < virtualCodeBase || rip >= virtualCodeBase + codeSize) break;
        ULONG64 off = rip - virtualCodeBase;

        ZydisDecodedInstruction in;
        ZydisDecodedOperand   ops[ZYDIS_MAX_OPERAND_COUNT];
        ZydisDecoderContext   ctx;

        // 1. 解码指令
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&dec, &ctx, codeBuffer + off, (ZyanUSize)(codeSize - off), &in))) {
            Logger::error("sim", "Decode Instruction Failed @ 0x%llx", (unsigned long long)rip);
            return -1;
        }
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeOperands(&dec, &ctx, &in, ops, in.operand_count))) {
            Logger::error("sim", "Decode Operands Failed @ 0x%llx", (unsigned long long)rip);
            return -1;
        }

        // 2. 格式化汇编文本 (注意：传入 rip 保证 RIP 相对寻址显示正确)
        ULONG64 current_rip = rip;
        char asm_text[128];
        ZydisFormatterFormatInstruction(&fmt, &in, ops, in.operand_count, asm_text, sizeof(asm_text), rip, NULL);

        // 3. 执行指令
        int done = execStep(&in, ops);

        // 4. 单行日志输出
        Logger::debug("sim", "#%-4d RIP=0x%llx | %-30s", n, (unsigned long long)current_rip, asm_text);

        if (done) break;
        
        ++n;
        if (n > 2000) {
            Logger::error("sim", "Too many instructions (possible infinite loop)");
            return -1;
        }
    }
    
    return 0;
}