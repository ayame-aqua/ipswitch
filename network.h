#ifndef NETWORK_H
#define NETWORK_H

#include <cstdint>
#include <string>

struct AdapterInfo {
    int ifIndex;
    std::wstring friendlyName;
    bool isDhcpEnabled;
    std::string ipv4Address;
};

struct SwitchResult {
    bool success;
    std::wstring message;
};

struct NetshRunInfo {
    int exitCode = -999;
    std::uint32_t win32Error = 0;
    std::wstring stage;
    std::wstring command;
    std::string output;
};

bool detectAdapter(AdapterInfo& info);
SwitchResult switchToStatic(const AdapterInfo& adapter);
SwitchResult switchToDhcp(const AdapterInfo& adapter);
int runNetsh(const std::wstring& args, std::string& output, int timeoutMs = 10000);
const NetshRunInfo& getLastNetshRunInfo();

#endif // NETWORK_H
