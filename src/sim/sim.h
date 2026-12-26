#include <Zydis/Zydis.h>
#include <Zydis/Formatter.h>

#include <stdio.h>
#include <stddef.h>

#include <pe.h>

extern int g_verbose;
#define SIM_INF(...) do { if (g_verbose>=2) { \
    printf("[SIMINF] ");   printf(__VA_ARGS__); fputc('\n', stdout); } } while (0)
#define SIM_LOG(...) do { if (g_verbose>=1) { \
    printf("[SIMLOG] ");   printf(__VA_ARGS__); fputc('\n', stdout); } } while (0)
#define SIM_ERR(...) do { \
    fprintf(stderr, "[SIMERR] "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)


// ==============================================================================
// 常量与数据结构
// ==============================================================================

#define KERNEL_STACK_BASE  0xC000000000000000ULL
#define MAX_GLOBAL_SLOTS   1024
#define SLOT_SIZE          16

#define STACK_SIZE 0x10000  				// 64KB 栈空间

class CPU;

typedef void (*CallHookFn)(CPU& cpu);

typedef struct {
	ULONG64 addr;
	CallHookFn fn;
} CallHook;

// 每个槽管理对齐的8字节数据 用二分查找
typedef struct {
    ULONG64 addr;                   // 槽的基地址
    uint8_t  data[SLOT_SIZE];       // 对应数据
} GlobalSlot;

struct virtualDescriptor;

class CPU {
public:
    ZydisRegisterContext regs;
    ULONG64 rip;
    
    ULONG64 virtualCodeBase;     // 虚拟代码地址
    const uint8_t* codeBuffer;    // 实际代码缓冲区
    size_t   codeSize;     // 代码大小

    ULONG64 realStart;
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

    CPU(const CPU &) = delete;              // 拷贝构造
    CPU &operator=(const CPU &) = delete;   // 拷贝赋值

    CPU(peImage& pe, bool defaultStack=true);
    CPU(){};

    ~CPU();

    void insertCallHook(ULONG64 addr, CallHookFn fn);
    void insertCallHookExport(PCSTR name, CallHookFn fn);
    void insertThunkHook(ULONG64 addr, CallHookFn fn);
    void insertThunkHookImport(PCSTR module, PCSTR funcName, CallHookFn fn);

    void code(const uint8_t* codeBuffer, ULONG64 virtualCodeBase, ULONG64 realCodeBase, size_t codeSize){
        this->codeBuffer = codeBuffer;
        this->virtualCodeBase = virtualCodeBase;
        this->realStart = realCodeBase;
        this->codeSize = codeSize;
    }

    void stack(ULONG64 stack_low, ULONG64 stack_high, uint8_t* host_stack){
        this->stack_low = stack_low;
        this->stack_high = stack_high;
        this->host_stack = host_stack;
    }

    void virtualMem(ULONG64 fullVirtualSize, ULONG64 fullVirtualStart){
        this->fullVirtualSize = fullVirtualSize;
        this->fullVirtualStart = fullVirtualStart;
    }

    inline BOOL withinVirtual(ULONG64 addr);
    BOOL readVirtualMemory(ULONG64 addr, UINT size, PVOID Buffer);
    BOOL writeVirtualMemory(ULONG64 addr, UINT size, PVOID Buffer);
    ULONG64 readRegister(ZydisRegister reg, unsigned bytesCount);
    void writeRegister(ZydisRegister reg, unsigned size_bytes, ULONG64 val);
    int execStep(const ZydisDecodedInstruction* instruction, const ZydisDecodedOperand* operands);
    int sim_run();

private:
    
    CallHook call_hooks[16]; 
    int n_call_hooks;

    ULONG64 CurFuncThunkAddr;

    peImage *pe;
    
    bool bDefaultStack;

    virtualDescriptor *virtualMemory;

    /**
     * @brief       通过虚拟地址获取对应的内存块
     * @param addr  虚拟地址，必须为虚拟内存范围内的值
     * @return      返回可读的地址，失败返回NULL
     * @warning     返回地址处不可写，大小为16字节，越界读未定义
     */
    LPCBYTE getVirtualFlatRead(ULONG64 addr);

    /**
     * @brief       通过虚拟地址获取对应的内存块
     * @param addr  虚拟地址，必须为虚拟内存范围内的值
     * @return      返回可读可写的地址，失败返回NULL
     * @warning     返回地址处大小为16字节，越界写未定义
     */
    PBYTE getVirtualFlatWrite(ULONG64 addr);

    void MemAllocate();
    void MemFree();

    inline int WithinCode(ULONG64 addr, ULONG64 size){
        return addr >= virtualCodeBase && addr + size < virtualCodeBase + codeSize;
    }

    inline int WithinStack(ULONG64 addr, ULONG64 size){
        return addr >= stack_low && addr + size <= stack_high;
    }

    LPCBYTE getVirtualHost(ULONG64 addr);
    GlobalSlot* FindSlot(ULONG64 Addr);
    GlobalSlot* InsertSlot(ULONG64 Addr);
    ULONG64 calcMemAddr(const ZydisDecodedInstruction* instruction, const ZydisDecodedOperand* operands);
    ULONG64 operandDataRead(const ZydisDecodedInstruction* instruction, \
                                const ZydisDecodedOperand* operand);
    
    void operandDataWrite(const ZydisDecodedInstruction* instruction, \
                            const ZydisDecodedOperand* operand, ULONG64 value);
    
    CallHookFn find_call_hook(ULONG64 addr);

};
