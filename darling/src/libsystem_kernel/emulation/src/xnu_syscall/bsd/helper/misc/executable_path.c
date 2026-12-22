#include <darling/emulation/xnu_syscall/bsd/helper/misc/executable_path.h>

#include <stdint.h>
#include <string.h>

#include <darling/emulation/xnu_syscall/bsd/impl/unistd/getpid.h>
#include <darlingserver/rpc.h>

int executable_path(int pid, char* path, unsigned long size)
{
	// Most calls are about the caller itself (libxpc and others check their own code signature). mldr sets the path
	// before the program runs and a forked child keeps it, so it is asked for once.
	static char own[1024];
	static uint64_t own_size; // with the terminator, set last; 0: not known yet
	static int filling;

	const int self = pid == sys_getpid();
	const uint64_t known = self ? __atomic_load_n(&own_size, __ATOMIC_ACQUIRE) : 0;
	if (known > 0 && known <= size) {
		memcpy(path, own, known);
		return 0;
	}

	uint64_t length = 0;
	int rv = dserver_rpc_get_executable_path(pid, path, size, &length);
	if (rv != 0)
		return rv;
	path[size - 1] = '\0';
	if (self && length > 0 && length < size && length < sizeof(own) && !__atomic_exchange_n(&filling, 1, __ATOMIC_RELAXED)) {
		memcpy(own, path, length + 1);
		__atomic_store_n(&own_size, length + 1, __ATOMIC_RELEASE);
	}
	return 0;
}
