#include <stdio.h>
#include <wchar.h>
#include <windows.h>

#include "sim.h"

static inline int WithinCode(CPU* cpu, ULONG64 addr, ULONG64 size){
    return addr >= cpu->virtualCodeBase && addr + size < cpu->virtualCodeBase + cpu->codeSize;
}

static inline int WithinStack(CPU* cpu, ULONG64 addr, ULONG64 size){
    return addr >= cpu->stack_low && addr + size <= cpu->stack_high;
}

static BOOL readVirtualHost(CPU* cpu, ULONG64 addr, UINT size, PVOID Buffer){
	PIMAGE_NT_HEADERS64 ntHeader = cpu->ntHeaders;
    ULONG64 ImageBase = ntHeader->OptionalHeader.ImageBase;
    if (addr < ImageBase|| addr > ImageBase + ntHeader->OptionalHeader.SizeOfImage) return FALSE;
    memcpy(Buffer, cpu->ImageBuffer+addr-ImageBase, size);
	return TRUE;
}

// 查找地址对应的槽
GlobalSlot* FindSlot(CPU *cpu, ULONG64 Addr) {
    int l = 0, r = cpu->used_slots_count - 1;
    while (l <= r) {
        int m = l + (r - l) / 2;
        if (cpu->globalSlots[m].addr == Addr) return &cpu->globalSlots[m];
        if (cpu->globalSlots[m].addr < Addr) l = m + 1;
        else r = m - 1;
    }
    return NULL;
}

// 根据地址分配槽
GlobalSlot* InsertSlot(CPU *cpu, ULONG64 Addr){
	int usedCount = cpu->used_slots_count;
	GlobalSlot* slots = cpu->globalSlots;
	if (usedCount >= MAX_GLOBAL_SLOTS){
		SIM_ERR("[SIM] Error to allocate new slot at addr 0x%llX", Addr);
		return NULL;
	}

    // 二分找第一个 Addr >= addr 的位置
    int l = 0, r = usedCount;
    while (l < r) {
        int m = l + (r - l) / 2;
        if (slots[m].addr < Addr) l = m + 1;
        else r = m;
    }

    // 重复
    if (l < usedCount && slots[l].addr == Addr) return &slots[l];

    // 把 [l, n) 后移一位，空出 a[l]
    memmove(&slots[l + 1], &slots[l], (usedCount - l) * sizeof(GlobalSlot));
    slots[l].addr = Addr;
    cpu->used_slots_count ++;
    return &slots[l];
}

BOOL readVirtualMemory(CPU* cpu, ULONG64 addr, UINT size, PVOID Buffer) {
    if (size == 0) return FALSE;

	// 栈区
    if (WithinStack(cpu, addr, size)){	// 全包含才能读
        memcpy(Buffer, cpu->host_stack + (addr - cpu->stack_low), size);
        return TRUE;
    }

	// 脏数据检测
	PULONG64 CurBufferPtr = (PULONG64)Buffer;	            // 这个是宿主机内存
	ULONG64 CurBlockStart = addr;				            // Block上下界的差小于8，对应Region中的实际要求数据
	while (CurBlockStart < addr + size){
		ULONG64 CurRegionStart = CurBlockStart & ~(SLOT_SIZE - 1ULL);	    // Region是8字节对齐的，对应内存的实际管理方式
		ULONG64 NextBlockStart = (CurBlockStart + SLOT_SIZE) & ~(SLOT_SIZE - 1ULL);
		if (NextBlockStart > addr + size) NextBlockStart = addr + size;

		UINT8 BlockStartOffset = CurBlockStart - CurRegionStart;
		ULONG64 CurBlockSize = NextBlockStart - CurBlockStart;
		GlobalSlot *slot = FindSlot(cpu, CurRegionStart);
		if (slot){		// 命中脏数据块
			memcpy(CurBufferPtr, &slot->data[BlockStartOffset], CurBlockSize);
		} else {		// 未命中脏数据块
			if (!readVirtualHost(cpu, CurBlockStart, CurBlockSize, CurBufferPtr)){
				if (WithinCode(cpu, CurBlockStart, CurBlockSize)){	// 代码区
					memcpy(CurBufferPtr, cpu->codeBuffer + (CurBlockStart - cpu->virtualCodeBase), \
						CurBlockSize);
				} else {
					memset(CurBufferPtr, 0, CurBlockSize);
                    return FALSE;
				}
			}
		}

		CurBufferPtr = (PULONG64)((ULONG64)CurBufferPtr + CurBlockSize);
		CurBlockStart = NextBlockStart;
	}

	return TRUE;
}

BOOL writeVirtualMemory(CPU* cpu, ULONG64 addr, UINT size, PVOID Buffer) {
    if (size == 0) return FALSE;
    
    // 栈区
    if (WithinStack(cpu, addr, size)) {
        memcpy(cpu->host_stack + (addr - cpu->stack_low), Buffer, size);
        return TRUE;
    }

	// 脏数据检测
	PULONG64 CurBufferPtr = (PULONG64)Buffer;	            // 这个是宿主机内存
	ULONG64 CurBlockStart = addr;				            // Block上下界的差小于8，对应Region中的实际要求数据
	while (CurBlockStart < addr + size){
		ULONG64 CurRegionStart = CurBlockStart & ~(SLOT_SIZE - 1ULL);	    // Region是8字节对齐的，对应内存的实际管理方式
		ULONG64 NextBlockStart = (CurBlockStart + SLOT_SIZE) & ~(SLOT_SIZE - 1ULL);
		if (NextBlockStart > addr + size) NextBlockStart = addr + size;

		UINT8 BlockStartOffset = CurBlockStart - CurRegionStart;
		ULONG64 CurBlockSize = NextBlockStart - CurBlockStart;
		GlobalSlot *slot = FindSlot(cpu, CurRegionStart);
		if (slot){		// 命中脏数据块
			memcpy(&slot->data[BlockStartOffset], CurBufferPtr, CurBlockSize);
		} else {		// 未命中脏数据块
			GlobalSlot *slot = InsertSlot(cpu, CurRegionStart);
            if (!slot) return FALSE;
			if (!readVirtualHost(cpu, CurRegionStart, SLOT_SIZE, &slot->data[0]))
			    memset(&slot->data[0], 0, SLOT_SIZE);
			memcpy(&slot->data[BlockStartOffset], CurBufferPtr, CurBlockSize);
		}

		CurBufferPtr = (PULONG64)((ULONG64)CurBufferPtr + CurBlockSize);
		CurBlockStart = NextBlockStart;
	}

    return TRUE;
}

// 计算内存操作数地址 (直接调用 Zydis 原生 API)
static ULONG64 calcMemAddr(CPU* cpu, const ZydisDecodedInstruction* instruction, const ZydisDecodedOperand* operands) {
    ULONG64 addr = 0;
    // 传入当前 RIP 和 寄存器上下文，Zydis 自动处理 RIP 相对寻址和 Base+Index*Scale+Disp
    ZyanStatus status = ZydisCalcAbsoluteAddressEx(instruction, operands, cpu->rip, &cpu->regs, &addr);
    if (ZYAN_SUCCESS(status)) {
        return addr;
    }
    return 0;
}

// 读取寄存器值 (处理 EAX -> RAX 等宽泛化)
ULONG64 readRegister(CPU* cpu, ZydisRegister reg, unsigned bytesCount) {
    // 统一获取父级 64 位寄存器 (如 EAX 会获取 RAX)
    ZydisRegister parent = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, reg);
    if (parent == ZYDIS_REGISTER_NONE || parent > ZYDIS_REGISTER_R15) return 0;
    
    ULONG64 value = cpu->regs.values[parent];
    
    // 如果是读 AL/AX/EAX，截断高位
    if (bytesCount < 8) {
        value &= (1ULL << (bytesCount * 8)) - 1;
    }
    return value;
}

// 写入寄存器值 (严格遵循 x86-64 零扩展规则)
void writeRegister(CPU* cpu, ZydisRegister reg, unsigned size_bytes, ULONG64 val) {
    ZydisRegister parent = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, reg);
    if (parent == ZYDIS_REGISTER_NONE || parent > ZYDIS_REGISTER_R15) return;
    
    if (size_bytes == 4) {
        // 32 位写：高位自动清零 (x86 硬性规则)
        cpu->regs.values[parent] = val & 0xFFFFFFFFULL;
    } else if (size_bytes == 8) {
        // 64 位写：完整覆盖
        cpu->regs.values[parent] = val;
    } else {
        // 8/16 位写：掩码覆写低位
        ULONG64 mask = (1ULL << (size_bytes * 8)) - 1;
        cpu->regs.values[parent] = (cpu->regs.values[parent] & ~mask) | (val & mask);
    }
}

static ULONG64 operandDataRead(CPU* cpu, const ZydisDecodedInstruction* instruction, \
                                const ZydisDecodedOperand* operand) {
    if (operand->visibility != ZYDIS_OPERAND_VISIBILITY_EXPLICIT) return 0;
    unsigned size = operand->size / 8;
    if (size > 8) return 0;

    switch (operand->type) {
        case ZYDIS_OPERAND_TYPE_REGISTER:
            return readRegister(cpu, operand->reg.value, size);
            
        case ZYDIS_OPERAND_TYPE_IMMEDIATE:
            return (ULONG64)operand->imm.value.s;
            
        case ZYDIS_OPERAND_TYPE_MEMORY: {
            ULONG64 Value = 0;
			readVirtualMemory(cpu, calcMemAddr(cpu, instruction, operand), size, &Value);
			return Value;
        }
            
        default:
            return 0;
    }
}

static void operandDataWrite(CPU* cpu, const ZydisDecodedInstruction* instruction, \
                            const ZydisDecodedOperand* operand, ULONG64 value) {
    if (operand->visibility != ZYDIS_OPERAND_VISIBILITY_EXPLICIT) return;
    unsigned size = operand->size / 8;
    if (size > 8) return;

    switch (operand->type) {
        case ZYDIS_OPERAND_TYPE_REGISTER:
            writeRegister(cpu, operand->reg.value, size, value);
            break;
            
        case ZYDIS_OPERAND_TYPE_MEMORY:
            writeVirtualMemory(cpu, calcMemAddr(cpu, instruction, operand), size, &value);
            break;
            
        default:
            break;
    }
}

// 线性查找 Call Hook
static CallHookFn find_call_hook(CPU* c, ULONG64 addr) {
    for (int i = 0; i < c->n_call_hooks; ++i) {
        if (c->call_hooks[i].addr == addr) return c->call_hooks[i].fn;
    }
    return NULL;
}

// ==============================================================================
// 指令执行
// ==============================================================================
static int exec_one(CPU* cpu, const ZydisDecodedInstruction* instruction, const ZydisDecodedOperand* operands) {
    ULONG64 next_rip = cpu->rip + instruction->length;
    unsigned operand_count = instruction->operand_count;

// 获取当前栈指针值的快捷宏
#define RSP (cpu->regs.values[ZYDIS_REGISTER_RSP])

    switch (instruction->mnemonic) {
        case ZYDIS_MNEMONIC_MOV:
            if (operand_count >= 2) 
                operandDataWrite(cpu, instruction, &operands[0], \
                    operandDataRead(cpu, instruction, &operands[1]));
            break;

        case ZYDIS_MNEMONIC_LEA:
            if (operand_count >= 2 && operands[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                // LEA 只是算地址，不真正读取内存
                ULONG64 addr = calcMemAddr(cpu, instruction, &operands[1]);
                operandDataWrite(cpu, instruction, &operands[0], addr);
            }
            break;

        case ZYDIS_MNEMONIC_XOR:
        case ZYDIS_MNEMONIC_AND:
            if (operand_count >= 2) {
                ULONG64 a = operandDataRead(cpu, instruction, &operands[0]);
                ULONG64 b = operandDataRead(cpu, instruction, &operands[1]);
                ULONG64 result = (instruction->mnemonic == ZYDIS_MNEMONIC_XOR) ? (a ^ b) : (a & b);
                operandDataWrite(cpu, instruction, &operands[0], result);
            }
            break;

        case ZYDIS_MNEMONIC_PUSH:
            if (operand_count >= 1) {
                ULONG64 value = operandDataRead(cpu, instruction, &operands[0]);
                RSP -= 8;
                writeVirtualMemory(cpu, RSP, 8, &value);
            }
            break;

        case ZYDIS_MNEMONIC_POP:
            if (operand_count >= 1) {
                ULONG64 value = 0;
				readVirtualMemory(cpu, RSP, 8, &value);
                operandDataWrite(cpu, instruction, &operands[0], value);
                RSP += 8;
            }
            break;

        case ZYDIS_MNEMONIC_SUB:
        case ZYDIS_MNEMONIC_ADD:
            // 只处理 rsp, imm 的栈指针调整
            if (operand_count >= 2 && operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER && operands[0].reg.value == ZYDIS_REGISTER_RSP) {
                ULONG64 delta = operandDataRead(cpu, instruction, &operands[1]);
                RSP = (instruction->mnemonic == ZYDIS_MNEMONIC_SUB) ? (RSP - delta) : (RSP + delta);
            }
            break;
        
        /*case ZYDIS_MNEMONIC_JMP:
            if (operand_count >= 1) {
                // 如果是 IMMEDIATE（相对跳转）
                if (operands[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    ULONG64 target = 0;
                    // Zydis 会自动处理 next_rip + imm 的逻辑
                    ZydisCalcAbsoluteAddress(instruction, &operands[0], cpu->rip, &target);
                    next_rip = target;
                } else {
                    // 绝对跳转依然直接读值
                    next_rip = operandDataRead(cpu, instruction, &operands[0]);
                }
            }
            break;*/

        case ZYDIS_MNEMONIC_CALL:
            if (operand_count >= 1) {
                ULONG64 target = 0;
                // 解析目标地址
                if (operands[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) 
                    ZydisCalcAbsoluteAddress(instruction, &operands[0], cpu->rip, &target);
                else if (operands[0].type == ZYDIS_OPERAND_TYPE_MEMORY) 
                    readVirtualMemory(cpu, calcMemAddr(cpu, instruction, &operands[0]), 8, &target);
                else if (operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER) 
                    target = operandDataRead(cpu, instruction, &operands[0]);

                CallHookFn targetHookFunction = find_call_hook(cpu, target);
                if (targetHookFunction) {
                    ULONG64 saved_rsp = RSP;
                    RSP -= 8;
                    writeVirtualMemory(cpu, RSP, 8, &next_rip); // 压返回地址
                    targetHookFunction(cpu);                   // 执行 Hook
                    RSP = saved_rsp;                           // 模拟 ret 恢复栈
                    //SIM_LOG("  -> CallHook @0x%llx", (unsigned long long)target);
                }
            }
            break;

        case ZYDIS_MNEMONIC_RET:
            cpu->rip = next_rip;
            //return 1; // 结束模拟
            return 0;

        default: 
            break;
    }

    cpu->rip = next_rip;
    return 0;

    #undef RSP
}

// ==============================================================================
// 主循环
// ==============================================================================
int sim_run(CPU* cpu) {
    ZydisDecoder dec;
    ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
    
    ZydisFormatter fmt;
    ZydisFormatterInit(&fmt, ZYDIS_FORMATTER_STYLE_INTEL);

    int n = 0;
    while (1) {
        if (cpu->rip < cpu->virtualCodeBase || cpu->rip >= cpu->virtualCodeBase + cpu->codeSize) break;
        ULONG64 off = cpu->rip - cpu->virtualCodeBase;

        ZydisDecodedInstruction in;
        ZydisDecodedOperand   ops[ZYDIS_MAX_OPERAND_COUNT];
        ZydisDecoderContext   ctx;

        // 1. 解码指令
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&dec, &ctx, cpu->codeBuffer + off, (ZyanUSize)(cpu->codeSize - off), &in))) {
            SIM_ERR("Decode Instruction Failed @ 0x%llx", (unsigned long long)cpu->rip);
            return -1;
        }
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeOperands(&dec, &ctx, &in, ops, in.operand_count))) {
            SIM_ERR("Decode Operands Failed @ 0x%llx", (unsigned long long)cpu->rip);
            return -1;
        }

        // 2. 格式化汇编文本 (注意：传入 cpu->rip 保证 RIP 相对寻址显示正确)
        ULONG64 current_rip = cpu->rip;
        char asm_text[128];
        ZydisFormatterFormatInstruction(&fmt, &in, ops, in.operand_count, asm_text, sizeof(asm_text), cpu->rip, NULL);

        // 3. 执行指令
        int done = exec_one(cpu, &in, ops);

        // 4. 单行日志输出
        SIM_LOG("#%-4d RIP=0x%llx | %-30s", n, (unsigned long long)current_rip, asm_text);

        if (done) break;
        
        ++n;
        if (n > 2000) {
            SIM_ERR("Too many instructions (possible infinite loop)");
            return -1;
        }
    }
    
    return 0;
}