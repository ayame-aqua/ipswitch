#include "network.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <comdef.h>
#include <Wbemidl.h>

#include <cstdio>
#include <string>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "wbemuuid.lib")

static bool waitForTargetState(int ifIndex, bool wantStatic, int maxAttempts = 5);

static std::wstring ansiToWide(const std::string& text)
{
    if (text.empty())
        return {};

    const int len = MultiByteToWideChar(CP_ACP, 0, text.c_str(), -1, nullptr, 0);
    if (len <= 0)
        return {};

    std::wstring result(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text.c_str(), -1, &result[0], len);
    return result;
}

static std::wstring trimWide(const std::wstring& text)
{
    size_t start = 0;
    while (start < text.size() && iswspace(text[start]))
        ++start;

    size_t end = text.size();
    while (end > start && iswspace(text[end - 1]))
        --end;

    return text.substr(start, end - start);
}

static std::wstring firstLine(const std::wstring& text)
{
    const size_t pos = text.find_first_of(L"\r\n");
    if (pos == std::wstring::npos)
        return text;
    return trimWide(text.substr(0, pos));
}

static bool isVirtualAdapter(const std::wstring& description)
{
    std::wstring lower = description;
    for (auto& c : lower)
        c = towlower(c);

    return lower.find(L"hyper-v") != std::wstring::npos ||
           lower.find(L"vmware") != std::wstring::npos ||
           lower.find(L"virtualbox") != std::wstring::npos ||
           lower.find(L"virtual") != std::wstring::npos;
}

static bool isPriorityAdapterName(const std::wstring& name)
{
    std::wstring lower = name;
    for (auto& c : lower)
        c = towlower(c);

    return lower.find(L"ethernet") != std::wstring::npos ||
           name.find(L"以太网") != std::wstring::npos;
}

static bool isBenignNetshMessage(const std::wstring& text)
{
    if (text.empty())
        return false;

    return text.find(L"已经启用") != std::wstring::npos ||
           text.find(L"已经存在") != std::wstring::npos ||
           text.find(L"已在此接口上启用") != std::wstring::npos ||
           text.find(L"已启用") != std::wstring::npos ||
           text.find(L"无需更改") != std::wstring::npos ||
           text.find(L"already enabled") != std::wstring::npos ||
           text.find(L"already exists") != std::wstring::npos ||
           text.find(L"no changes") != std::wstring::npos;
}

static bool isElevationError(const std::wstring& text)
{
    return text.find(L"提升") != std::wstring::npos ||
           text.find(L"管理员") != std::wstring::npos ||
           text.find(L"elevation") != std::wstring::npos ||
           text.find(L"administrator") != std::wstring::npos ||
           text.find(L"elevated") != std::wstring::npos;
}

static bool isAccessDeniedError(const std::wstring& text)
{
    return text.find(L"拒绝访问") != std::wstring::npos ||
           text.find(L"Access is denied") != std::wstring::npos ||
           text.find(L"access denied") != std::wstring::npos;
}

static NetshRunInfo g_lastNetshRun = {};

const NetshRunInfo& getLastNetshRunInfo()
{
    return g_lastNetshRun;
}

static void recordRun(const std::wstring& command, const std::wstring& stage,
                      std::uint32_t win32Error, int exitCode, const std::string& output = {})
{
    g_lastNetshRun = {};
    g_lastNetshRun.command = command;
    g_lastNetshRun.stage = stage;
    g_lastNetshRun.win32Error = win32Error;
    g_lastNetshRun.exitCode = exitCode;
    g_lastNetshRun.output = output;
}

static std::wstring formatWin32Error(DWORD err)
{
    if (err == 0)
        return L"";

    wchar_t* buf = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD len = FormatMessageW(flags, nullptr, err, 0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    if (len == 0 || !buf)
        return L"错误码 " + std::to_wstring(err);

    std::wstring msg(buf, len);
    LocalFree(buf);
    return trimWide(msg);
}

static std::wstring formatHresultError(HRESULT hr)
{
    wchar_t* buf = nullptr;
    const DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        static_cast<DWORD>(hr),
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buf),
        0,
        nullptr
    );
    if (len == 0 || !buf)
        return L"HRESULT 0x" + ([](HRESULT value) {
            wchar_t hex[16] = {};
            swprintf(hex, 16, L"%08X", static_cast<unsigned>(value));
            return std::wstring(hex);
        })(hr);

    std::wstring msg(buf, len);
    LocalFree(buf);
    return trimWide(msg);
}

static std::wstring securitySoftwareHint()
{
    return L"\n\n若界面已显示「已以管理员权限运行」，可能是 360 等安全软件拦截了网络修改。\n"
           L"请将 IPSwitch.exe 加入信任区，或暂时关闭实时防护后重试。";
}

static std::wstring formatSwitchError(const std::string& output, int exitCode, const wchar_t* fallback)
{
    if (exitCode == -1) {
        std::wstring msg = L"切换失败：无法执行网络配置命令";
        if (!g_lastNetshRun.stage.empty())
            msg += L"\n阶段：" + g_lastNetshRun.stage;
        if (g_lastNetshRun.win32Error != 0)
            msg += L"\nWin32：" + formatWin32Error(g_lastNetshRun.win32Error) +
                   L" (" + std::to_wstring(g_lastNetshRun.win32Error) + L")";
        if (!g_lastNetshRun.command.empty())
            msg += L"\n命令：" + g_lastNetshRun.command;
        if (g_lastNetshRun.win32Error == ERROR_ACCESS_DENIED)
            msg += securitySoftwareHint();
        return msg;
    }

    const std::wstring wOutput = firstLine(trimWide(ansiToWide(output)));
    if (wOutput.empty()) {
        std::wstring msg = fallback;
        msg += L" (exit=" + std::to_wstring(exitCode) + L")";
        if (!g_lastNetshRun.command.empty())
            msg += L"\n命令：" + g_lastNetshRun.command;
        return msg;
    }

    if (isElevationError(wOutput) || isAccessDeniedError(wOutput)) {
        std::wstring msg = L"切换失败：权限不足\n" + wOutput;
        msg += securitySoftwareHint();
        return msg;
    }

    std::wstring msg = L"切换失败：" + wOutput;
    msg += L" (exit=" + std::to_wstring(exitCode) + L")";
    if (!g_lastNetshRun.command.empty())
        msg += L"\n命令：" + g_lastNetshRun.command;
    return msg;
}

static bool isWmiSuccess(int returnValue)
{
    return returnValue == 0 || returnValue == 1;
}

static std::wstring formatWmiError(const std::wstring& method, HRESULT hr, int returnValue)
{
    std::wstring msg = L"切换失败：WMI " + method + L" 调用失败";
    if (FAILED(hr)) {
        msg += L"\n" + formatHresultError(hr);
        if (hr == WBEM_E_ACCESS_DENIED || hr == E_ACCESSDENIED)
            msg += securitySoftwareHint();
    } else {
        msg += L"\nReturnValue=" + std::to_wstring(returnValue);
        if (returnValue == 2)
            msg += securitySoftwareHint();
    }
    if (!g_lastNetshRun.command.empty())
        msg += L"\n命令：" + g_lastNetshRun.command;
    return msg;
}

struct WmiSession {
    IWbemLocator* locator = nullptr;
    IWbemServices* services = nullptr;
    bool comInitialized = false;
};

static bool openWmiSession(WmiSession& session)
{
    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hrInit))
        session.comInitialized = true;
    else if (hrInit != RPC_E_CHANGED_MODE)
        return false;

    CoInitializeSecurity(
        nullptr,
        -1,
        nullptr,
        nullptr,
        RPC_C_AUTHN_LEVEL_DEFAULT,
        RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr,
        EOAC_NONE,
        nullptr
    );

    HRESULT hr = CoCreateInstance(
        CLSID_WbemLocator,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IWbemLocator,
        reinterpret_cast<void**>(&session.locator)
    );
    if (FAILED(hr))
        return false;

    hr = session.locator->ConnectServer(
        _bstr_t(L"ROOT\\CIMV2"),
        nullptr,
        nullptr,
        0,
        NULL,
        0,
        0,
        &session.services
    );
    if (FAILED(hr))
        return false;

    hr = CoSetProxyBlanket(
        session.services,
        RPC_C_AUTHN_WINNT,
        RPC_C_AUTHZ_NONE,
        nullptr,
        RPC_C_AUTHN_LEVEL_CALL,
        RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr,
        EOAC_NONE
    );
    return SUCCEEDED(hr);
}

static void closeWmiSession(WmiSession& session)
{
    if (session.services) {
        session.services->Release();
        session.services = nullptr;
    }
    if (session.locator) {
        session.locator->Release();
        session.locator = nullptr;
    }
    if (session.comInitialized)
        CoUninitialize();
}

static HRESULT variantSetStringArray(VARIANT& var, const wchar_t* value)
{
    VariantInit(&var);

    SAFEARRAYBOUND bound = { 1, 0 };
    SAFEARRAY* psa = SafeArrayCreate(VT_BSTR, 1, &bound);
    if (!psa)
        return E_OUTOFMEMORY;

    BSTR bstr = SysAllocString(value);
    LONG index = 0;
    const HRESULT hr = SafeArrayPutElement(psa, &index, bstr);
    SysFreeString(bstr);
    if (FAILED(hr)) {
        SafeArrayDestroy(psa);
        return hr;
    }

    var.vt = VT_ARRAY | VT_BSTR;
    var.parray = psa;
    return S_OK;
}

static HRESULT wmiInvokeMethod(
    IWbemServices* services,
    int ifIndex,
    const wchar_t* methodName,
    IWbemClassObject* inParams,
    int& returnValue
)
{
    returnValue = -1;

    const std::wstring query =
        L"SELECT * FROM Win32_NetworkAdapterConfiguration WHERE InterfaceIndex=" +
        std::to_wstring(ifIndex) + L" AND IPEnabled=TRUE";

    IEnumWbemClassObject* enumerator = nullptr;
    HRESULT hr = services->ExecQuery(
        _bstr_t(L"WQL"),
        _bstr_t(query.c_str()),
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
        nullptr,
        &enumerator
    );
    if (FAILED(hr))
        return hr;

    IWbemClassObject* config = nullptr;
    ULONG count = 0;
    hr = enumerator->Next(WBEM_INFINITE, 1, &config, &count);
    enumerator->Release();
    if (FAILED(hr))
        return hr;
    if (count == 0 || !config)
        return WBEM_E_NOT_FOUND;

    VARIANT pathVar;
    VariantInit(&pathVar);
    hr = config->Get(L"__PATH", 0, &pathVar, nullptr, nullptr);
    if (FAILED(hr)) {
        config->Release();
        return hr;
    }

    IWbemClassObject* outParams = nullptr;
    hr = services->ExecMethod(
        pathVar.bstrVal,
        _bstr_t(methodName),
        0,
        nullptr,
        inParams,
        &outParams,
        nullptr
    );

    VariantClear(&pathVar);
    config->Release();

    if (FAILED(hr))
        return hr;

    if (outParams) {
        VARIANT retVar;
        VariantInit(&retVar);
        if (SUCCEEDED(outParams->Get(L"ReturnValue", 0, &retVar, nullptr, nullptr)) &&
            retVar.vt == VT_I4) {
            returnValue = retVar.lVal;
        }
        VariantClear(&retVar);
        outParams->Release();
    }

    return S_OK;
}

static HRESULT wmiCreateInParams(
    IWbemServices* services,
    const wchar_t* methodName,
    IWbemClassObject** inParams
)
{
    *inParams = nullptr;

    IWbemClassObject* classObject = nullptr;
    HRESULT hr = services->GetObject(
        _bstr_t(L"Win32_NetworkAdapterConfiguration"),
        0,
        nullptr,
        &classObject,
        nullptr
    );
    if (FAILED(hr))
        return hr;

    IWbemClassObject* inParamsDefinition = nullptr;
    hr = classObject->GetMethod(_bstr_t(methodName), 0, &inParamsDefinition, nullptr);
    classObject->Release();
    if (FAILED(hr))
        return hr;

    if (!inParamsDefinition)
        return WBEM_E_NOT_FOUND;

    hr = inParamsDefinition->SpawnInstance(0, inParams);
    inParamsDefinition->Release();
    return hr;
}

static SwitchResult wmiSwitchToStatic(int ifIndex)
{
    recordRun(L"WMI EnableStatic", L"Begin", 0, -999);

    WmiSession session;
    SwitchResult result = {};
    if (!openWmiSession(session)) {
        recordRun(L"WMI EnableStatic", L"CoInitialize", 0, -1);
        result.success = false;
        result.message = L"切换失败：无法初始化 WMI";
        return result;
    }

    IWbemClassObject* inParams = nullptr;
    HRESULT hr = wmiCreateInParams(session.services, L"EnableStatic", &inParams);
    if (FAILED(hr)) {
        recordRun(L"WMI EnableStatic", L"GetMethod", static_cast<std::uint32_t>(hr), -1);
        closeWmiSession(session);
        result.success = false;
        result.message = formatWmiError(L"EnableStatic", hr, -1);
        return result;
    }

    VARIANT ipVar;
    VARIANT maskVar;
    hr = variantSetStringArray(ipVar, L"192.168.199.100");
    if (SUCCEEDED(hr))
        hr = variantSetStringArray(maskVar, L"255.255.0.0");
    if (SUCCEEDED(hr))
        hr = inParams->Put(L"IPAddress", 0, &ipVar, 0);
    if (SUCCEEDED(hr))
        hr = inParams->Put(L"SubnetMask", 0, &maskVar, 0);

    VariantClear(&ipVar);
    VariantClear(&maskVar);

    if (FAILED(hr)) {
        inParams->Release();
        closeWmiSession(session);
        recordRun(L"WMI EnableStatic", L"SetParams", static_cast<std::uint32_t>(hr), -1);
        result.success = false;
        result.message = formatWmiError(L"EnableStatic", hr, -1);
        return result;
    }

    int returnValue = -1;
    hr = wmiInvokeMethod(session.services, ifIndex, L"EnableStatic", inParams, returnValue);
    inParams->Release();
    closeWmiSession(session);

    recordRun(L"WMI EnableStatic", L"ExecMethod", static_cast<std::uint32_t>(hr), returnValue);

    if (SUCCEEDED(hr) && isWmiSuccess(returnValue)) {
        result.success = true;
        result.message = L"已切换为人脸识别模式";
    } else if (waitForTargetState(ifIndex, true)) {
        result.success = true;
        result.message = L"已切换为人脸识别模式";
    } else {
        result.success = false;
        result.message = formatWmiError(L"EnableStatic", hr, returnValue);
    }
    return result;
}

static SwitchResult wmiSwitchToDhcp(int ifIndex)
{
    recordRun(L"WMI EnableDHCP", L"Begin", 0, -999);

    WmiSession session;
    SwitchResult result = {};
    if (!openWmiSession(session)) {
        recordRun(L"WMI EnableDHCP", L"CoInitialize", 0, -1);
        result.success = false;
        result.message = L"切换失败：无法初始化 WMI";
        return result;
    }

    int returnValue = -1;
    HRESULT hr = wmiInvokeMethod(session.services, ifIndex, L"EnableDHCP", nullptr, returnValue);
    recordRun(L"WMI EnableDHCP", L"ExecMethod", static_cast<std::uint32_t>(hr), returnValue);

    if (FAILED(hr) || !isWmiSuccess(returnValue)) {
        if (waitForTargetState(ifIndex, false)) {
            closeWmiSession(session);
            result.success = true;
            result.message = L"已切换为自动获取IP";
            return result;
        }
        closeWmiSession(session);
        result.success = false;
        result.message = formatWmiError(L"EnableDHCP", hr, returnValue);
        return result;
    }

    IWbemClassObject* dnsParams = nullptr;
    hr = wmiCreateInParams(session.services, L"SetDNSServerSearchOrder", &dnsParams);
    if (SUCCEEDED(hr) && dnsParams) {
        VARIANT dnsVar;
        VariantInit(&dnsVar);
        dnsVar.vt = VT_NULL;
        dnsParams->Put(L"DNSServerSearchOrder", 0, &dnsVar, 0);

        int dnsReturn = -1;
        const HRESULT dnsHr = wmiInvokeMethod(
            session.services,
            ifIndex,
            L"SetDNSServerSearchOrder",
            dnsParams,
            dnsReturn
        );
        dnsParams->Release();
        recordRun(L"WMI SetDNSServerSearchOrder", L"ExecMethod",
                  static_cast<std::uint32_t>(dnsHr), dnsReturn);

        if (FAILED(dnsHr) || (!isWmiSuccess(dnsReturn) && dnsReturn != 0)) {
            closeWmiSession(session);
            result.success = false;
            result.message = formatWmiError(L"SetDNSServerSearchOrder", dnsHr, dnsReturn);
            return result;
        }
    }

    closeWmiSession(session);
    result.success = true;
    result.message = L"已切换为自动获取IP";
    return result;
}

bool detectAdapter(AdapterInfo& info)
{
    ULONG bufLen = 0;
    const ULONG flags = GAA_FLAG_INCLUDE_PREFIX;

    ULONG ret = GetAdaptersAddresses(AF_INET, flags, nullptr, nullptr, &bufLen);
    if (ret != ERROR_BUFFER_OVERFLOW && ret != ERROR_SUCCESS)
        return false;

    std::vector<BYTE> buffer(bufLen);
    auto addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());

    ret = GetAdaptersAddresses(AF_INET, flags, nullptr, addrs, &bufLen);
    if (ret != ERROR_SUCCESS)
        return false;

    PIP_ADAPTER_ADDRESSES priorityMatch = nullptr;
    PIP_ADAPTER_ADDRESSES firstMatch = nullptr;

    for (auto a = addrs; a; a = a->Next) {
        if (a->IfType != IF_TYPE_ETHERNET_CSMACD)
            continue;
        if (a->OperStatus != IfOperStatusUp)
            continue;

        const std::wstring desc(a->Description ? a->Description : L"");
        if (isVirtualAdapter(desc))
            continue;

        if (!firstMatch)
            firstMatch = a;

        const std::wstring name(a->FriendlyName ? a->FriendlyName : L"");
        if (isPriorityAdapterName(name) && !priorityMatch)
            priorityMatch = a;
    }

    const auto chosen = priorityMatch ? priorityMatch : firstMatch;
    if (!chosen)
        return false;

    info.ifIndex = static_cast<int>(chosen->IfIndex);
    info.friendlyName = chosen->FriendlyName ? chosen->FriendlyName : L"";
    info.isDhcpEnabled = (chosen->Flags & IP_ADAPTER_DHCP_ENABLED) != 0;

    info.ipv4Address.clear();
    for (auto ua = chosen->FirstUnicastAddress; ua; ua = ua->Next) {
        if (ua->Address.lpSockaddr->sa_family != AF_INET)
            continue;

        const auto sa4 = reinterpret_cast<sockaddr_in*>(ua->Address.lpSockaddr);
        char ipStr[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &sa4->sin_addr, ipStr, sizeof(ipStr));
        info.ipv4Address = ipStr;
        break;
    }

    return true;
}

static bool isTargetStatic(const AdapterInfo& info)
{
    return !info.isDhcpEnabled && info.ipv4Address == "192.168.199.100";
}

static bool isTargetDhcp(const AdapterInfo& info)
{
    return info.isDhcpEnabled;
}

static bool waitForTargetState(int ifIndex, bool wantStatic, int maxAttempts)
{
    for (int i = 0; i < maxAttempts; ++i) {
        if (i > 0)
            Sleep(400);

        AdapterInfo info;
        if (!detectAdapter(info) || info.ifIndex != ifIndex)
            continue;

        if (wantStatic ? isTargetStatic(info) : isTargetDhcp(info))
            return true;
    }
    return false;
}

int runNetsh(const std::wstring& args, std::string& output, int timeoutMs)
{
    recordRun(L"netsh interface " + args, L"Begin", 0, -999);

    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hReadPipe = nullptr;
    HANDLE hWritePipe = nullptr;
    if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0)) {
        recordRun(L"netsh interface " + args, L"CreatePipe",
                  static_cast<std::uint32_t>(GetLastError()), -1);
        return -1;
    }

    SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNullIn = CreateFileW(
        L"NUL",
        GENERIC_READ,
        FILE_SHARE_READ,
        &sa,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (hNullIn == INVALID_HANDLE_VALUE) {
        recordRun(L"netsh interface " + args, L"CreateFile(NUL)",
                  static_cast<std::uint32_t>(GetLastError()), -1);
        CloseHandle(hReadPipe);
        CloseHandle(hWritePipe);
        return -1;
    }

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hNullIn;
    si.hStdOutput = hWritePipe;
    si.hStdError = hWritePipe;

    PROCESS_INFORMATION pi = {};

    std::wstring cmdLine = L"\"C:\\Windows\\System32\\netsh.exe\" interface ";
    cmdLine += args;

    std::vector<WCHAR> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    const BOOL created = CreateProcessW(
        L"C:\\Windows\\System32\\netsh.exe",
        mutableCmd.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi
    );

    CloseHandle(hWritePipe);
    CloseHandle(hNullIn);

    if (!created) {
        recordRun(L"netsh interface " + args, L"CreateProcess",
                  static_cast<std::uint32_t>(GetLastError()), -1);
        CloseHandle(hReadPipe);
        return -1;
    }

    output.clear();
    char buf[512];
    DWORD bytesRead = 0;

    for (;;) {
        const DWORD waitMs = 100;
        const DWORD waitResult = WaitForSingleObject(pi.hProcess, waitMs);

        while (ReadFile(hReadPipe, buf, sizeof(buf) - 1, &bytesRead, nullptr) && bytesRead > 0) {
            buf[bytesRead] = '\0';
            output += buf;
            bytesRead = 0;
        }

        if (waitResult != WAIT_TIMEOUT)
            break;

        if (timeoutMs > 0) {
            timeoutMs -= static_cast<int>(waitMs);
            if (timeoutMs <= 0) {
                recordRun(L"netsh interface " + args, L"WaitTimeout", 0, 1, output);
                TerminateProcess(pi.hProcess, 1);
                CloseHandle(hReadPipe);
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
                return 1;
            }
        }
    }

    while (ReadFile(hReadPipe, buf, sizeof(buf) - 1, &bytesRead, nullptr) && bytesRead > 0) {
        buf[bytesRead] = '\0';
        output += buf;
    }

    CloseHandle(hReadPipe);

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    recordRun(L"netsh interface " + args, L"Done", 0, static_cast<int>(exitCode), output);
    return static_cast<int>(exitCode);
}

static int runNetshWithAdapter(const std::wstring& commandPrefix,
                               const std::wstring& commandSuffix,
                               const AdapterInfo& adapter,
                               std::string& output)
{
    std::wstring args = commandPrefix;
    args += L"name=";
    args += std::to_wstring(adapter.ifIndex);
    args += commandSuffix;
    return runNetsh(args, output, 10000);
}

SwitchResult switchToStatic(const AdapterInfo& adapter)
{
    SwitchResult result = wmiSwitchToStatic(adapter.ifIndex);
    if (result.success)
        return result;

    std::string output;
    const int exitCode = runNetshWithAdapter(
        L"ipv4 set address ",
        L" source=static address=192.168.199.100 mask=255.255.0.0",
        adapter,
        output
    );

    const std::wstring wOutput = trimWide(ansiToWide(output));
    if (exitCode == 0 || isBenignNetshMessage(wOutput) || waitForTargetState(adapter.ifIndex, true)) {
        result.success = true;
        result.message = L"已切换为人脸识别模式";
    } else {
        result.success = false;
        result.message = formatSwitchError(output, exitCode, L"切换失败：设置静态 IP 失败");
    }
    return result;
}

SwitchResult switchToDhcp(const AdapterInfo& adapter)
{
    SwitchResult result = wmiSwitchToDhcp(adapter.ifIndex);
    if (result.success)
        return result;

    std::string addrOutput;
    const int addrExit = runNetshWithAdapter(
        L"ipv4 set address ",
        L" source=dhcp",
        adapter,
        addrOutput
    );

    const std::wstring addrMsg = trimWide(ansiToWide(addrOutput));
    if (addrExit != 0 && !isBenignNetshMessage(addrMsg) && !waitForTargetState(adapter.ifIndex, false)) {
        result.success = false;
        result.message = formatSwitchError(addrOutput, addrExit, L"切换失败：设置 DHCP 地址失败");
        return result;
    }

    if (waitForTargetState(adapter.ifIndex, false, 1)) {
        result.success = true;
        result.message = L"已切换为自动获取IP";
        return result;
    }

    std::string dnsOutput;
    const int dnsExit = runNetshWithAdapter(
        L"ipv4 set dns ",
        L" source=dhcp",
        adapter,
        dnsOutput
    );

    const std::wstring dnsMsg = trimWide(ansiToWide(dnsOutput));
    if (dnsExit != 0 && !isBenignNetshMessage(dnsMsg) && !waitForTargetState(adapter.ifIndex, false)) {
        result.success = false;
        result.message = formatSwitchError(dnsOutput, dnsExit, L"切换失败：设置 DNS 失败");
        return result;
    }

    result.success = true;
    result.message = L"已切换为自动获取IP";
    return result;
}
