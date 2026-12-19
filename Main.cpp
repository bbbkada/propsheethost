//***************************************************************************
//    THIS CODE AND INFORMATION IS PROVIDED 'AS IS' WITHOUT WARRANTY OF
//    ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING BUT NOT LIMITED TO
//    THE IMPLIED WARRANTIES OF MERCHANTABILITY AND/OR FITNESS FOR A
//    PARTICULAR PURPOSE.
//
//    Copyright Microsoft Corporation. All Rights Reserved.
//***************************************************************************

//***************************************************************************
//
//    File:          Main.cpp
//
//    Description:   
//
//***************************************************************************

//***************************************************************************
//    #include statements
//***************************************************************************

#include "stdafx.h"

#define MAX_ADSPATH_CHARS 2048

//***************************************************************************
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
bool g_traceEnabled = false;
bool g_attributeOnly = false;
WCHAR g_testDC[256] = {};

int _tmain(int argc, _TCHAR* argv[])
{
    int result = 0;
    wchar_t input[MAX_ADSPATH_CHARS] = {};
    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return 2;
    std::wstring path;
    if (count > 1) path = args[1];
    else
    {
        wprintf(L"Enter ADsPath: ");
        if (fgetws(input, MAX_ADSPATH_CHARS, stdin))
            path.assign(input, wcscspn(input, L"\r\n"));
    }
    bool explicitServer = false;
    for (int i = 2; i < count; ++i)
    {
        if (!_wcsicmp(args[i], L"/debug")) g_traceEnabled = true;
        else if (!_wcsicmp(args[i], L"/attributes")) g_attributeOnly = true;
        else if (!_wcsicmp(args[i], L"/attributes-dc"))
        {
            explicitServer = true;
            g_attributeOnly = true;
        }
    }
    LocalFree(args);
    if (path.empty()) return 2;
    if (explicitServer)
    {
        LPCWSTR server = !_wcsnicmp(path.c_str(), L"LDAP://", 7) ? path.c_str()+7 : NULL;
        LPCWSTR end = server ? wcschr(server, L'/') : NULL;
        if (!end || end == server || end-server >= 256 ||
            wcscspn(server,L"=,: ") < (size_t)(end-server))
        {
            fwprintf(stderr, L"Use LDAP://server.example.com/DN with /attributes-dc\n");
            return 2;
        }
        wcsncpy_s(g_testDC, 256, server, end-server);
    }
    HRESULT hr = CoInitialize(NULL);
    if (FAILED(hr)) return 3;
    CPropSheetHost* host = new CPropSheetHost(GetModuleHandleW(NULL));
    host->AddRef();
    hr = host->SetObject(path.c_str());
    if (SUCCEEDED(hr)) host->Run();
    else
    {
        WCHAR msg[128] = {};
        swprintf_s(msg, L"SetObject failed: 0x%08lX", (unsigned long)hr);
        MessageBoxW(NULL, msg, L"PropSheetHost", MB_ICONERROR);
        result = 4;
    }
    host->Release();
    CoUninitialize();
    return result;
}
