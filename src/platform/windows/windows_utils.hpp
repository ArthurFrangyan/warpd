#ifndef _WINDOWS_UTILS_HPP
#define _WINDOWS_UTILS_HPP

#include <windows.h>
#include <memory>
#include <string>
#include <stdexcept>
#include <vector>

namespace warpd {
namespace windows {

// RAII wrapper for Windows handles
class HandleWrapper {
public:
    explicit HandleWrapper(HANDLE handle = nullptr) : handle_(handle) {}
    ~HandleWrapper() { 
        if (handle_ && handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
    }
    
    HANDLE get() const { return handle_; }
    HANDLE release() { 
        HANDLE h = handle_; 
        handle_ = nullptr; 
        return h; 
    }
    
    bool valid() const { return handle_ && handle_ != INVALID_HANDLE_VALUE; }
    
    HandleWrapper(const HandleWrapper&) = delete;
    HandleWrapper& operator=(const HandleWrapper&) = delete;
    
    HandleWrapper(HandleWrapper&& other) noexcept : handle_(other.handle_) { 
        other.handle_ = nullptr; 
    }
    
    HandleWrapper& operator=(HandleWrapper&& other) noexcept {
        if (this != &other) {
            if (handle_ && handle_ != INVALID_HANDLE_VALUE) {
                CloseHandle(handle_);
            }
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }
    
private:
    HANDLE handle_;
};

// RAII wrapper for GDI objects
class GDIObjectWrapper {
public:
    explicit GDIObjectWrapper(HGDIOBJ obj = nullptr) : obj_(obj) {}
    ~GDIObjectWrapper() { 
        if (obj_) {
            DeleteObject(obj_);
        }
    }
    
    HGDIOBJ get() const { return obj_; }
    HGDIOBJ release() { 
        HGDIOBJ obj = obj_; 
        obj_ = nullptr; 
        return obj; 
    }
    
    bool valid() const { return obj_ != nullptr; }
    
    GDIObjectWrapper(const GDIObjectWrapper&) = delete;
    GDIObjectWrapper& operator=(const GDIObjectWrapper&) = delete;
    
    GDIObjectWrapper(GDIObjectWrapper&& other) noexcept : obj_(other.obj_) { 
        other.obj_ = nullptr; 
    }
    
    GDIObjectWrapper& operator=(GDIObjectWrapper&& other) noexcept {
        if (this != &other) {
            if (obj_) {
                DeleteObject(obj_);
            }
            obj_ = other.obj_;
            other.obj_ = nullptr;
        }
        return *this;
    }
    
private:
    HGDIOBJ obj_;
};

// Utility functions
std::string utf8_encode(const wchar_t* wstr);
std::wstring utf8_decode(const char* str);
std::string get_error_message(DWORD error_code = GetLastError());

// Safe Windows API wrappers
class SafeAPI {
public:
    static HANDLE CreateMutexSafe(LPSECURITY_ATTRIBUTES lpMutexAttributes, BOOL bInitialOwner, LPCSTR lpName);
    static HANDLE CreateEventSafe(LPSECURITY_ATTRIBUTES lpEventAttributes, BOOL bManualReset, BOOL bInitialState, LPCSTR lpName);
    static HANDLE CreateThreadSafe(LPSECURITY_ATTRIBUTES lpThreadAttributes, SIZE_T dwStackSize, LPTHREAD_START_ROUTINE lpStartAddress, LPVOID lpParameter, DWORD dwCreationFlags, LPDWORD lpThreadId);
    static HHOOK SetWindowsHookExSafe(int idHook, HOOKPROC lpfn, HINSTANCE hMod, DWORD dwThreadId);
    static BOOL UnhookWindowsHookExSafe(HHOOK hhk);
};

} // namespace windows
} // namespace warpd

#endif // _WINDOWS_UTILS_HPP
