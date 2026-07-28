// IPSwitch - IP Switch Tool

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <string>

#include "resource.h"
#include "network.h"

static const wchar_t CLASS_NAME[] = L"IPSwitchWndClass";
static const wchar_t WINDOW_TITLE[] = L"IP切换工具";
static const int WINDOW_W = 420;
static const int WINDOW_H = 340;

#define TIMER_CLEAR_TIP    1
#define TIP_DURATION_MS    4000
#define WM_SWITCH_DONE     (WM_USER + 100)

static HWND g_hBtnFace = nullptr;
static HWND g_hBtnDoor = nullptr;
static HWND g_hStatus  = nullptr;
static HWND g_hTip     = nullptr;
static HWND g_hAdminHint = nullptr;
static AdapterInfo g_adapter = {};
static bool g_adapterValid = false;
static bool g_switching = false;
static bool g_isAdmin = false;
static int g_tipColorFlag = -1;

struct SwitchDoneInfo {
    bool success;
    std::wstring message;
};

static bool isRunningAsAdmin()
{
    BOOL elevated = FALSE;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;

    TOKEN_ELEVATION elevation = {};
    DWORD size = 0;
    if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size))
        elevated = elevation.TokenIsElevated;

    CloseHandle(token);
    return elevated != FALSE;
}

static bool relaunchAsAdmin()
{
    wchar_t exePath[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH))
        return false;

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exePath;
    sei.nShow = SW_SHOW;

    if (!ShellExecuteExW(&sei))
        return false;

    if (sei.hProcess)
        CloseHandle(sei.hProcess);

    return true;
}

static std::wstring shortenTip(const std::wstring& text, size_t maxLen = 120)
{
    const size_t lineEnd = text.find(L'\n');
    std::wstring first = (lineEnd == std::wstring::npos) ? text : text.substr(0, lineEnd);
    if (first.size() <= maxLen)
        return first;
    return first.substr(0, maxLen - 3) + L"...";
}

static void updateAdminHint()
{
    if (!g_hAdminHint)
        return;

    SetWindowTextW(g_hAdminHint,
        g_isAdmin ? L"提示: 已以管理员权限运行" : L"警告: 未以管理员运行，切换会失败");
    InvalidateRect(g_hAdminHint, nullptr, TRUE);
}

static void setTipText(int colorFlag, const std::wstring& text)
{
    if (!g_hTip)
        return;

    HWND hwndMain = GetParent(g_hTip);
    KillTimer(hwndMain, TIMER_CLEAR_TIP);

    g_tipColorFlag = colorFlag;
    SetWindowTextW(g_hTip, shortenTip(text).c_str());
    InvalidateRect(g_hTip, nullptr, TRUE);
    UpdateWindow(g_hTip);

    if (colorFlag >= 0)
        SetTimer(hwndMain, TIMER_CLEAR_TIP, TIP_DURATION_MS, nullptr);
}

static void clearTipText()
{
    setTipText(-1, L"");
}

static void refreshStatus()
{
    for (int attempt = 0; attempt < 3; ++attempt) {
        g_adapterValid = detectAdapter(g_adapter);
        if (g_adapterValid || attempt == 2)
            break;
        Sleep(300);
    }

    if (!g_adapterValid) {
        SetWindowTextW(g_hStatus, L"当前: 未检测到以太网网卡");
        EnableWindow(g_hBtnFace, FALSE);
        EnableWindow(g_hBtnDoor, FALSE);
        return;
    }

    EnableWindow(g_hBtnFace, TRUE);
    EnableWindow(g_hBtnDoor, TRUE);

    std::wstring text;
    if (g_adapter.isDhcpEnabled) {
        text = L"当前: 自动获取IP";
    } else {
        text = L"当前: 静态IP ";
        if (!g_adapter.ipv4Address.empty()) {
            text += std::wstring(g_adapter.ipv4Address.begin(), g_adapter.ipv4Address.end());
        } else {
            text += L"(无地址)";
        }
    }

    if (!g_adapter.friendlyName.empty()) {
        text += L" (";
        text += g_adapter.friendlyName;
        text += L")";
    }

    SetWindowTextW(g_hStatus, text.c_str());
    InvalidateRect(g_hStatus, nullptr, TRUE);
}

static void showTip(bool success, const std::wstring& msg)
{
    setTipText(success ? 1 : 0, msg);
}

struct WorkerParams {
    bool toStatic;
    AdapterInfo adapter;
    HWND hwndNotify;
};

static DWORD WINAPI workerThread(LPVOID param)
{
    auto* p = static_cast<WorkerParams*>(param);

    SwitchResult result = p->toStatic ? switchToStatic(p->adapter) : switchToDhcp(p->adapter);

    auto* info = new SwitchDoneInfo();
    info->success = result.success;
    info->message = result.message;

    PostMessageW(p->hwndNotify, WM_SWITCH_DONE, 0, reinterpret_cast<LPARAM>(info));

    delete p;
    return 0;
}

static void startSwitch(bool toStatic)
{
    if (!g_adapterValid || g_switching)
        return;

    if (!g_isAdmin) {
        showTip(false, L"请以管理员身份运行后再切换");
        return;
    }

    g_switching = true;

    SetWindowTextW(g_hBtnFace, toStatic ? L"切换中..." : L"人脸识别");
    SetWindowTextW(g_hBtnDoor, toStatic ? L"车间二楼门禁" : L"切换中...");
    EnableWindow(g_hBtnFace, FALSE);
    EnableWindow(g_hBtnDoor, FALSE);

    setTipText(2, toStatic ? L"正在切换为人脸识别模式..." : L"正在切换为自动获取IP...");

    auto* p = new WorkerParams();
    p->toStatic = toStatic;
    p->adapter = g_adapter;
    p->hwndNotify = GetParent(g_hBtnFace);

    HANDLE hThread = CreateThread(nullptr, 0, workerThread, p, 0, nullptr);
    if (hThread) {
        CloseHandle(hThread);
    } else {
        delete p;
        g_switching = false;
        SetWindowTextW(g_hBtnFace, L"人脸识别");
        SetWindowTextW(g_hBtnDoor, L"车间二楼门禁");
        EnableWindow(g_hBtnFace, TRUE);
        EnableWindow(g_hBtnDoor, TRUE);
        showTip(false, L"切换失败：无法启动后台任务");
    }
}

static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {

    case WM_CREATE: {
        const HINSTANCE hInst = reinterpret_cast<LPCREATESTRUCTW>(lParam)->hInstance;
        const HFONT hFont = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

        g_hStatus = CreateWindowW(L"STATIC", L"正在检测...",
            WS_VISIBLE | WS_CHILD | SS_CENTER,
            20, 20, WINDOW_W - 40, 22,
            hwnd, reinterpret_cast<HMENU>(IDC_STATIC_STATUS), hInst, nullptr);
        SendMessageW(g_hStatus, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);

        g_hBtnFace = CreateWindowW(L"BUTTON", L"人脸识别",
            WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
            30, 58, 170, 56,
            hwnd, reinterpret_cast<HMENU>(IDC_BTN_FACE), hInst, nullptr);
        SendMessageW(g_hBtnFace, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);

        g_hBtnDoor = CreateWindowW(L"BUTTON", L"车间二楼门禁",
            WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
            220, 58, 170, 56,
            hwnd, reinterpret_cast<HMENU>(IDC_BTN_DOOR), hInst, nullptr);
        SendMessageW(g_hBtnDoor, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);

        g_hTip = CreateWindowW(L"STATIC", L"",
            WS_VISIBLE | WS_CHILD | SS_LEFT | SS_NOPREFIX,
            16, 128, WINDOW_W - 32, 56,
            hwnd, reinterpret_cast<HMENU>(IDC_STATIC_TIP), hInst, nullptr);
        SendMessageW(g_hTip, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);

        g_hAdminHint = CreateWindowW(L"STATIC", L"提示: 需要管理员权限运行",
            WS_VISIBLE | WS_CHILD | SS_CENTER,
            20, 200, WINDOW_W - 40, 20,
            hwnd, nullptr, hInst, nullptr);
        SendMessageW(g_hAdminHint, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);

        updateAdminHint();
        refreshStatus();
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BTN_FACE:
            startSwitch(true);
            return 0;
        case IDC_BTN_DOOR:
            startSwitch(false);
            return 0;
        }
        break;

    case WM_SWITCH_DONE: {
        auto* info = reinterpret_cast<SwitchDoneInfo*>(lParam);

        g_switching = false;
        showTip(info->success, info->message);

        if (!info->success) {
            MessageBoxW(hwnd, info->message.c_str(), L"IP切换失败", MB_ICONERROR | MB_OK);
        }

        SetWindowTextW(g_hBtnFace, L"人脸识别");
        SetWindowTextW(g_hBtnDoor, L"车间二楼门禁");
        EnableWindow(g_hBtnFace, TRUE);
        EnableWindow(g_hBtnDoor, TRUE);

        Sleep(800);
        refreshStatus();

        delete info;
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_CLEAR_TIP) {
            KillTimer(hwnd, TIMER_CLEAR_TIP);
            clearTipText();
        }
        return 0;

    case WM_CTLCOLORSTATIC: {
        const HWND ctrl = reinterpret_cast<HWND>(lParam);
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkMode(hdc, OPAQUE);
        SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));

        if (ctrl == g_hTip) {
            if (g_tipColorFlag == 1) {
                SetTextColor(hdc, RGB(0, 130, 0));
            } else if (g_tipColorFlag == 0) {
                SetTextColor(hdc, RGB(200, 0, 0));
            } else {
                SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
            }
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }

        if (ctrl == g_hAdminHint && !g_isAdmin) {
            SetTextColor(hdc, RGB(200, 0, 0));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }

        SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(_In_ HINSTANCE hInst, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    g_isAdmin = isRunningAsAdmin();

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = wndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = CLASS_NAME;
    wc.hIcon         = LoadIconW(nullptr, IDI_APPLICATION);

    if (!RegisterClassExW(&wc))
        return 1;

    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    const int x = (screenW - WINDOW_W) / 2;
    const int y = (screenH - WINDOW_H) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST,
        CLASS_NAME,
        WINDOW_TITLE,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, WINDOW_W, WINDOW_H,
        nullptr, nullptr, hInst, nullptr
    );

    if (!hwnd)
        return 1;

    if (!g_isAdmin) {
        const int choice = MessageBoxW(
            nullptr,
            L"修改 IP 需要管理员权限。\n\n是否现在以管理员身份重新启动？",
            WINDOW_TITLE,
            MB_ICONQUESTION | MB_YESNO
        );

        if (choice == IDYES && relaunchAsAdmin())
            return 0;

        MessageBoxW(
            nullptr,
            L"未获取管理员权限，切换 IP 时会提示「拒绝访问」。\n\n建议关闭程序后，右键 IPSwitch.exe → 以管理员身份运行。",
            WINDOW_TITLE,
            MB_ICONWARNING | MB_OK
        );
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return static_cast<int>(msg.wParam);
}
