#include <stdio.h>
#include <wchar.h>
#include <windows.h>

#include "defines.h"
#include "main.h"
#include "getdata.h"

#include <Zydis/Zydis.h>
#include <Zydis/Formatter.h>

DWORD RvaToFoa(PIMAGE_NT_HEADERS64 ntHeader, PIMAGE_SECTION_HEADER pSection, DWORD RVA) {
	for (int i = 0; i < ntHeader->FileHeader.NumberOfSections; i++, pSection++) {
		if (RVA >= pSection->VirtualAddress && RVA < pSection->VirtualAddress + pSection->Misc.VirtualSize) {
			return (RVA - pSection->VirtualAddress) + pSection->PointerToRawData;
		}
	}
	return 0;
}

DWORD FoaToRva(PIMAGE_NT_HEADERS64 ntHeaders, PIMAGE_SECTION_HEADER pSection, DWORD FOA) {
	for (int i = 0; i < ntHeaders->FileHeader.NumberOfSections; i++, pSection++) {
		if (FOA >= pSection->PointerToRawData && 
			FOA < pSection->PointerToRawData + pSection->SizeOfRawData) {
			return (FOA - pSection->PointerToRawData) + pSection->VirtualAddress;
		}
	}
	return 0;
}

static int g_verbose = 1;
#define SIM_LOG(...) do { if (g_verbose) { \
    printf("[sim] ");   printf(__VA_ARGS__); fputc('\n', stdout); } } while (0)
#define SIM_ERR(...) do { \
    fprintf(stderr, "[sim][ERR] "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)


// ==============================================================================
// 常量与数据结构
// ==============================================================================

#define KERNEL_STACK_BASE  0xC000000000000000ULL
#define MAX_GLOBAL_SLOTS   1024

#define STACK_SIZE 0x10000  				// 64KB 栈空间

typedef struct CPU CPU;
typedef void (*CallHookFn)(CPU* c);
typedef struct {
	ULONG64 addr;
	CallHookFn fn;
} CallHook;

// 每个槽管理对齐的8字节数据 用二分查找
typedef struct {
    ULONG64 addr;       // 槽的基地址 (此处简单地以写入地址为准)
    uint8_t  data[8];    // 对应 8 字节数据
} GlobalSlot;

struct CPU {
    ZydisRegisterContext regs;
    ULONG64 rip;
    
    ULONG64 virtualCodeBase;     // 虚拟代码地址
    const uint8_t* codeBuffer;    // 实际代码缓冲区
    size_t   codeSize;     // 代码大小

	ULONG64 fullVirtualSize;
	ULONG64 fullVirtualStart;
	
	PIMAGE_NT_HEADERS64 ntHeaders;
	PBYTE ImageBuffer;
    
    // 内核栈区
    ULONG64 stack_low;     // 栈下界
    ULONG64 stack_high;    // 栈上界
    uint8_t* host_stack;    // 实际栈位置
    
    // 脏数据区
    GlobalSlot globalSlots[MAX_GLOBAL_SLOTS];
    int used_slots_count;
    
    CallHook call_hooks[8]; 
    int n_call_hooks;
};

static inline int WithinCode(CPU* cpu, ULONG64 addr, ULONG64 size){
    return addr >= cpu->virtualCodeBase && addr + size < cpu->virtualCodeBase + cpu->codeSize;
}

static inline int WithinStack(CPU* cpu, ULONG64 addr, ULONG64 size){
    return addr >= cpu->stack_low && addr + size <= cpu->stack_high;
}

static BOOL readVirtualHost(CPU* cpu, ULONG64 addr, UINT size, PVOID Buffer){
	PIMAGE_NT_HEADERS64 ntHeader = cpu->ntHeaders;
	ULONG Foa = RvaToFoa(ntHeader, IMAGE_FIRST_SECTION(ntHeader), \
						addr - ntHeader->OptionalHeader.ImageBase);
	if (Foa != 0){
		memcpy(Buffer, cpu->ImageBuffer+Foa, size);
		return TRUE;
	}

	return FALSE;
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

static BOOL readVirtualMemory(CPU* cpu, ULONG64 addr, UINT size, PVOID Buffer) {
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
		ULONG64 CurRegionStart = CurBlockStart & ~7ULL;	    // Region是8字节对齐的，对应内存的实际管理方式
		ULONG64 NextBlockStart = (CurBlockStart + 8) & ~7ULL;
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
				}
			}
		}

		CurBufferPtr = (PULONG64)((ULONG64)CurBufferPtr + CurBlockSize);
		CurBlockStart = NextBlockStart;
	}

	return TRUE;
}

static BOOL writeVirtualMemory(CPU* cpu, ULONG64 addr, UINT size, PVOID Buffer) {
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
		ULONG64 CurRegionStart = CurBlockStart & ~7ULL;	    // Region是8字节对齐的，对应内存的实际管理方式
		ULONG64 NextBlockStart = (CurBlockStart + 8) & ~7ULL;
		if (NextBlockStart > addr + size) NextBlockStart = addr + size;

		UINT8 BlockStartOffset = CurBlockStart - CurRegionStart;
		ULONG64 CurBlockSize = NextBlockStart - CurBlockStart;
		GlobalSlot *slot = FindSlot(cpu, CurRegionStart);
		if (slot){		// 命中脏数据块
			memcpy(&slot->data[BlockStartOffset], CurBufferPtr, CurBlockSize);
		} else {		// 未命中脏数据块
			GlobalSlot *slot = InsertSlot(cpu, CurRegionStart);
            if (!slot) return FALSE;
			if (!readVirtualHost(cpu, CurRegionStart, 8, &slot->data[0]));
			else memset(&slot->data[0], 0, 8);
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
static ULONG64 readRegister(CPU* cpu, ZydisRegister reg, unsigned bytesCount) {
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
static void writeRegister(CPU* cpu, ZydisRegister reg, unsigned size_bytes, ULONG64 val) {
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

// 线性查找 Call Hook (数量少于 4 个，无需哈希)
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
        
        case ZYDIS_MNEMONIC_JMP:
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
            break;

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
            return 1; // 结束模拟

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
        //ZydisFormatterFormatInstruction(&fmt, &in, ops, in.operand_count, asm_text, sizeof(asm_text), cpu->rip, NULL);

        // 3. 执行指令
        int done = exec_one(cpu, &in, ops);

        // 4. 单行日志输出
        //SIM_LOG("#%-4d RIP=0x%llx | %-30s", n, (unsigned long long)current_rip, asm_text);

        if (done) break;
        
        ++n;
        if (n > 2000) {
            SIM_ERR("Too many instructions (possible infinite loop)");
            return -1;
        }
    }
    
    return 0;
}

static BOOL IsFuncPrologue(PBYTE p) {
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

PRUNTIME_FUNCTION FindLastRuntimeFuncBefore(
    PVOID Buffer, PIMAGE_NT_HEADERS ntHeaders, DWORD targetRva, PIMAGE_SECTION_HEADER pSection)
{
    PIMAGE_DATA_DIRECTORY dir =
        &ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (dir->VirtualAddress == 0 || dir->Size == 0) return NULL;

    DWORD tableOffset = RvaToFoa(ntHeaders, pSection, dir->VirtualAddress);
    if (!tableOffset)
        return NULL;

    // 计算文件内实际可读的字节数，避免越过 SizeOfRawData
    DWORD rawAvail = dir->Size;
    {
        // 定位所在节，取 raw 尾部限制
        PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(ntHeaders);
        for (WORD i = 0; i < ntHeaders->FileHeader.NumberOfSections; ++i, ++sec) {
            if (dir->VirtualAddress >= sec->VirtualAddress &&
                dir->VirtualAddress < sec->VirtualAddress + (sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData))
            {
                DWORD rawRemain = sec->PointerToRawData + sec->SizeOfRawData - tableOffset;
                if (rawRemain < rawAvail) rawAvail = rawRemain;
                break;
            }
        }
    }

    DWORD numEntries = rawAvail / sizeof(RUNTIME_FUNCTION);
    if (numEntries == 0) return NULL;

    PRUNTIME_FUNCTION pTable = (PRUNTIME_FUNCTION)((PBYTE)Buffer + tableOffset);

    // 二分查找：找最后一个 BeginAddress <= targetRva
    DWORD left = 0, right = numEntries, result = (DWORD)-1;
    while (left < right) {
        DWORD mid = left + (right - left) / 2;
        if (pTable[mid].BeginAddress <= targetRva) {
            result = mid;
            left = mid + 1;
        } else {
            right = mid;
        }
    }
    return (result == (DWORD)-1) ? NULL : &pTable[result];
}

BOOL QueryProcedures(CPU* cpu, PBYTE pTarget, ULONG TargetRva, PBYTE Buffer, \
        PIMAGE_NT_HEADERS64 ntHeader, PIMAGE_SECTION_HEADER pSection, ULONG64 KernelBase){
    PRUNTIME_FUNCTION pFunc = FindLastRuntimeFuncBefore(Buffer, ntHeader, TargetRva, pSection);

    // 用"函数起始 VA"作为去重 key；fallback 时退化用 pTarget
    ULONG64 funcStart = pFunc ? (KernelBase + pFunc->BeginAddress) : (ULONG64)pTarget;
    static ULONG64 g_seenFuncStart[256];
    static int     g_seenFuncCount = 0;

    for (int i = 0; i < g_seenFuncCount; i++) {
        if (g_seenFuncStart[i] == funcStart) {
            SIM_LOG("[QueryProcedures] skip already-simulated func 0x%llX",
                    (unsigned long long)funcStart);
            return TRUE;
        }
    }
    if (g_seenFuncCount < (int)(sizeof(g_seenFuncStart)/sizeof(g_seenFuncStart[0])))
        g_seenFuncStart[g_seenFuncCount++] = funcStart;

    PBYTE pStart = 0;
    ULONG Size = 0;
    memset(&cpu->globalSlots, 0, sizeof(cpu->globalSlots)); // 全部清零，包括所有寄存器、gslots
    memset(&cpu->regs, 0, sizeof(cpu->regs));
    //memset(&cpu->host_stack, 0, STACK_SIZE);
	if (!pFunc){
        for (PBYTE i = pTarget; i > pTarget - 0x800; i--){
            if (IsFuncPrologue(i)){
                pStart = i;
                Size = pTarget - i;
                cpu->virtualCodeBase = KernelBase + FoaToRva(ntHeader, pSection, i-Buffer);
                break;
            }
        }
    } else {
        pStart = Buffer + RvaToFoa(ntHeader, pSection, pFunc->BeginAddress);
        Size = pFunc->EndAddress - pFunc->BeginAddress;
        cpu->virtualCodeBase = KernelBase + pFunc->BeginAddress;
    }

    if (!pStart) return FALSE;

    cpu->codeBuffer = pStart;
    cpu->codeSize = Size;
    cpu->rip = cpu->virtualCodeBase;
    cpu->regs.values[ZYDIS_REGISTER_RSP] = cpu->stack_high - 0x100;
    cpu->used_slots_count = 0;

    sim_run(cpu);

    return TRUE;
}

BOOL GetOriginDataFromNtOsKrnlImage() {
	QUERY_SSDT_INFORMATION qsinf;
	ULONG64 ssdtNumber = SSDT_NUMBERS;
	DWORD dwReturn;
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_SSDT_DATA, (PVOID)&ssdtNumber, sizeof(ULONG64), (PVOID)&qsinf, sizeof(QUERY_SSDT_INFORMATION), &dwReturn, NULL)) {
		return FALSE;
	}

	CHAR NtOsKrnlPath[MAX_PATH];
	GetSystemDirectoryA(NtOsKrnlPath, MAX_PATH);
	strcat(NtOsKrnlPath, "\\ntoskrnl.exe");

	HANDLE hFile = CreateFileA(NtOsKrnlPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE) return FALSE;

	DWORD fileSize = GetFileSize(hFile, NULL);
	if (fileSize == INVALID_FILE_SIZE) {
		CloseHandle(hFile);
		return FALSE;
	}

	PBYTE Buffer = (PBYTE)VirtualAlloc(NULL, fileSize, MEM_COMMIT, PAGE_READWRITE);
	if (!Buffer) {
		CloseHandle(hFile);
		return FALSE;
	}

	DWORD bytesRead;
	if (!ReadFile(hFile, Buffer, fileSize, &bytesRead, NULL)) {
		CloseHandle(hFile);
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}

	CloseHandle(hFile);

	PIMAGE_DOS_HEADER dosHeader = (PIMAGE_DOS_HEADER)Buffer;
	if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE) {
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}

	PIMAGE_NT_HEADERS64 ntHeaders = (PIMAGE_NT_HEADERS64)(Buffer + dosHeader->e_lfanew);
	if (ntHeaders->Signature != IMAGE_NT_SIGNATURE) {
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	PIMAGE_SECTION_HEADER pSection = IMAGE_FIRST_SECTION(ntHeaders);

	ULONG32 KiServiceTableRVA = qsinf.KiServiceTableAddr - qsinf.KernelBase;
	PULONG64 KiServiceTableImage = (PULONG64)(Buffer + RvaToFoa(ntHeaders, pSection, KiServiceTableRVA));
	ULONG64 KernelImageBase = ntHeaders->OptionalHeader.ImageBase;
	for (int i = 0; i < SSDT_NUMBERS; i++) {
		ULONG OriginKiServiceTableEntryRVA = KiServiceTableImage[i] - KernelImageBase;
		ULONG64 OriginKiServiceTableEntryVA = OriginKiServiceTableEntryRVA + qsinf.KernelBase;
		OriginSSDTData[i] = OriginKiServiceTableEntryVA;
	}

	pSection = IMAGE_FIRST_SECTION(ntHeaders);
	
	ULONG exportDirFOA = RvaToFoa(ntHeaders, pSection, ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress);
	if (!exportDirFOA){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	PIMAGE_EXPORT_DIRECTORY ExportDir = (PIMAGE_EXPORT_DIRECTORY)(Buffer+exportDirFOA);
	
	DWORD* AddrFunctions = (DWORD*)(Buffer + RvaToFoa(ntHeaders, pSection, ExportDir->AddressOfFunctions));
	DWORD* AddrNames = (DWORD*)(Buffer + RvaToFoa(ntHeaders, pSection, ExportDir->AddressOfNames));
	WORD* AddrOrdinals = (WORD*)(Buffer + RvaToFoa(ntHeaders, pSection, ExportDir->AddressOfNameOrdinals));
	
	ULONG ObCreateObjectTypeFOA = 0;
	ULONG RtlInitUnicodeStringRVA = 0;
	ULONG RtlDuplicateUnicodeStringRVA = 0;
    ULONG memsetRVA = 0;
	for(int i=0;i<ExportDir->NumberOfNames;i++){
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "ObCreateObjectType") == 0){
			ObCreateObjectTypeFOA = RvaToFoa(ntHeaders, pSection, AddrFunctions[AddrOrdinals[i]]);
			continue;
		}
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "RtlInitUnicodeString") == 0){
			RtlInitUnicodeStringRVA = AddrFunctions[AddrOrdinals[i]];
			continue;
		}
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "RtlDuplicateUnicodeString") == 0){
			RtlDuplicateUnicodeStringRVA = AddrFunctions[AddrOrdinals[i]];
			continue;
		}
		if(strcmp((LPCSTR)(Buffer+RvaToFoa(ntHeaders, pSection, AddrNames[i])), "memset") == 0){
			memsetRVA = AddrFunctions[AddrOrdinals[i]];
			continue;
		}
	}
	if(!ObCreateObjectTypeFOA || !RtlInitUnicodeStringRVA){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	ULONG ObCreateObjectTypeExRVA = 0;
	for(PBYTE i=Buffer+ObCreateObjectTypeFOA;i<Buffer+ObCreateObjectTypeFOA+0x20;i++){
		if(*(PULONG)i == 0xe8c93345){
			ObCreateObjectTypeExRVA = (ULONG)(*(PLONG)(i+4)+FoaToRva(ntHeaders, pSection, i-Buffer)+8);
			break;
			//printf("0x%X 0x%X\n", ObCreateObjectTypeExRVA, FoaToRva(ntHeaders, pSection, i-Buffer));
		}
	}

	ULONG64 KernelBase = ntHeaders->OptionalHeader.ImageBase;

    static uint8_t stack_mem[STACK_SIZE]; 	// 放静态区，避免爆栈

    CPU cpu;
    memset(&cpu, 0, sizeof(CPU));
    cpu.host_stack = stack_mem;                        // 映射到主机的栈缓冲区
    cpu.stack_low = KERNEL_STACK_BASE;                  // 0xC000000000000000
    cpu.stack_high = KERNEL_STACK_BASE + STACK_SIZE;     // 0xC000000000010000

    cpu.call_hooks[cpu.n_call_hooks++] = (CallHook){
        KernelBase + ObCreateObjectTypeExRVA,
        [] (CPU* cpu) {
            // ---------- 打印 RCX 指向的 UNICODE_STRING 及其字符串 ----------
            ULONG64 rcx = readRegister(cpu, ZYDIS_REGISTER_RCX, 8);
            printf("[ObCreateObjectTypeEx] RCX=0x%llX Called at 0x%llX\n", (unsigned long long)rcx, cpu->rip);

            if (rcx) {
                UNICODE_STRING us = {0};
                if (readVirtualMemory(cpu, rcx, sizeof(us), &us)) {
                    printf("  UNICODE_STRING { Length=0x%X, MaximumLength=0x%X, Buffer=0x%llX }\n",
                        us.Length, us.MaximumLength, (unsigned long long)us.Buffer);

                    if (us.Buffer && us.Length > 0) {
                        // 限长防止读到非字符串区域后被 %ls 拉爆
                        UINT maxBytes = us.Length;
                        if (maxBytes > 256 * sizeof(WCHAR)) maxBytes = 256 * sizeof(WCHAR);
                        WCHAR wbuf[257] = {0};
                        if (readVirtualMemory(cpu, (ULONG64)us.Buffer, maxBytes, wbuf)) {
                            wbuf[maxBytes / sizeof(WCHAR)] = L'\0';
                            // MSVC 下 printf 的 %ls 即宽字符串（等价 C99 的 %ls）
                            printf("  TypeName = \"%ls\"\n", wbuf);
                        } else {
                            printf("  [ERR] read UNICODE_STRING.Buffer @0x%llX failed\n",
                                (unsigned long long)us.Buffer);
                        }
                    } else {
                        printf("  TypeName = <NULL or empty>\n");
                    }
                } else {
                    printf("  [ERR] read UNICODE_STRING @0x%llX failed\n",
                        (unsigned long long)rcx);
                }
            }

            ULONG64 rdx = readRegister(cpu, ZYDIS_REGISTER_RDX, 8);
            printf("[ObCreateObjectTypeEx] RDX=0x%llX\n", (unsigned long long)rdx);

            // ---------- dump [RDX+0x30] 起连续 8 个 ULONG64 ----------
            printf("  Dump [RDX+0x30 .. RDX+0x70], 8 x ULONG64:\n");
            for (int k = 0; k < 8; ++k) {
                ULONG64 addr = rdx + 0x30 + (ULONG64)k * 8;
                ULONG64 v    = 0;
                if (readVirtualMemory(cpu, addr, sizeof(v), &v))
                    printf("    [RDX+0x%02X] = 0x%016llX\n", 0x30 + k * 8, (unsigned long long)v);
                else
                    printf("    [RDX+0x%02X] = <read failed>\n", 0x30 + k * 8);
            }
        }
    };

    cpu.call_hooks[cpu.n_call_hooks++] = (CallHook){
        KernelBase + memsetRVA,
        [] (CPU* cpu) {
            ULONG64 dest = readRegister(cpu, ZYDIS_REGISTER_RCX, 8);
            ULONG64 val  = readRegister(cpu, ZYDIS_REGISTER_RDX, 8) & 0xFF;
            ULONG64 size = readRegister(cpu, ZYDIS_REGISTER_R8,  8);

            // 把 val 复制成 8 字节的填充值
            ULONG64 fill = 0x0101010101010101ULL * val;

            ULONG64 p = dest, remain = size;
            while (remain > 0) {
                UINT chunk = (remain > 8) ? 8 : (UINT)remain;
                if (!writeVirtualMemory(cpu, p, chunk, &fill)) {
                    SIM_ERR("[memset] write fail @0x%llX", (unsigned long long)p);
                    break;
                }
                p      += chunk;
                remain -= chunk;
            }

            // 返回值 = dest（RCX 原值）
            writeRegister(cpu, ZYDIS_REGISTER_RAX, 8, dest);

            SIM_LOG("[memset] dest=0x%llX val=0x%02llX size=0x%llX",
                    (unsigned long long)dest, (unsigned long long)val,
                    (unsigned long long)size);
        }
    };

    cpu.call_hooks[cpu.n_call_hooks++] = (CallHook){ KernelBase + RtlInitUnicodeStringRVA, [] (CPU* cpu){
        ULONG64 destAddr = readRegister(cpu, ZYDIS_REGISTER_RCX, 8);
        ULONG64 srcAddr  = readRegister(cpu, ZYDIS_REGISTER_RDX, 8);

        UNICODE_STRING us;
        memset(&us, 0, sizeof(us));

        if (srcAddr != 0) {
            // 逐 WCHAR 扫描源字符串（模拟器不执行真实实现，只能扫描）
            USHORT length = 0;
            const USHORT kMaxLen = 0xFFFE;           // MaximumLength 是 USHORT
            ULONG64 p = srcAddr;
            for (;;) {
                WCHAR ch = 0;
                if (!readVirtualMemory(cpu, p, sizeof(WCHAR), &ch)) {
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
        if (!writeVirtualMemory(cpu, destAddr, sizeof(UNICODE_STRING), &us)) {
            SIM_ERR("[SimRtlInitUnicodeString] write dest UNICODE_STRING failed @0x%llX", destAddr);
            return;
        }

        // 日志（可选）
        SIM_LOG("[SimRtlInitUnicodeString] dest=0x%llX src=0x%llX len=%u maxlen=%u",
                (unsigned long long)destAddr,
                (unsigned long long)srcAddr,
                us.Length, us.MaximumLength);
    }};

    cpu.ntHeaders = ntHeaders;
    cpu.ImageBuffer = Buffer;
    cpu.fullVirtualStart = KernelBase;
    cpu.fullVirtualSize = 0x20000000;

    PIMAGE_SECTION_HEADER pEachSection = pSection;
    PBYTE pLastTarget = 0;
	for (int s = 0; s < ntHeaders->FileHeader.NumberOfSections; s++, pEachSection++) {
		if (pEachSection->SizeOfRawData == 0) continue;
		if (!(pEachSection->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;

        PBYTE sectionStart = Buffer + pEachSection->PointerToRawData;
        PBYTE sectionEnd = sectionStart + pEachSection->SizeOfRawData;

        //uNameRVA = sectionStart - Buffer - pEachSection->PointerToRawData + pEachSection->VirtualAddress;
        LONG Pattern = ObCreateObjectTypeExRVA - pEachSection->VirtualAddress - 5;

        for (PBYTE i=sectionStart;i<sectionEnd-4;i++){
            if (*(PLONG)(i+1) == Pattern){
                if (*i == 0xe8){
					if ((ULONG)(i - Buffer - ObCreateObjectTypeFOA) < 0x20) {
                        Pattern--;
                        continue;
                    }
                    //printf("\ncalling at 0x%X ", FoaToRva(ntHeaders, pSection, i-Buffer));
					
                    QueryProcedures(&cpu, i, FoaToRva(ntHeaders, pSection, i-Buffer), Buffer, ntHeaders, pSection, KernelBase);
                }
            }

            Pattern--;
        }
    }
	
	ULONG SeDefaultObjectMethodRVA = 0;
	PBYTE SeDefault = 0;
	PBYTE pObCreateObjectTypeEx = Buffer + RvaToFoa(ntHeaders, pSection, ObCreateObjectTypeExRVA);
	for(PBYTE i=pObCreateObjectTypeEx;i<pObCreateObjectTypeEx+0x1000;i++){
		if(*(PULONG)i == 0x98838948 && *(PUSHORT)(i+4) == 0x0 && *(PUCHAR)(i+6) == 0x0){
			SeDefault = i;
		}
	}
	
	ULONG64 SeDefaultObjectMethod = 0;
	for(PBYTE i=SeDefault;i>(SeDefault-0x40);i--){
		if(*(PUSHORT)i == 0x8d48 && *(PUCHAR)(i+2) == 0x05){
			SeDefaultObjectMethodRVA = (ULONG)(*(PLONG)(i+3)+FoaToRva(ntHeaders, pSection, i-Buffer)+7);
			//printf("0x%X\n", SeDefaultObjectMethodRVA);
			SeDefaultObjectMethod = SeDefaultObjectMethodRVA + qsinf.KernelBase;
		}
	}

	for(int i=0;i<42;i++){
		if(procedureVAs[i][5] == 0){
			procedureVAs[i][5] = SeDefaultObjectMethod;
		}
	}

	VirtualFree(Buffer, 0, MEM_RELEASE);
	return TRUE;
}

BOOL GetOriginSSSDTData(){
	QUERY_SSSDT_INFORMATION qsinf;
	ULONG64 sssdtNumber = SSSDT_NUMBERS;
	DWORD dwReturn;
	if (!DeviceIoControl(hSys, CTL_CODE_QUERY_SSSDT_DATA, (PVOID)&sssdtNumber, sizeof(ULONG64), (PVOID)&qsinf, sizeof(QUERY_SSSDT_INFORMATION), &dwReturn, NULL)) {
		return FALSE;
	}
	
	CHAR Win32kPath[MAX_PATH];
	GetSystemDirectoryA(Win32kPath, MAX_PATH);
	strcat(Win32kPath, "\\win32k.sys");
	
	HANDLE hFile = CreateFileA(Win32kPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE) return FALSE;
	
	DWORD fileSize = GetFileSize(hFile, NULL);
	if (fileSize == INVALID_FILE_SIZE){
		CloseHandle(hFile);
		return FALSE;
	}
	
	PBYTE Buffer = (PBYTE)VirtualAlloc(NULL, fileSize, MEM_COMMIT, PAGE_READWRITE);
	if (!Buffer){
		CloseHandle(hFile);
		return FALSE;
	}
	
	DWORD bytesRead;
	if(!ReadFile(hFile, Buffer, fileSize, &bytesRead, NULL)){
		CloseHandle(hFile);
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	CloseHandle(hFile);
	
	PIMAGE_DOS_HEADER dosHeader = (PIMAGE_DOS_HEADER)Buffer;
	if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	PIMAGE_NT_HEADERS64 ntHeaders = (PIMAGE_NT_HEADERS64)(Buffer + dosHeader->e_lfanew);
	if (ntHeaders->Signature != IMAGE_NT_SIGNATURE){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	PIMAGE_SECTION_HEADER pSection = IMAGE_FIRST_SECTION(ntHeaders);
	
	INT8* pDriverEntry = (INT8*)(Buffer + RvaToFoa(ntHeaders, pSection, ntHeaders->OptionalHeader.AddressOfEntryPoint));
	PULONG64 W32pServiceTable = NULL;
	for(INT8* i=pDriverEntry;i<pDriverEntry + 0x500;i++){		// 从DriverEntry开始搜索w32pServiceTable的引用 0x500字节即可
		UINT8 v0 = *i;
		if (v0 != 0x48) continue;
		
		UINT16 v1, v11;
		UINT32 v7, v13;
		v1 = *(PWORD)(i+1);
		v7 = *(PDWORD)(i+7);
		v11 = *(PWORD)(i+11);
		
		if(v1 == 0x0d8d && v7 == 0x20246c89 && v11 == 0x15ff){
			//INT32 PatternDWORD13 = (ULONG64)i - (ULONG64)Buffer - _imp_KeAddSystemServiceTableRVA;
			
			if(1){
				INT32 v13 = *(PDWORD)(i+13);
				INT32 v3 = *(PDWORD)(i+3);
				DWORD W32pServiceTableRVA = v3 + FoaToRva(ntHeaders, pSection, (DWORD)(i - (INT8*)Buffer)) + 7;
				W32pServiceTable = (PULONG64)(Buffer + RvaToFoa(ntHeaders, pSection, W32pServiceTableRVA));
				break;
			}
		}
	}
	
	if(!W32pServiceTable){
		VirtualFree(Buffer, 0, MEM_RELEASE);
		return FALSE;
	}
	
	for(int i=0;i<SSSDT_NUMBERS;i++){
		OriginSSSDTData[i] = W32pServiceTable[i] - ntHeaders->OptionalHeader.ImageBase + qsinf.Win32kBase;
	}
	
	VirtualFree(Buffer, 0, MEM_RELEASE);
    return TRUE;
}