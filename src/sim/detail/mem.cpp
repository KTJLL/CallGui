#include <windows.h>

#include "core/logger.h"
#include "sim/sim.h"

#define FLAT_MEMORY_COUNTS	65536

struct memEntry {
	uint64_t allocated	: 1;
	uint64_t blockid  	: 21;		// 2^(21+4) = 32 MB
	uint64_t refindex 	: 16;		// 2^(16+4) =  1 MB
	uint64_t nextindex	: 10;
};

struct memBlock {
    uint64_t low;
    uint64_t high;
};

struct virtualSnapshot {
	memEntry entry[1024];
};

struct virtualDescriptor {
	memBlock flatMemory[FLAT_MEMORY_COUNTS];
	uint64_t usedcount;
	virtualSnapshot snapshots[16];
	uint8_t snapshotDepth;
};

inline BOOL CPU::withinVirtual(ULONG64 addr){
	return (addr >= fullVirtualStart && addr < fullVirtualSize + fullVirtualStart);
}

// 对block_id哈希获取索引
static uint32_t hash_block64(uint64_t block_id, uint32_t mask)
{
    uint64_t x = block_id;
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (uint32_t)(x & mask);
}

// 获取虚拟内存对应的实际内存（只能读）
LPCBYTE CPU::getVirtualHost(ULONG64 addr){
    if (!withinVirtual(addr)) return NULL;
	return ImageBuffer + addr - fullVirtualStart;
}

LPCBYTE CPU::getVirtualFlatRead(ULONG64 addr){
	if (!withinVirtual(addr)) return NULL;
	ULONG64 blockid = (addr - fullVirtualStart) >> 4;
	ULONG hash = hash_block64(blockid, 0x3FF);

	int depth = virtualMemory->snapshotDepth;
	for (;;){
		memEntry *entry = &(virtualMemory->snapshots[depth].entry[hash]);
		if (!entry->allocated) {
			if (depth == 0){
				return getVirtualHost(addr);
			} else {
				depth --;
				continue;
			}
		}

		if (entry->blockid != blockid){
			// todo....
			return NULL;
		}

		return (LPCBYTE)&(virtualMemory->flatMemory[entry->refindex]);
	}
}

PBYTE CPU::getVirtualFlatWrite(ULONG64 addr){
	if (!withinVirtual(addr)) return NULL;
	ULONG64 blockid = (addr - fullVirtualStart) >> 4;
	ULONG hash = hash_block64(blockid, 0x3FF);

	int depth = virtualMemory->snapshotDepth;
	memBlock *block = &virtualMemory->flatMemory[0];
	for (;;){
		memEntry *entry = &(virtualMemory->snapshots[depth].entry[hash]);
		if (!entry->allocated) {
			if (virtualMemory->usedcount < FLAT_MEMORY_COUNTS){
				virtualMemory->usedcount ++;
				uint64_t curMemIndex = virtualMemory->usedcount;

				entry->allocated = 1;
				entry->refindex = curMemIndex;
				entry->blockid = blockid;

				block = block + curMemIndex;
				LPCBYTE host = getVirtualHost(addr);
				if (!host){
					memset(block, 0, sizeof(memBlock));
				} else {
					memcpy(block, host, sizeof(memBlock));
				}

				return (PBYTE)block;
			}
		}

		if (entry->blockid != blockid){
			// todo....
			return NULL;
		}

		return (PBYTE)&(virtualMemory->flatMemory[entry->refindex]);
	}
}

BOOL CPU::readVirtualMemory(ULONG64 addr, UINT size, PVOID Buffer) {
    if (size == 0) return FALSE;

	// 栈区
    if (WithinStack(addr, size)){	// 全包含才能读
        memcpy(Buffer, host_stack + (addr - stack_low), size);
        return TRUE;
    }

	// 脏数据检测
    ULONG64 end = addr + size;
    ULONG64 blockStart = addr & ~15;  // 虚拟内存所在memBlock对应的基址
	PBYTE curBuffer = (PBYTE)Buffer;
    while (blockStart < end) {
        ULONG64 blockEnd = blockStart + 16;              // memBlock结束
        ULONG64 regionStart = (addr > blockStart) ? addr : blockStart;  // 实际内存起点
        ULONG64 regionEnd = (end < blockEnd) ? end : blockEnd;            // 实际内存终点（不含）
		ULONG regionStartBlockDelta = regionStart - blockStart;
		ULONG regionSize = regionEnd - regionStart;

		LPCBYTE pData = getVirtualFlatRead(blockStart);
		if (!pData){
			pData = getVirtualHost(regionStart);
			if (!pData) {
				memset(Buffer, 0, size);
				return FALSE;
			} else {
				memcpy(curBuffer, pData, regionSize);
			}
		} else {
			memcpy(curBuffer, pData+regionStartBlockDelta, regionSize);
		}

        blockStart = blockEnd;     // 移动到下一个对齐块
		curBuffer += regionSize;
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
    ULONG64 end = addr + size;
    ULONG64 blockStart = addr & ~15;  // 虚拟内存所在memBlock对应的基址
	PBYTE curBuffer = (PBYTE)Buffer;
    while (blockStart < end) {
        ULONG64 blockEnd = blockStart + 16;              // memBlock结束
        ULONG64 regionStart = (addr > blockStart) ? addr : blockStart;  // 实际内存起点
        ULONG64 regionEnd = (end < blockEnd) ? end : blockEnd;            // 实际内存终点（不含）
		ULONG regionStartBlockDelta = regionStart - blockStart;
		ULONG regionSize = regionEnd - regionStart;

		PBYTE pData = getVirtualFlatWrite(blockStart);
		if (!pData){
			return FALSE;
		} else {
			memcpy(pData+regionStartBlockDelta, curBuffer, regionSize);
		}

        blockStart = blockEnd;     // 移动到下一个对齐块
		curBuffer += regionSize;
    }

    return TRUE;
}

void CPU::MemAllocate(){
	virtualMemory = (virtualDescriptor*)malloc(sizeof(virtualDescriptor));
}

void CPU::MemFree(){
	free(virtualMemory);
	virtualMemory = NULL;
}