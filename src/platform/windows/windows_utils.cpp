#include "windows_utils.hpp"
#include <sstream>

namespace warpd {
namespace windows {

std::string utf8_encode(const wchar_t* wstr) {
    if (!wstr) return "";
    
    int len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    
    std::string result(len - 1, '\0'); // -1 to exclude null terminator
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, result.data(), len, nullptr, nullptr);
    return result;
}

std::wstring utf8_decode(const char* str) {
    if (!str) return L"";
    
    int len = MultiByteToWideChar(CP_UTF8, 0, str, -1, nullptr, 0);
    if (len <= 0) return L"";
    
    std::wstring result(len - 1, L'\0'); // -1 to exclude null terminator
    MultiByteToWideChar(CP_UTF8, 0, str, -1, result.data(), len);
    return result;
}

std::string get_error_message(DWORD error_code) {
    LPSTR buffer = nullptr;
    DWORD size = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error_code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&buffer), 0, nullptr
    );
    
    std::string message;
    if (size > 0 && buffer) {
        message = buffer;
        LocalFree(buffer);
    } else {
        std::ostringstream oss;
        oss << "Error code: " << error_code;
        message = oss.str();
    }
    
    return message;
}

// Safe Windows API wrappers
HANDLE SafeAPI::CreateMutexSafe(LPSECURITY_ATTRIBUTES lpMutexAttributes, BOOL bInitialOwner, LPCSTR lpName) {
    HANDLE handle = CreateMutexA(lpMutexAttributes, bInitialOwner, lpName);
    if (!handle) {
        throw std::runtime_error("CreateMutex failed: " + get_error_message());
    }
    return handle;
}

HANDLE SafeAPI::CreateEventSafe(LPSECURITY_ATTRIBUTES lpEventAttributes, BOOL bManualReset, BOOL bInitialState, LPCSTR lpName) {
    HANDLE handle = CreateEventA(lpEventAttributes, bManualReset, bInitialState, lpName);
    if (!handle) {
        throw std::runtime_error("CreateEvent failed: " + get_error_message());
    }
    return handle;
}

HANDLE SafeAPI::CreateThreadSafe(LPSECURITY_ATTRIBUTES lpThreadAttributes, SIZE_T dwStackSize, LPTHREAD_START_ROUTINE lpStartAddress, LPVOID lpParameter, DWORD dwCreationFlags, LPDWORD lpThreadId) {
    HANDLE handle = CreateThread(lpThreadAttributes, dwStackSize, lpStartAddress, lpParameter, dwCreationFlags, lpThreadId);
    if (!handle) {
        throw std::runtime_error("CreateThread failed: " + get_error_message());
    }
    return handle;
}

HHOOK SafeAPI::SetWindowsHookExSafe(int idHook, HOOKPROC lpfn, HINSTANCE hMod, DWORD dwThreadId) {
    HHOOK hook = SetWindowsHookEx(idHook, lpfn, hMod, dwThreadId);
    if (!hook) {
        throw std::runtime_error("SetWindowsHookEx failed: " + get_error_message());
    }
    return hook;
}

BOOL SafeAPI::UnhookWindowsHookExSafe(HHOOK hhk) {
    if (!UnhookWindowsHookEx(hhk)) {
        throw std::runtime_error("UnhookWindowsHookEx failed: " + get_error_message());
    }
    return TRUE;
}

} // namespace windows
} // namespace warpd
