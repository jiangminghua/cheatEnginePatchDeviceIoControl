#include <windows.h>
#include <string>
#include <cstdarg>
#include <cstdio>
#include <cstdint>
#include <vector>
#include <cwctype>
#include <cwchar>
#include <winsvc.h>
#include <winioctl.h>

#ifndef IOCTL_UNKNOWN_BASE
#define IOCTL_UNKNOWN_BASE FILE_DEVICE_UNKNOWN
#endif

#define IOCTL_CE_GETVERSION						CTL_CODE(IOCTL_UNKNOWN_BASE, 0x0816, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)


extern "C" DWORD WINAPI AsmThreadEntry(LPVOID lpParam);

static HMODULE g_hModule = nullptr;

static std::wstring BuildLogPath()
{
    wchar_t modulePath[MAX_PATH] = {0};
    DWORD len = GetModuleFileNameW(g_hModule, modulePath, MAX_PATH);
    std::wstring path(modulePath, len);

    size_t pos = path.find_last_of(L"\\/");
    if (pos != std::wstring::npos)
    {
        path.erase(pos + 1);
    }
    else
    {
        path.assign(L".\\");
    }

    path += L"CEDriverLog.txt";
    return path;
}

static void WriteLog(const wchar_t* fmt, ...)
{
    std::wstring logPath = BuildLogPath();

    FILE* file = nullptr;
    if (_wfopen_s(&file, logPath.c_str(), L"a+, ccs=UTF-8") != 0 || file == nullptr)
    {
        return;
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    fwprintf(file, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] ",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    va_list args;
    va_start(args, fmt);
    vfwprintf(file, fmt, args);
    va_end(args);

    fputwc(L'\n', file);
    fclose(file);
}

static std::wstring Trim(const std::wstring& input)
{
    size_t start = 0;
    while (start < input.size() && iswspace(input[start]))
    {
        ++start;
    }
    size_t end = input.size();
    while (end > start && iswspace(input[end - 1]))
    {
        --end;
    }
    return input.substr(start, end - start);
}

static void StripNewline(std::wstring& line)
{
    while (!line.empty() && (line.back() == L'\n' || line.back() == L'\r'))
    {
        line.pop_back();
    }
}

static bool StartsWith(const std::wstring& value, const std::wstring& prefix)
{
    return value.rfind(prefix, 0) == 0;
}

static std::wstring UnescapeRegString(const std::wstring& input)
{
    std::wstring output;
    output.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i)
    {
        if (input[i] == L'\\' && i + 1 < input.size())
        {
            wchar_t next = input[i + 1];
            if (next == L'\\' || next == L'"')
            {
                output.push_back(next);
                ++i;
                continue;
            }
        }
        output.push_back(input[i]);
    }
    return output;
}

static bool ParseHexBytes(const std::wstring& input, std::vector<BYTE>& outBytes)
{
    size_t pos = 0;
    while (pos < input.size())
    {
        size_t comma = input.find(L',', pos);
        std::wstring token = input.substr(pos, comma == std::wstring::npos ? std::wstring::npos : comma - pos);
        token = Trim(token);
        if (!token.empty())
        {
            wchar_t* endPtr = nullptr;
            unsigned long value = wcstoul(token.c_str(), &endPtr, 16);
            if (endPtr == nullptr || endPtr == token.c_str())
            {
                return false;
            }
            outBytes.push_back(static_cast<BYTE>(value & 0xFF));
        }
        if (comma == std::wstring::npos)
        {
            break;
        }
        pos = comma + 1;
    }
    return true;
}

static std::wstring BuildDriverImagePath()
{
    wchar_t exePath[MAX_PATH] = {0};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH)
    {
        return std::wstring();
    }

    std::wstring path(exePath, len);
    size_t pos = path.find_last_of(L"\\/");
    if (pos != std::wstring::npos)
    {
        path.erase(pos + 1);
    }
    else
    {
        path.clear();
    }

    path += L"dbk64.sys";

    std::wstring imagePath = L"\\??\\";
    imagePath += path;
    return imagePath;
}

static bool InstallDriverServiceFromEmbeddedData()
{
    const wchar_t* serviceName = L"CEDRIVER73";
    const wchar_t* displayName = L"CEDRIVER73";
    std::wstring imagePath = BuildDriverImagePath();
    const wchar_t* valueA = L"\\Device\\CEDRIVER73";
    const wchar_t* valueB = L"\\DosDevices\\CEDRIVER73";
    const wchar_t* valueC = L"\\BaseNamedObjects\\DBKProcList60";
    const wchar_t* valueD = L"\\BaseNamedObjects\\DBKThreadList60";

    if (imagePath.empty())
    {
        WriteLog(L"Failed to build driver image path from current executable.");
        return false;
    }

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!scm)
    {
        WriteLog(L"OpenSCManager failed. GetLastError=%lu", GetLastError());
        return false;
    }

    SC_HANDLE service = CreateServiceW(scm,
                                       serviceName,
                                       displayName,
                                       SERVICE_CHANGE_CONFIG | READ_CONTROL,
                                       SERVICE_KERNEL_DRIVER,
                                       SERVICE_DEMAND_START,
                                       SERVICE_ERROR_NORMAL,
                                       imagePath.c_str(),
                                       nullptr,
                                       nullptr,
                                       nullptr,
                                       nullptr,
                                       nullptr);

    if (service == nullptr)
    {
        DWORD err = GetLastError();
        if (err == ERROR_SERVICE_EXISTS)
        {
            service = OpenServiceW(scm, serviceName, SERVICE_CHANGE_CONFIG | READ_CONTROL);
            if (!service)
            {
                WriteLog(L"OpenService failed for %ls. GetLastError=%lu", serviceName, GetLastError());
                CloseServiceHandle(scm);
                return false;
            }

            if (!ChangeServiceConfigW(service,
                                      SERVICE_KERNEL_DRIVER,
                                      SERVICE_DEMAND_START,
                                      SERVICE_ERROR_NORMAL,
                                      imagePath.c_str(),
                                      nullptr,
                                      nullptr,
                                      nullptr,
                                      nullptr,
                                      nullptr,
                                      displayName))
            {
                WriteLog(L"ChangeServiceConfig failed. GetLastError=%lu", GetLastError());
            }
        }
        else
        {
            WriteLog(L"CreateService failed. GetLastError=%lu", err);
            CloseServiceHandle(scm);
            return false;
        }
    }

    HKEY key = nullptr;
    LONG res = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                             L"SYSTEM\\CurrentControlSet\\Services\\CEDRIVER73",
                             0,
                             KEY_SET_VALUE,
                             &key);
    if (res == ERROR_SUCCESS)
    {
        auto setValue = [&](const wchar_t* name, const wchar_t* data)
        {
            RegSetValueExW(key,
                           name,
                           0,
                           REG_SZ,
                           reinterpret_cast<const BYTE*>(data),
                           static_cast<DWORD>((wcslen(data) + 1) * sizeof(wchar_t)));
        };

        setValue(L"A", valueA);
        setValue(L"B", valueB);
        setValue(L"C", valueC);
        setValue(L"D", valueD);
        RegCloseKey(key);
    }
    else
    {
        WriteLog(L"RegOpenKeyEx failed for service key. Error=%ld", res);
    }

    if (service)
    {
        CloseServiceHandle(service);
    }
    CloseServiceHandle(scm);
    return true;
}

static bool ImportRegFileFromEmbeddedData()
{
    static const wchar_t* kRegLines[] = {
        L"Windows Registry Editor Version 5.00",
        L"",
        L"[HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Services\\CEDRIVER73]",
        L"\"Type\"=dword:00000001",
        L"\"Start\"=dword:00000003",
        L"\"ErrorControl\"=dword:00000001",
        L"\"ImagePath\"=hex(2):5c,00,3f,00,3f,00,5c,00,44,00,3a,00,5c,00,67,00,6f,00,6e,00,67,00,6a,00,75,00,5c,00,43,00,68,00,65,00,61,00,74,00,20,00,45,00,6e,00,67,00,69,00,6e,00,65,00,20,00,37,00,2e,00,35,00,5c,00,64,00,62,00,6b,00,36,00,34,00,2e,00,73,00,79,00,73,00,00,00",
        L"\"DisplayName\"=\"CEDRIVER73\"",
        L"\"A\"=\"\\\\Device\\\\CEDRIVER73\"",
        L"\"B\"=\"\\\\DosDevices\\\\CEDRIVER73\"",
        L"\"C\"=\"\\\\BaseNamedObjects\\\\DBKProcList60\"",
        L"\"D\"=\"\\\\BaseNamedObjects\\\\DBKThreadList60\""
    };

    HKEY currentKey = nullptr;
    bool success = true;

    for (size_t i = 0; i < sizeof(kRegLines) / sizeof(kRegLines[0]); ++i)
    {
        std::wstring line(kRegLines[i]);
        StripNewline(line);
        line = Trim(line);
        if (line.empty() || line[0] == L';')
        {
            continue;
        }
        if (StartsWith(line, L"Windows Registry Editor"))
        {
            continue;
        }

        if (line.front() == L'[')
        {
            size_t end = line.find(L']');
            if (end == std::wstring::npos)
            {
                continue;
            }

            if (currentKey != nullptr)
            {
                RegCloseKey(currentKey);
                currentKey = nullptr;
            }

            std::wstring keyPath = line.substr(1, end - 1);
            HKEY root = nullptr;
            std::wstring subKey;

            if (StartsWith(keyPath, L"HKEY_LOCAL_MACHINE\\"))
            {
                root = HKEY_LOCAL_MACHINE;
                subKey = keyPath.substr(wcslen(L"HKEY_LOCAL_MACHINE\\"));
            }
            else if (StartsWith(keyPath, L"HKEY_CURRENT_USER\\"))
            {
                root = HKEY_CURRENT_USER;
                subKey = keyPath.substr(wcslen(L"HKEY_CURRENT_USER\\"));
            }
            else if (StartsWith(keyPath, L"HKEY_CLASSES_ROOT\\"))
            {
                root = HKEY_CLASSES_ROOT;
                subKey = keyPath.substr(wcslen(L"HKEY_CLASSES_ROOT\\"));
            }
            else if (StartsWith(keyPath, L"HKEY_USERS\\"))
            {
                root = HKEY_USERS;
                subKey = keyPath.substr(wcslen(L"HKEY_USERS\\"));
            }
            else if (StartsWith(keyPath, L"HKEY_CURRENT_CONFIG\\"))
            {
                root = HKEY_CURRENT_CONFIG;
                subKey = keyPath.substr(wcslen(L"HKEY_CURRENT_CONFIG\\"));
            }
            else
            {
                WriteLog(L"Unsupported root in reg file: %ls", keyPath.c_str());
                success = false;
                continue;
            }

            LONG res = RegCreateKeyExW(root,
                                       subKey.c_str(),
                                       0,
                                       nullptr,
                                       REG_OPTION_NON_VOLATILE,
                                       KEY_SET_VALUE,
                                       nullptr,
                                       &currentKey,
                                       nullptr);
            if (res != ERROR_SUCCESS)
            {
                WriteLog(L"RegCreateKeyEx failed for %ls. Error=%ld", keyPath.c_str(), res);
                currentKey = nullptr;
                success = false;
            }
            continue;
        }

        if (line.front() != L'"' && line.front() != L'@')
        {
            continue;
        }

        if (currentKey == nullptr)
        {
            success = false;
            continue;
        }

        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos)
        {
            continue;
        }

        std::wstring valueName;
        if (line.front() == L'@')
        {
            valueName.clear();
        }
        else
        {
            size_t endQuote = line.find(L'"', 1);
            if (endQuote == std::wstring::npos || endQuote > eq)
            {
                continue;
            }
            valueName = line.substr(1, endQuote - 1);
        }

        std::wstring valuePart = Trim(line.substr(eq + 1));

        if (StartsWith(valuePart, L"dword:"))
        {
            std::wstring num = valuePart.substr(6);
            DWORD value = static_cast<DWORD>(wcstoul(num.c_str(), nullptr, 16));
            LONG res = RegSetValueExW(currentKey,
                                      valueName.c_str(),
                                      0,
                                      REG_DWORD,
                                      reinterpret_cast<const BYTE*>(&value),
                                      sizeof(value));
            if (res != ERROR_SUCCESS)
            {
                WriteLog(L"RegSetValueEx failed (dword) for %ls. Error=%ld", valueName.c_str(), res);
                success = false;
            }
            continue;
        }

        if (StartsWith(valuePart, L"hex(2):"))
        {
            std::wstring hexData = valuePart.substr(7);
            bool continueLine = !hexData.empty() && hexData.back() == L'\\';
            if (continueLine)
            {
                hexData.pop_back();
            }

            while (continueLine && i + 1 < sizeof(kRegLines) / sizeof(kRegLines[0]))
            {
                ++i;
                std::wstring nextLine(kRegLines[i]);
                StripNewline(nextLine);
                nextLine = Trim(nextLine);
                continueLine = !nextLine.empty() && nextLine.back() == L'\\';
                if (continueLine)
                {
                    nextLine.pop_back();
                }
                if (!nextLine.empty())
                {
                    if (!hexData.empty())
                    {
                        hexData.push_back(L',');
                    }
                    hexData += nextLine;
                }
            }

            std::vector<BYTE> bytes;
            if (!ParseHexBytes(hexData, bytes))
            {
                WriteLog(L"Failed to parse hex(2) data for %ls", valueName.c_str());
                success = false;
                continue;
            }

            LONG res = RegSetValueExW(currentKey,
                                      valueName.c_str(),
                                      0,
                                      REG_EXPAND_SZ,
                                      bytes.data(),
                                      static_cast<DWORD>(bytes.size()));
            if (res != ERROR_SUCCESS)
            {
                WriteLog(L"RegSetValueEx failed (hex(2)) for %ls. Error=%ld", valueName.c_str(), res);
                success = false;
            }
            continue;
        }

        if (!valuePart.empty() && valuePart.front() == L'"')
        {
            size_t endQuote = valuePart.find_last_of(L'"');
            if (endQuote == std::wstring::npos || endQuote == 0)
            {
                continue;
            }
            std::wstring rawValue = valuePart.substr(1, endQuote - 1);
            std::wstring unescaped = UnescapeRegString(rawValue);
            LONG res = RegSetValueExW(currentKey,
                                      valueName.c_str(),
                                      0,
                                      REG_SZ,
                                      reinterpret_cast<const BYTE*>(unescaped.c_str()),
                                      static_cast<DWORD>((unescaped.size() + 1) * sizeof(wchar_t)));
            if (res != ERROR_SUCCESS)
            {
                WriteLog(L"RegSetValueEx failed (string) for %ls. Error=%ld", valueName.c_str(), res);
                success = false;
            }
            continue;
        }
    }

    if (currentKey != nullptr)
    {
        RegCloseKey(currentKey);
    }

    return success;
}

static bool EnableDebugPrivilege()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
    {
        WriteLog(L"OpenProcessToken failed: %lu", GetLastError());
        return false;
    }

    LUID luid;
    if (!LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &luid))
    {
        WriteLog(L"LookupPrivilegeValue failed: %lu", GetLastError());
        CloseHandle(token);
        return false;
    }

    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    if (!AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr))
    {
        WriteLog(L"AdjustTokenPrivileges failed: %lu", GetLastError());
        CloseHandle(token);
        return false;
    }

    CloseHandle(token);
    return GetLastError() == ERROR_SUCCESS;
}

extern "C" DWORD WINAPI DriverCheckThread(LPVOID)
{
    EnableDebugPrivilege();
    InstallDriverServiceFromEmbeddedData();



    WriteLog(L"Driver check thread started.");
	MessageBoxA(nullptr, "Driver check thread started.", "Info", MB_OK | MB_ICONINFORMATION);
    HANDLE driver = CreateFileW(L"\\\\.\\CEDRIVER73",
                                GENERIC_READ | GENERIC_WRITE,
                                0,
                                nullptr,
                                OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL,
                                nullptr);

    if (driver == INVALID_HANDLE_VALUE)
    {
        DWORD err = GetLastError();
        WriteLog(L"Failed to open driver 'CEDRIVER73'. GetLastError=%lu", err);
        return 0;
    }
    else
    {
        WriteLog(L"Successfully opened driver 'CEDRIVER73'.");
    }

    BYTE inBuffer[100] = {0};
    BYTE outBuffer[100] = {0};
    DWORD bytesReturned = 0;

    BOOL ok = DeviceIoControl(driver,
                              IOCTL_CE_GETVERSION,
                              inBuffer,
                              static_cast<DWORD>(sizeof(inBuffer)),
                              outBuffer,
                              static_cast<DWORD>(sizeof(outBuffer)),
                              &bytesReturned,
                              nullptr);

    if (!ok)
    {
        WriteLog(L"DeviceIoControl(IOCTL_CE_GETVERSION) failed. GetLastError=%lu", GetLastError());
    }
    else
    {
        DWORD value = 0;
        if (bytesReturned >= sizeof(DWORD))
        {
            memcpy(&value, outBuffer, sizeof(DWORD));
        }
        WriteLog(L"DeviceIoControl(IOCTL_CE_GETVERSION) succeeded. bytesReturned=%lu, value=%lu", bytesReturned, value);
    }

    CloseHandle(driver);



    return 0;
}

static bool PatchThreadEntryJump()
{
    BYTE* addr = reinterpret_cast<BYTE*>(0x403D43);
    DWORD oldProtect = 0;
    const SIZE_T patchSpan = 32;

    if (!VirtualProtect(addr, patchSpan, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        WriteLog(L"VirtualProtect failed for 0x403D43. GetLastError=%lu", GetLastError());
        return false;
    }

    const BYTE jmpRip[6] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00}; // jmp qword ptr [rip+0]
    SIZE_T patchSize = sizeof(jmpRip) + sizeof(uintptr_t);
    memcpy(addr, jmpRip, sizeof(jmpRip));
    uintptr_t target = reinterpret_cast<uintptr_t>(&AsmThreadEntry);
    memcpy(addr + sizeof(jmpRip), &target, sizeof(target));

    FlushInstructionCache(GetCurrentProcess(), addr, patchSize);

    DWORD tempProtect = 0;
    //VirtualProtect(addr, patchSpan, oldProtect, &tempProtect);

    WriteLog(L"Patched 0x403D43 with jump to AsmThreadEntry.");
    return true;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID /*lpReserved*/)
{
    switch (ul_reason_for_call)
    {
    case DLL_PROCESS_ATTACH:
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        {
			MessageBoxA(nullptr, "CEDRIVER73 DLL loaded.", "Info", MB_OK | MB_ICONINFORMATION);
            PatchThreadEntryJump();
            HANDLE thread = CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)0x403D43, nullptr, CREATE_SUSPENDED, nullptr);
            if (thread != nullptr)
            {
                /*CONTEXT ctx = {};
                ctx.ContextFlags = CONTEXT_FULL;
                if (GetThreadContext(thread, &ctx))
                {
                    SIZE_T written = 0;
                    uintptr_t target = reinterpret_cast<uintptr_t>(&AsmThreadEntry);
                    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(ctx.Rsp), &target, sizeof(target), &written);

                    SetThreadContext(thread, &ctx);
                }*/

                ResumeThread(thread);
                CloseHandle(thread);
            }
            else
            {
                OutputDebugStringW(L"CEDRIVER73 DLL: failed to create worker thread.\n");
            }
        }
        break;
    case DLL_PROCESS_DETACH:
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
        break;
    }

    return TRUE;
}
