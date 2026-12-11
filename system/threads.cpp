#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <sched.h>
#include <atomic>
#include <sysexits.h>
#include <linux/futex.h>
#include <linux/time_types.h>

#include <cheerpintrin.h>
#define LEAN_CXX_LIB
#include <cheerp/clientlib.h>
#include <cheerp/client.h>

#include "impl.h"

namespace [[cheerp::genericjs]] client {
	class ThreadingObject : public Object{
	public:
		void set_func(int);
		void set_args(int);
		void set_tls(int);
		void set_tid(int);
		int get_tid();
		void set_stack(int);
		int get_ctid();
		void set_ctid(int);
	};
}

[[cheerp::genericjs]] client::ThreadingObject* __builtin_cheerp_get_threading_object();
[[cheerp::genericjs]] client::String* __builtin_cheerp_get_threading_script();
[[cheerp::genericjs]] client::Object* __builtin_cheerp_get_thread_setup_resolve();
[[cheerp::genericjs]] client::Object* __builtin_cheerp_get_thread_setup_reject();

[[cheerp::genericjs]] client::Worker* utilityWorker = nullptr;
[[cheerp::genericjs]] client::Map<int, client::Worker*>* workerList = nullptr;
FutexSpinLock futexSpinLock;
MessageQueue<QueueMessage> threadMessagingQueue;

extern "C" {

void _start();
long __syscall_exit(long);

long WEAK cheerp_futex_wait(void* uaddr, uint32_t val, int64_t timeout)
{
	return __builtin_cheerp_atomic_wait(uaddr, val, timeout);
}

std::atomic<uint32_t*> mainThreadWaitAddress = 0;

uint32_t wakeThreadsFutex(uint32_t* uaddr, uint32_t amount)
{
	if (amount == 0)
		return 0;

	uint32_t threadsWokenUp = 0;
	// If the main thread is waiting on this address, handle this case specially.
	futexSpinLock.lock();
	if (uaddr == mainThreadWaitAddress.load())
	{
		// Notify the main thread that it can wake up.
		mainThreadWaitAddress.store(0);
		amount -= 1;
		threadsWokenUp = 1;
	}
	futexSpinLock.unlock();
	if (amount == 0)
		return threadsWokenUp;
	return threadsWokenUp + __builtin_cheerp_atomic_notify(uaddr, amount);

}

[[cheerp::genericjs]]
void startWorkerFunction(unsigned int fp, unsigned int args, unsigned int tls, int newThreadId, unsigned int stack, unsigned int ctid)
{
	// If this is the main thread, only spawn utility thread.
	// Else, use utility thread to spawn the new thread.
	if (utilityWorker == nullptr)
	{
		client::ThreadingObject* threadingObject = __builtin_cheerp_get_threading_object();
		client::String* script = __builtin_cheerp_get_threading_script();
		threadingObject->set_func(fp);
		threadingObject->set_args(args);
		threadingObject->set_tls(tls);
		threadingObject->set_tid(newThreadId);
		threadingObject->set_stack(stack);
		threadingObject->set_ctid(ctid);
		client::WorkerOptions* opts = new client::WorkerOptions();
		opts->set_name("Utility");
		utilityWorker = new client::Worker(client::URL.createObjectURL(new client::Blob(new client::Array(script))), opts);
		utilityWorker->postMessage(threadingObject);
		return;
	}
	QueueMessage message;
	message.type = QueueMessageType::SPAWN_THREAD;
	message.spawnInfo.func = fp;
	message.spawnInfo.args = args;
	message.spawnInfo.tls = tls;
	message.spawnInfo.tid = newThreadId;
	message.spawnInfo.stack = stack;
	message.spawnInfo.ctid = ctid;

	threadMessagingQueue.send(message);
}

[[cheerp::genericjs]]
void waitForMessage();

[[cheerp::genericjs]]
void spawnThreadFromUtility(ThreadSpawnInfo spawnInfo)
{
	client::ThreadingObject* threadingObject = __builtin_cheerp_get_threading_object();
	client::String* script = __builtin_cheerp_get_threading_script();
	threadingObject->set_func(spawnInfo.func);
	threadingObject->set_args(spawnInfo.args);
	threadingObject->set_tls(spawnInfo.tls);
	threadingObject->set_tid(spawnInfo.tid);
	threadingObject->set_stack(spawnInfo.stack);
	threadingObject->set_ctid(spawnInfo.ctid);
	client::WorkerOptions* opts = new client::WorkerOptions();
	opts->set_name((new client::String("Thread "))->concat(spawnInfo.tid));
	client::Worker* worker = new client::Worker(client::URL.createObjectURL(new client::Blob(new client::Array(script))), opts);
	worker->set_onmessage(waitForMessage);
	worker->postMessage(threadingObject);
	workerList->set(spawnInfo.tid, worker);
}

[[cheerp::genericjs]]
void waitForMessage()
{
	while (true)
	{
		QueueMessage message = threadMessagingQueue.receive();
		if (message.type == QueueMessageType::SPAWN_THREAD)
		{
			spawnThreadFromUtility(message.spawnInfo);
			break;
		}
		else if (message.type == QueueMessageType::KILL_THREAD)
		{
			client::Worker* worker = workerList->get(message.tid);
			worker->terminate();
			workerList->delete_(message.tid);
		}
		else if (message.type == QueueMessageType::KILL_ALL_THREADS)
		{
			auto terminateWorker = [](client::Worker* w) {
				w->terminate();
			};
			workerList->forEach(terminateWorker);
			workerList->clear();
			client::self.close();
			break;
		}
	}
}

[[cheerp::genericjs]]
void leak_thread()
{
	client::String* throwObj = new client::String("LeakUtilityThread");
	__builtin_cheerp_throw(throwObj);
}

[[cheerp::genericjs]]
void reschedule()
{
	workerList = new client::Map<int, client::Worker*>();
	client::setTimeout(waitForMessage, 0);
}

[[cheerp::wasm]]
void *utilityRoutine(void *arg)
{
	reschedule();
	leak_thread();
	return NULL;
}

[[cheerp::wasm]]
void spawnUtilityThread()
{
	pthread_t utilityTid;

	pthread_create(&utilityTid, NULL, &utilityRoutine, NULL);
}

[[cheerp::genericjs]]
void startWrapper()
{
	_start();
}

[[cheerp::genericjs]]
void callStart()
{
	// We wrap the entrypoint into a try/catch for the exit exception.
	// This code is a duplication of compileEntryPoint in the CheerpWriter.
	client::EventListener* jsStart = cheerp::Callback(startWrapper);
	client::Object* threadSetupResolve = __builtin_cheerp_get_thread_setup_resolve();
	client::Object* threadSetupReject = __builtin_cheerp_get_thread_setup_reject();
	__asm__("try{%0();%1();}catch(e){if(!(e instanceof CheerpException&&e.isExit&&e.code==0))%2(e);else %1();}" :: "r"(jsStart), "r"(threadSetupResolve), "r"(threadSetupReject));
}

[[cheerp::genericjs]]
void spawnUtility()
{
	spawnUtilityThread();
	// When the utility workers sends a message, continue execution in main thread with the _start function.
	utilityWorker->addEventListener("message", callStart);
}

[[cheerp::genericjs]] [[noreturn]]
void worker_close()
{
	QueueMessage message;
	message.type = QueueMessageType::KILL_THREAD;
	client::ThreadingObject* threadingObject = __builtin_cheerp_get_threading_object();
	message.tid = threadingObject->get_tid();
	threadMessagingQueue.send(message);
	client::self.close();
	client::String* throwObj = new client::String("ThreadExit");
	__builtin_cheerp_throw(throwObj);
}

// NOTE: the following two helpers are needed because the signature of __startThread
// is fixed and shared with CheerpOS, so we get the missing arguments from
// the global threading object
[[cheerp::genericjs]]
unsigned int getTidFromThreadingObject()
{
	client::ThreadingObject* threadingObject = __builtin_cheerp_get_threading_object();
	return threadingObject->get_tid();
}

[[cheerp::genericjs]]
unsigned int getCtidFromThreadingObject()
{
	client::ThreadingObject* threadingObject = __builtin_cheerp_get_threading_object();
	return threadingObject->get_ctid();
}

// This is also defined in cheerp-musl as a weak symbol
[[cheerp::wasm]]
[[cheerp::jsexport]]
void __startThread(unsigned int func, unsigned int arg, unsigned int tp)
{
	// This is the setup for a worker thread.
	// Set the thread pointer
	if (tp != 0)
		__builtin_cheerp_set_thread_pointer(tp);
	// Assign tid
	tid = getTidFromThreadingObject();
	// Assign ctid
	clear_child_tid = reinterpret_cast<int*>(getCtidFromThreadingObject());
	// Call the function passed to pthread_create with the arguments passed
	int(*entry)(void *) = reinterpret_cast<int(*)(void*)>(func);
	void *argument = reinterpret_cast<void *>(arg);
	__syscall_exit(entry(argument));
}

[[cheerp::wasm]]
long WEAK __syscall_clone4(int (*func)(void *), void *stack, int flags, void *arg, void *ptid, void *tls, void *ctid)
{
	static int uniqueThreadId = 2;
	int newThreadId = uniqueThreadId++;
	int *set_tid = 0;
	void *tlsPointer = 0;

	// Assert that only the flags are set that we expect.
	assert(flags & CLONE_VM);
	flags &= ~CLONE_VM;
	assert(flags & CLONE_FS);
	flags &= ~CLONE_FS;
	assert(flags & CLONE_FILES);
	flags &= ~CLONE_FILES;
	assert(flags & CLONE_SIGHAND);
	flags &= ~CLONE_SIGHAND;
	assert(flags & CLONE_THREAD);
	flags &= ~CLONE_THREAD;
	assert(flags & CLONE_SYSVSEM);
	flags &= ~CLONE_SYSVSEM;
	assert(flags & CLONE_DETACHED);
	flags &= ~CLONE_DETACHED;

	if (flags & CLONE_SETTLS)
	{
		flags &= ~CLONE_SETTLS;
		tlsPointer = tls;
	}
	if (flags & CLONE_PARENT_SETTID)
	{
		flags &= ~CLONE_PARENT_SETTID;
		*(int*)ptid = newThreadId;
	}
	if (flags & CLONE_CHILD_CLEARTID)
	{
		flags &= ~CLONE_CHILD_CLEARTID;
		set_tid = (int*)ctid;
	}

	assert(flags == 0);

	startWorkerFunction((unsigned int)func, (unsigned int)arg, (unsigned int)tlsPointer, newThreadId, (unsigned int)stack, (unsigned int)set_tid);
	return newThreadId;
}

[[cheerp::genericjs]]
int getHardwareConcurrency()
{
	return client::navigator.get_hardwareConcurrency();
}

[[cheerp::genericjs]]
void actuallyKillThreads()
{
	QueueMessage message;
	message.type = QueueMessageType::KILL_ALL_THREADS;
	threadMessagingQueue.send(message);
	utilityWorker = nullptr;
}

long __syscall_futex(const volatile void* uaddr, int futex_op, int val, const struct __kernel_old_timespec* timeout, const volatile void* uaddr2, int val3);

} // extern "C"

namespace sys_internal {

[[cheerp::genericjs]] [[noreturn]]
void closeMainThreadAsWorker()
{
	client::self.close();
	client::String* throwObj = new client::String("ExitMainThreadWorker");
	__builtin_cheerp_throw(throwObj);
}

[[cheerp::genericjs]]
bool doesSelfExist()
{
	bool selfExists;
	__asm__("globalThis.self!==undefined" : "=r"(selfExists));
	return selfExists;
}

bool exit_thread()
{
	if (!isBrowserMainThread() && doesSelfExist())
	{
		// If the main thread runs in a Worker, close it.
		if (tid == 1)
			closeMainThreadAsWorker();
		else if (clear_child_tid != nullptr)
		{
			// If clear_child_tid is set, write 0 to the address it points to,
			// and do a FUTEX_WAKE on the address.
			uint32_t *wake_address = reinterpret_cast<uint32_t*>(clear_child_tid);
			*clear_child_tid = 0;
			__syscall_futex(wake_address, FUTEX_WAKE, 1, nullptr, nullptr, 0);
		}
		return true;
	}
	return false;
}

long tkill(pid_t tid, int sig)
{
	// If we receive a SIGCANCEL here, we kill the thread specified. In musl, SIGCANCEL is 33.
	if (sig == 33)
	{
		QueueMessage message;
		message.type = QueueMessageType::KILL_THREAD;
		message.tid = tid;
		threadMessagingQueue.send(message);
	}
	else
		__syscall_exit(EX_OSERR);
	return 0;
}

long exit_group(long code)
{
	killAllThreads();
	__syscall_exit(code);
	return 0;
}

long sched_getaffinity(pid_t pid, int cpusetsize, unsigned long* mask)
{
	// Only a pid of 0 (the current process) is supported.
	assert(pid == 0);

	int amountCores = getHardwareConcurrency();
	unsigned char* set = reinterpret_cast<unsigned char*>(mask);
	for (int i = 0; i < cpusetsize; i++)
	{
		if (amountCores == 0)
			set[i] = 0;
		else if (amountCores >= 8)
		{
			set[i] = 255;
			amountCores -= 8;
		}
		else
		{
			set[i] = (1 << amountCores) - 1;
			amountCores = 0;
		}
	}
	return cpusetsize;
}

long futex(uint32_t* uaddr, int futex_op, uint32_t val, const struct timespec* timeout, uint32_t* uaddr2, uint32_t val3, bool canUseAtomics)
{
	bool isPrivate = futex_op & FUTEX_PRIVATE_FLAG;
	bool isRealTime = futex_op & FUTEX_CLOCK_REALTIME;
	futex_op &= ~FUTEX_PRIVATE_FLAG;
	futex_op &= ~FUTEX_CLOCK_REALTIME;
	(void)isPrivate;
	(void)isRealTime;

	// These ops are currently not implemented, since musl doesn't use them.
	switch (futex_op)
	{
		case FUTEX_FD:
		case FUTEX_WAKE_OP:
		case FUTEX_WAIT_BITSET:
		case FUTEX_WAKE_BITSET:
		case FUTEX_LOCK_PI2:
		case FUTEX_TRYLOCK_PI:
		case FUTEX_CMP_REQUEUE_PI:
		case FUTEX_WAIT_REQUEUE_PI:
			abort();
		default:
			break;
	}

	switch (futex_op)
	{
		case FUTEX_WAKE:
		{
			return wakeThreadsFutex(uaddr, val);
		}
		case FUTEX_WAIT:
		{
			const struct timespec *ts = timeout;
			int64_t timeoutNs = -1;
			if (ts != nullptr)
				timeoutNs = ts->tv_sec * 1000000000 + ts->tv_nsec;

			// If this is the main thread, it's illegal to do a futex wait operation.
			// Instead, we busy wait while checking a special value.
			if (!canUseAtomics)
			{
				// Manually test the value at uaddr against val. If they do not match, return EAGAIN.
				futexSpinLock.lock();
				if (*uaddr != val)
				{
					futexSpinLock.unlock();
					return -EAGAIN;
				}
				mainThreadWaitAddress.store(uaddr);
				if (*uaddr != val)
				{
					mainThreadWaitAddress.store(0);
					futexSpinLock.unlock();
					return -EAGAIN;
				}
				futexSpinLock.unlock();
				int64_t startTime = 0;
				if (timeoutNs != -1)
				{
					struct timespec startTimeStruct;
					clock_gettime(CLOCK_MONOTONIC, &startTimeStruct);
					startTime = startTimeStruct.tv_sec * 1000000000 + startTimeStruct.tv_nsec;
				}
					while (mainThreadWaitAddress.load() != 0)
					{
						if (timeoutNs != -1)
						{
							struct timespec timeNowStruct;
							clock_gettime(CLOCK_MONOTONIC, &timeNowStruct);
							int64_t timeNow = timeNowStruct.tv_sec * 1000000000 + timeNowStruct.tv_nsec;
							if (timeNow - startTime >= timeoutNs)
							{
								// Clear stale waiter state if this wait really timed out.
								bool timedOut = false;
								futexSpinLock.lock();
								if (mainThreadWaitAddress.load() == uaddr)
								{
									mainThreadWaitAddress.store(0);
									timedOut = true;
								}
								futexSpinLock.unlock();
								if (timedOut)
									return -ETIMEDOUT;
							}
						}
					}
				}
			else
			{
				uint32_t ret = cheerp_futex_wait(uaddr, val, timeoutNs);
				if (ret == 1)
					return -EAGAIN; // Value at uaddr did not match val.
				else if (ret == 2)
					return -ETIMEDOUT;
			}
			return 0;
		}
		case FUTEX_REQUEUE:
		case FUTEX_CMP_REQUEUE:
		{
			// NOTE: The requeue operations pass val2 in the timeout argument
			uint32_t val2 = (uint32_t)(uintptr_t)timeout;
			(void)uaddr2;

			if (futex_op == FUTEX_CMP_REQUEUE)
			{
				if (*uaddr != val3)
					return -EAGAIN;
			}

			// We wake up val + val2 threads. The requeued threads are spurious wake-ups.
			uint32_t threadsWokenUp = wakeThreadsFutex(uaddr, val + val2);

			if (futex_op == FUTEX_REQUEUE && threadsWokenUp >= val)
				return val;
			return threadsWokenUp;
		}
		case FUTEX_LOCK_PI:
		{
			// TODO
			abort();
		}
		case FUTEX_UNLOCK_PI:
		{
			// TODO
			abort();
		}
		default:
		{
			abort();
		}
	}
}

} // namespace sys_internal
