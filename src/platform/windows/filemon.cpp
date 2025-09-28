#include "windows.hpp"
#include <string>
#include <memory>

struct mon_thread_args {
	std::string path;
	DWORD ptid;
};

static std::string dirname(const std::string& path)
{
	size_t last_sep = path.find_last_of('\\');
	if (last_sep != std::string::npos) {
		return path.substr(0, last_sep);
	}
	return path;
}

static uint64_t mtime(const std::string& path)
{
	FILETIME time;
	HANDLE fh = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	assert(fh != INVALID_HANDLE_VALUE);

	GetFileTime(fh, NULL, NULL, &time);

	CloseHandle(fh);

	return (uint64_t)time.dwHighDateTime << 32 | time.dwLowDateTime;
}

static DWORD WINAPI mon_thread(void *arg)
{
	std::unique_ptr<mon_thread_args> args(static_cast<mon_thread_args*>(arg));
	std::string dir = dirname(args->path);

	/* Monitor the parent directory. */
	HANDLE mon = FindFirstChangeNotificationA(dir.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE);

	assert(mon != INVALID_HANDLE_VALUE);

	uint64_t last_time = mtime(args->path);

	while (true) {
		uint64_t time;

		assert(WaitForSingleObject(mon, INFINITE) == WAIT_OBJECT_0);
		FindNextChangeNotification(mon);

		Sleep(100); /* Ugly hack to accommodate editors (e.g vim) which unlink the file before recreating it. */
		time = mtime(args->path);

		if (last_time != time)
			PostThreadMessage(args->ptid, WM_FILE_UPDATED, 0, 0);

		last_time = time;
	}
}

/*
 * Monitors the supplied path and posts WM_FILE_UPDATED to
 * the calling thread's message queue if the file is modified.
 */

extern "C" void wn_monitor_file(const char *path)
{
	auto args = std::make_unique<mon_thread_args>();
	
	char full_path[MAX_PATH];
	int ret = GetFullPathNameA(path, MAX_PATH, full_path, NULL);
	assert(ret > 0);

	args->path = full_path;
	args->ptid = GetCurrentThreadId();

	CreateThread(0, 0, mon_thread, args.release(), 0, NULL);
}
