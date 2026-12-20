#include <windows.h>

#include "core/logger.h"
#include "sim/sim.h"

BOOL CPU::readVirtualHost(ULONG64 addr, UINT size, PVOID Buffer){
	PIMAGE_NT_HEADERS64 ntHeader = ntHeaders;
    ULONG64 ImageBase = ntHeader->OptionalHeader.ImageBase;
    if (addr < ImageBase|| addr > ImageBase + ntHeader->OptionalHeader.SizeOfImage) return FALSE;
    memcpy(Buffer, ImageBuffer+addr-ImageBase, size);
	return TRUE;
}

// 查找地址对应的槽
GlobalSlot* CPU::FindSlot(ULONG64 Addr) {
    int l = 0, r = used_slots_count - 1;
    while (l <= r) {
        int m = l + (r - l) / 2;
        if (globalSlots[m].addr == Addr) return &globalSlots[m];
        if (globalSlots[m].addr < Addr) l = m + 1;
        else r = m - 1;
    }
    return NULL;
}

// 根据地址分配槽
GlobalSlot* CPU::InsertSlot(ULONG64 Addr){
	int usedCount = used_slots_count;
	GlobalSlot* slots = globalSlots;
	if (usedCount >= MAX_GLOBAL_SLOTS){
		Logger::error("sim", "[SIM] Error to allocate new slot at addr 0x%llX", Addr);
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
    used_slots_count ++;
    return &slots[l];
}

BOOL CPU::readVirtualMemory(ULONG64 addr, UINT size, PVOID Buffer) {
    if (size == 0) return FALSE;

	// 栈区
    if (WithinStack(addr, size)){	// 全包含才能读
        memcpy(Buffer, host_stack + (addr - stack_low), size);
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
		GlobalSlot *slot = FindSlot(CurRegionStart);
		if (slot){		// 命中脏数据块
			memcpy(CurBufferPtr, &slot->data[BlockStartOffset], CurBlockSize);
		} else {		// 未命中脏数据块
			if (!readVirtualHost(CurBlockStart, CurBlockSize, CurBufferPtr)){
				if (WithinCode(CurBlockStart, CurBlockSize)){	// 代码区
					memcpy(CurBufferPtr, codeBuffer + (CurBlockStart - virtualCodeBase), \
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

BOOL CPU::writeVirtualMemory(ULONG64 addr, UINT size, PVOID Buffer) {
    if (size == 0) return FALSE;
    
    // 栈区
    if (WithinStack(addr, size)) {
        memcpy(host_stack + (addr - stack_low), Buffer, size);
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
		GlobalSlot *slot = FindSlot(CurRegionStart);
		if (slot){		// 命中脏数据块
			memcpy(&slot->data[BlockStartOffset], CurBufferPtr, CurBlockSize);
		} else {		// 未命中脏数据块
			GlobalSlot *slot = InsertSlot(CurRegionStart);
            if (!slot) return FALSE;
			if (!readVirtualHost(CurRegionStart, SLOT_SIZE, &slot->data[0]))
			    memset(&slot->data[0], 0, SLOT_SIZE);
			memcpy(&slot->data[BlockStartOffset], CurBufferPtr, CurBlockSize);
		}

		CurBufferPtr = (PULONG64)((ULONG64)CurBufferPtr + CurBlockSize);
		CurBlockStart = NextBlockStart;
	}

    return TRUE;
}