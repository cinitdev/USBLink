#pragma once
#include "core.hpp"
#include <utility>

namespace ubl::win {
class Handle {
    HANDLE h_ = nullptr;
public:
    explicit Handle(HANDLE h = nullptr) : h_(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : h_(std::exchange(other.h_, nullptr)) {}
    ~Handle() { reset(); }
    HANDLE get() const { return h_; }
    explicit operator bool() const { return h_ && h_ != INVALID_HANDLE_VALUE; }
    void reset(HANDLE h = nullptr) {
        if (*this) CloseHandle(h_);
        h_ = h;
    }
};
[[noreturn]] void fail(std::string_view what, DWORD code = GetLastError());
Path program();
std::wstring quote(std::wstring_view arg);
std::wstring guid();
void error(std::string_view message);
Handle instance();
int elevated(const Path& task);
int install_cleanup(bool silent);
bool matches_legacy(std::wstring command, std::wstring expected);
Json dispatch(const std::string& command, const Json& args);
int window(HINSTANCE instance, bool smoke);
}
