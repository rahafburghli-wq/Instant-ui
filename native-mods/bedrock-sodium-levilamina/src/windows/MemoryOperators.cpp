// LeviLamina requires every native mod DLL to export
// ll_memory_operator_overrided. This header also routes global C++
// new/delete operations through LeviLamina's shared allocator.
//
// Keep this in exactly one translation unit in the Windows mod DLL.
#define LL_MEMORY_OPERATORS
#include "ll/api/memory/MemoryOperators.h"
