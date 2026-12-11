// Copyright 2025 Leaning Technologies

#include <assert.h>
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <string.h>

#include "impl.h"

extern "C" {

extern void* __dl_open(const char* file, int mode);
extern void* __dl_symbol(void* handle, const char* name);
extern int __exc_setjmp(void* buf, int stackTarget, int funcId, int funcOffset);
extern void __exc_longjmp(void* buf, int val);

// Implement dlopen / dlsym at the kernel level
void *dlopen(const char *file, int mode)
{
	// Override dlopen with an implementation that won't link cleanly
	return __dl_open(file, strlen(file));
}

void* WEAK __dlsym_time64(void* handle, const char* name)
{
	return __dl_symbol(handle, name);
}

// We must make sure the syscall itself is contained in the caller, otherwise
// we won't observe the correct return address
__attribute__((always_inline)) int setjmp(jmp_buf buf)
{
	// Allocate an unused stack variable used as a marker during frame resolution
	int stackMarker;
	// HACK: force the stackMarker to not be optimized away. we need a stack
	// frame for the unwinding to work
	buf->__jb[0] = reinterpret_cast<unsigned long>(&stackMarker);
	assert(sizeof(uint32_t) * 3 <= sizeof(jmp_buf));
	buf->__fl = 0;
	int stackPtr = reinterpret_cast<int>(__builtin_cheerp_stack_save());
	// The kernel will populate other data
	return __exc_setjmp(buf, stackPtr, __builtin_cheerp_func_id(), __builtin_cheerp_func_offset());
}
void longjmp(jmp_buf env, int val)
{
	// NOTE: The mask saved by sigsetjmp is restored before jumping. Code after __exc_setjmp
	//       cannot do it on landing: the frame resumes without the locals it had before the call.
	if(env->__fl)
		sigprocmask(SIG_SETMASK, reinterpret_cast<sigset_t*>(env->__ss), nullptr);
	__exc_longjmp(env, val);
	__builtin_unreachable();
}

__attribute__((always_inline)) int sigsetjmp(sigjmp_buf buf, int savemask)
{
	// Allocate an unused stack variable used as a marker during frame resolution
	int stackMarker;
	// HACK: force the stackMarker to not be optimized away. we need a stack
	// frame for the unwinding to work
	buf->__jb[0] = reinterpret_cast<unsigned long>(&stackMarker);
	assert(sizeof(uint32_t) * 3 <= sizeof(jmp_buf));
	buf->__fl = savemask;
	if(savemask)
		sigprocmask(SIG_SETMASK, nullptr, reinterpret_cast<sigset_t*>(buf->__ss));
	int stackPtr = reinterpret_cast<int>(__builtin_cheerp_stack_save());
	// The kernel will populate other data
	return __exc_setjmp(buf, stackPtr, __builtin_cheerp_func_id(), __builtin_cheerp_func_offset());
}

}
