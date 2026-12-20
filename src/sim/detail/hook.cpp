#include <windows.h>

#include "core/logger.h"
#include "sim/sim.h"

void CPU::insertThunkHook(ULONG64 addr, CallHookFn fn){
    /*thunk_hooks[n_thunk_hooks].thunkAddr = addr;
    thunk_hooks[n_thunk_hooks].fn = fn;
    n_thunk_hooks ++;*/
    if (!writeVirtualMemory(addr, 8, &CurFuncThunkAddr)){
        Logger::error("sim", "Failed to write thunk addr at 0x%llX thunk= 0x%llX, fn= 0x%llX", addr, CurFuncThunkAddr, fn);
        return;
    }
    Logger::info("sim", "Successfully write thunk at 0x%llX", addr);
    insertCallHook(CurFuncThunkAddr, fn);
    CurFuncThunkAddr += 16;
}

void CPU::insertThunkHookImport(PCSTR module, PCSTR funcName, CallHookFn fn){
    if (!pe) return;
    PIMAGE_THUNK_DATA64 thunk = pe->GetImportThunk(module, funcName);
    if (!thunk) return;
    ULONG64 addr = (ULONG64)thunk - (ULONG64)pe->Buffer + fullVirtualStart;
    insertThunkHook(addr, fn);
}

void CPU::insertCallHook(ULONG64 addr, CallHookFn fn){
    call_hooks[n_call_hooks].addr = addr;
    call_hooks[n_call_hooks].fn = fn;
    n_call_hooks ++;
}

void CPU::insertCallHookExport(PCSTR name, CallHookFn fn){
    if (!pe) return;
    ULONG64 addr = pe->GetExportRva(name) + fullVirtualStart;
    insertCallHook(addr, fn);
}

// 线性查找 Call Hook
CallHookFn CPU::find_call_hook(ULONG64 addr) {
    for (int i = 0; i < n_call_hooks; ++i) {
        if (call_hooks[i].addr == addr) return call_hooks[i].fn;
    }
    return NULL;
}