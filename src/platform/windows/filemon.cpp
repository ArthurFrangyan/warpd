#include "windows.hpp"
#include <string>
#include <memory>
#include <stdexcept>
#include <algorithm>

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
	if (fh == INVALID_HANDLE_VALUE) {
		throw std::runtime_error("Failed to open file for monitoring: " + path);
	}

	// Use RAII for file handle
	struct FileHandle {
		HANDLE handle;
		FileHandle(HANDLE h) : handle(h) {}
		~FileHandle() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
		HANDLE get() const { return handle; }
	};
	
	FileHandle file_handle(fh);
	
	if (!GetFileTime(file_handle.get(), NULL, NULL, &time)) {
		throw std::runtime_error("Failed to get file time for: " + path);
	}

	return (uint64_t)time.dwHighDateTime << 32 | time.dwLowDateTime;
}

static DWORD WINAPI mon_thread(void *arg)
{
	try {
		std::unique_ptr<mon_thread_args> args(static_cast<mon_thread_args*>(arg));
		std::string dir = dirname(args->path);

		/* Monitor the parent directory. */
		HANDLE mon = FindFirstChangeNotificationA(dir.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE);

		if (mon == INVALID_HANDLE_VALUE) {
			throw std::runtime_error("Failed to create file change notification for: " + dir);
		}

		// Use RAII for handle
		struct MonitorHandle {
			HANDLE handle;
			MonitorHandle(HANDLE h) : handle(h) {}
			~MonitorHandle() { if (handle != INVALID_HANDLE_VALUE) FindCloseChangeNotification(handle); }
			HANDLE get() const { return handle; }
		};
		
		MonitorHandle monitor_handle(mon);

		uint64_t last_time = mtime(args->path);

		while (true) {
			uint64_t time;

			if (WaitForSingleObject(monitor_handle.get(), INFINITE) != WAIT_OBJECT_0) {
				throw std::runtime_error("WaitForSingleObject failed in file monitor");
			}
			
			if (!FindNextChangeNotification(monitor_handle.get())) {
				throw std::runtime_error("FindNextChangeNotification failed");
			}

			Sleep(100); /* Ugly hack to accommodate editors (e.g vim) which unlink the file before recreating it. */
			
			try {
				time = mtime(args->path);
			} catch (const std::exception& e) {
				// File might not exist temporarily, continue monitoring
				OutputDebugStringA(("File monitor warning: " + std::string(e.what()) + "\n").c_str());
				continue;
			}

			if (last_time != time)
				PostThreadMessage(args->ptid, WM_FILE_UPDATED, 0, 0);

			last_time = time;
		}
	} catch (const std::exception& e) {
		OutputDebugStringA(("File monitor error: " + std::string(e.what()) + "\n").c_str());
		return 1;
	}
}

/*
 * Monitors the supplied path and posts WM_FILE_UPDATED to
 * the calling thread's message queue if the file is modified.
 */

extern "C" void wn_monitor_file(const char *path)
{
	try {
		if (!path) {
			throw std::runtime_error("Path cannot be null");
		}
		
		auto args = std::make_unique<mon_thread_args>();
		
		char full_path[MAX_PATH];
		int ret = GetFullPathNameA(path, MAX_PATH, full_path, NULL);
		if (ret == 0 || ret >= MAX_PATH) {
			throw std::runtime_error("Failed to get full path for: " + std::string(path));
		}

		args->path = full_path;
		args->ptid = GetCurrentThreadId();

		HANDLE thread_handle = CreateThread(0, 0, mon_thread, args.release(), 0, NULL);
		if (!thread_handle) {
			throw std::runtime_error("Failed to create file monitor thread");
		}
		
		// We don't need to keep the handle, the thread will clean up after itself
		CloseHandle(thread_handle);
	} catch (const std::exception& e) {
		OutputDebugStringA(("Error in wn_monitor_file: " + std::string(e.what()) + "\n").c_str());
	}
}
