#include "system.hpp"
#include <WebView2.h>
#include <shlwapi.h>
#include <wrl.h>
#include <condition_variable>
#include <deque>
#include <functional>
#include <thread>

namespace ubl::win {
namespace {
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
constexpr UINT wake = WM_APP + 1;
constexpr UINT finish = WM_APP + 2;
constexpr UINT close_failed = WM_APP + 3;
// Retain the previous origin solely to preserve existing local UI preferences.
constexpr std::wstring_view origin = L"http://tauri.localhost/";
struct Asset { std::wstring_view path; int id; std::wstring_view mime; };
constexpr Asset assets[] = {
#include "assets.inc"
};

class Workers {
    std::mutex lock;
    std::condition_variable changed;
    std::deque<std::function<void()>> queue;
    bool exiting = false;
    std::vector<std::jthread> threads;
public:
    Workers() {
        for (int i = 0; i < 8; ++i) {
            threads.emplace_back([this] {
                auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                for (;;) {
                    std::unique_lock guard(lock);
                    changed.wait(guard, [this]{ return exiting || !queue.empty(); });
                    if (exiting && queue.empty()) break;
                    auto work = std::move(queue.front());
                    queue.pop_front();
                    guard.unlock();
                    work();
                }
                if (SUCCEEDED(com)) CoUninitialize();
            });
        }
    }
    void push(std::function<void()> work) {
        { std::lock_guard guard(lock); queue.push_back(std::move(work)); }
        changed.notify_one();
    }
    ~Workers() {
        { std::lock_guard guard(lock); exiting = true; }
        changed.notify_all();
    }
};

struct CoText {
    LPWSTR value = nullptr;
    ~CoText() { CoTaskMemFree(value); }
    std::wstring_view view() const { return value ? value : L""; }
};
struct Host {
    explicit Host(bool test) : smoke(test) {}
    HWND hwnd{};
    const bool smoke;
    bool closing = false;
    bool session_started = false;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> browser;
    std::mutex messages;
    std::deque<std::wstring> results;
    std::string problem;
    Workers workers;

    void resize() {
        RECT client{};
        if (controller && GetClientRect(hwnd, &client)) controller->put_Bounds(client);
    }
    void failed(HRESULT hr) {
        if (!smoke) error("无法启动 USBLink 界面，请检查 Microsoft Edge WebView2 运行时。错误码 " + std::to_string(hr));
        PostMessageW(hwnd, finish, 1, 0);
    }
    void close() {
        if (closing) return;
        closing = true;
        if (!session_started || smoke) { PostMessageW(hwnd, finish, smoke ? 1 : 0, 0); return; }
        workers.push([this] {
            try {
                close_session();
                PostMessageW(hwnd, finish, 0, 0);
            } catch (const std::exception& e) {
                { std::lock_guard guard(messages); problem = e.what(); }
                PostMessageW(hwnd, close_failed, 0, 0);
            }
        });
    }
    void flush() {
        std::deque<std::wstring> batch;
        { std::lock_guard guard(messages); batch.swap(results); }
        for (auto& text : batch) browser->PostWebMessageAsJson(text.c_str());
    }
    HRESULT receive(ICoreWebView2WebMessageReceivedEventArgs* args) {
        CoText source, body;
        if (FAILED(args->get_Source(&source.value)) || source.view() != origin ||
            FAILED(args->get_WebMessageAsJson(&body.value)) || body.view().size() > 1024*1024) return S_OK;
        auto data = Json::parse(utf8(body.view()), nullptr, false);
        if (!data.is_object() || !data["id"].is_string() || !data["command"].is_string() || !data["args"].is_object())
            return S_OK;
        auto command = data["command"].get<std::string>();
        if (smoke) {
            // Isolated renderer check: the page must actually issue a native request.
            if (command == "get_sharing_session") PostMessageW(hwnd, finish, 0, 0);
            return S_OK;
        }
        if (closing) {
            auto rejected = Json{{"id",data["id"]},{"error","正在退出 USBLink"}}.dump();
            return browser->PostWebMessageAsJson(wide(rejected).c_str());
        }
        workers.push([this, command, data=std::move(data)] {
            Json reply{{"id",data.at("id")}};
            try { reply["result"] = dispatch(command, data.at("args")); }
            catch (const Json::exception&) { reply["error"] = "组件数据格式异常，请刷新后重试"; }
            catch (const std::exception& e) { reply["error"] = e.what(); }
            auto payload = wide(reply.dump(-1, ' ', false, Json::error_handler_t::replace));
            { std::lock_guard guard(messages); results.push_back(std::move(payload)); }
            PostMessageW(hwnd, wake, 0, 0);
        });
        return S_OK;
    }
    HRESULT resource(ICoreWebView2WebResourceRequestedEventArgs* args) {
        ComPtr<ICoreWebView2WebResourceRequest> request;
        CoText uri;
        if (FAILED(args->get_Request(&request)) || FAILED(request->get_Uri(&uri.value))) return E_FAIL;
        ComPtr<IStream> stream;
        std::wstring headers = L"Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
            L"Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'\r\n";
        if (uri.view().starts_with(origin)) {
            auto path = uri.view().substr(origin.size());
            if (path.empty()) path = L"index.html";
            for (auto& page : assets) if (page.path == path) {
                auto resource = FindResourceW(nullptr, MAKEINTRESOURCEW(page.id), RT_RCDATA);
                auto bytes = resource ? LoadResource(nullptr, resource) : nullptr;
                if (!bytes) return E_FAIL;
                stream.Attach(SHCreateMemStream(static_cast<const BYTE*>(LockResource(bytes)), SizeofResource(nullptr, resource)));
                headers += L"Content-Type: ";
                headers += page.mime;
                break;
            }
        }
        ComPtr<ICoreWebView2WebResourceResponse> response;
        auto hr = environment->CreateWebResourceResponse(stream.Get(), stream ? 200 : 404,
            stream ? L"OK" : L"Not Found", headers.c_str(), &response);
        if (FAILED(hr)) return hr;
        return args->put_Response(response.Get());
    }
    HRESULT bind() {
        ComPtr<ICoreWebView2Settings> settings;
        if (FAILED(controller->get_CoreWebView2(&browser)) || FAILED(browser->get_Settings(&settings))) return E_FAIL;
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_IsWebMessageEnabled(TRUE);
        settings->put_AreHostObjectsAllowed(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
        EventRegistrationToken token{};
        if (FAILED(browser->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL)) ||
            FAILED(browser->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                [this](auto*, auto* args) { return resource(args); }).Get(), &token)) ||
            FAILED(browser->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
                [](auto*, auto* args) -> HRESULT {
                    CoText url;
                    if (FAILED(args->get_Uri(&url.value)) || url.view() != origin) args->put_Cancel(TRUE);
                    return S_OK;
                }).Get(), &token)) ||
            FAILED(browser->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                [](auto*, auto* args) { return args->put_Handled(TRUE); }).Get(), &token)) ||
            FAILED(browser->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                [this](auto*, auto* args) -> HRESULT { return receive(args); }).Get(), &token))) return E_FAIL;
        resize();
        controller->put_IsVisible(TRUE);
        auto hr = browser->Navigate(origin.data());
        if (SUCCEEDED(hr) && !smoke) {
            session_started = true;
            workers.push([]{ prepare_session(); });
        }
        return hr;
    }
    void start(const Path& profile) {
        auto created = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
                if (FAILED(result) || !env) { failed(result); return S_OK; }
                environment = env;
                auto hr = env->CreateCoreWebView2Controller(hwnd,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                    [this](HRESULT code, ICoreWebView2Controller* view) -> HRESULT {
                        if (FAILED(code) || !view) { failed(code); return S_OK; }
                        controller = view;
                        HRESULT bound = bind();
                        if (FAILED(bound)) failed(bound);
                        return S_OK;
                    }).Get());
                if (FAILED(hr)) failed(hr);
                return S_OK;
            });
        auto hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, profile.c_str(), nullptr, created.Get());
        if (FAILED(hr)) failed(hr);
    }
};

LRESULT CALLBACK receive_window(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto host = static_cast<Host*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        host->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(host));
    }
    auto host = reinterpret_cast<Host*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!host) return DefWindowProcW(hwnd,message,w,l);
    switch (message) {
    case WM_SIZE: host->resize(); return 0;
    case WM_SETFOCUS:
        if (host->controller) host->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return 0;
    case WM_MOVE:
        if (host->controller) host->controller->NotifyParentWindowPositionChanged();
        break;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(l);
        auto dpi = GetDpiForWindow(hwnd);
        info->ptMinTrackSize = {MulDiv(820,dpi,96), MulDiv(600,dpi,96)};
        return 0;
    }
    case WM_DPICHANGED: {
        RECT r = *reinterpret_cast<RECT*>(l);
        SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
        return 0;
    }
    case wake: host->flush(); return 0;
    case WM_CLOSE: host->close(); return 0;
    case close_failed: {
        host->closing = false;
        std::string problem;
        { std::lock_guard guard(host->messages); problem.swap(host->problem); }
        error(problem);
        return 0;
    }
    case WM_TIMER:
        if (!host->smoke) break;
        w = 2;
        [[fallthrough]];
    case finish:
        if (host->controller) host->controller->Close();
        DestroyWindow(hwnd);
        PostQuitMessage(int(w));
        return 0;
    }
    return DefWindowProcW(hwnd,message,w,l);
}
}

int window(HINSTANCE module, bool smoke) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Host host(smoke);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = module;
    wc.lpfnWndProc = receive_window;
    wc.hIcon = LoadIconW(module, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = L"USBLinkWindow";
    if (!RegisterClassExW(&wc)) fail("注册窗口失败");
    RECT area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    int width = std::min<int>(area.right-area.left, MulDiv(1180,GetDpiForSystem(),96));
    int height = std::min<int>(area.bottom-area.top, MulDiv(760,GetDpiForSystem(),96));
    auto hwnd = CreateWindowExW(0,wc.lpszClassName,L"USBLink",WS_OVERLAPPEDWINDOW,
        (area.right+area.left-width)/2, (area.bottom+area.top-height)/2, width,height,
        nullptr,nullptr,module,&host);
    if (!hwnd) fail("打开 USBLink 窗口失败");
    if (smoke) SetTimer(hwnd, 1, 20000, nullptr);
    else ShowWindow(hwnd, SW_SHOW);
    auto profile = smoke ? std::filesystem::temp_directory_path() / (L"webview-" + guid())
                         : app_root().parent_path() / L"dev.cinit.usblink";
    host.start(profile);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return int(msg.wParam);
}
}
