#include <Zydis/Zydis.h>
#include <Zydis/Formatter.h>

#include <stdio.h>
#include <stddef.h>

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
#define SLOT_SIZE          16

#define STACK_SIZE 0x10000  				// 64KB 栈空间

typedef struct CPU CPU;
typedef void (*CallHookFn)(CPU* c);
typedef struct {
	ULONG64 addr;
	CallHookFn fn;
} CallHook;

// 每个槽管理对齐的8字节数据 用二分查找
typedef struct {
    ULONG64 addr;                   // 槽的基地址
    uint8_t  data[SLOT_SIZE];       // 对应数据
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

extern BOOL readVirtualMemory(CPU* cpu, ULONG64 addr, UINT size, PVOID Buffer);
extern BOOL writeVirtualMemory(CPU* cpu, ULONG64 addr, UINT size, PVOID Buffer);
extern ULONG64 readRegister(CPU* cpu, ZydisRegister reg, unsigned bytesCount);
extern void writeRegister(CPU* cpu, ZydisRegister reg, unsigned size_bytes, ULONG64 val);
extern int sim_run(CPU* cpu);

DWORD RvaToFoa(PIMAGE_NT_HEADERS64 ntHeader, PIMAGE_SECTION_HEADER pSection, DWORD RVA);
DWORD FoaToRva(PIMAGE_NT_HEADERS64 ntHeaders, PIMAGE_SECTION_HEADER pSection, DWORD FOA);
