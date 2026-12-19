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
//    File:          PropSheetHost.cpp
//
//    Description:   
//
//***************************************************************************

//***************************************************************************
//    #include statements
//***************************************************************************

#include "stdafx.h"
#include <stddef.h>
#include <lm.h>
#include <cstdio>
extern bool g_traceEnabled;

static void TraceHost(const wchar_t* step, DWORD code = 0)
{
    if (!g_traceEnabled) return;
    const DWORD saved = GetLastError();
    wchar_t folder[MAX_PATH+1] = {}, file[MAX_PATH+80] = {};
    DWORD n = GetTempPathW(MAX_PATH+1, folder);
    if (n && n <= MAX_PATH)
    {
        swprintf_s(file, L"%lsPropSheetHost-%lu.log", folder, GetCurrentProcessId());
        HANDLE h = CreateFileW(file, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE)
        {
            char line[2048] = {};
            int len = sprintf_s(line, "%lu [%lu] %ls (0x%08lX)\r\n",
                                GetTickCount(), GetCurrentProcessId(), step, code);
            DWORD written = 0;
            if (len > 0) WriteFile(h, line, (DWORD)len, &written, NULL);
            FlushFileBuffers(h);
            CloseHandle(h);
        }
    }
    SetLastError(saved);
}

#include <dsgetdc.h>
#pragma comment(lib, "Netapi32.lib")

// Extract only trailing DC components. Keep the original DN byte-for-byte.
static std::wstring DomainForServerlessDN(const std::wstring& path)
{
    if (_wcsnicmp(path.c_str(), L"LDAP://", 7) != 0) return L"";
    const size_t first = path.find_first_of(L"/=", 7);
    if (first == std::wstring::npos || path[first] != L'=' || path[7] == L'<')
        return L"";

    std::wstring domain;
    size_t start = 7;
    bool quoted = false;
    for (size_t i = start; i <= path.size(); ++i)
    {
        if (i < path.size())
        {
            if (path[i] == L'\\') { ++i; continue; }
            if (path[i] == L'"') quoted = !quoted;
            if (quoted || path[i] != L',') continue;
        }
        while (start < i && path[start] == L' ') ++start;
        if (i > start + 3 && !_wcsnicmp(path.c_str()+start, L"DC=", 3))
        {
            const std::wstring label = path.substr(start+3, i-start-3);
            if (label.find_first_of(L"/\\,:=+ \"") != std::wstring::npos) return L"";
            if (!domain.empty()) domain += L".";
            domain += label;
        }
        else domain.clear();
        start = i+1;
    }
    return domain;
}

static DWORD ResolveLdapDC(std::wstring& path)
{
    const std::wstring domain = DomainForServerlessDN(path);
    if (domain.empty()) return ERROR_SUCCESS;

    PDOMAIN_CONTROLLER_INFOW info = NULL;
    DWORD status = DsGetDcNameW(NULL, domain.c_str(), NULL, NULL,
        DS_DIRECTORY_SERVICE_REQUIRED | DS_WRITABLE_REQUIRED |
        DS_IS_DNS_NAME | DS_RETURN_DNS_NAME, &info);
    if (status != ERROR_SUCCESS) return status;
    std::wstring host = info && info->DomainControllerName ? info->DomainControllerName : L"";
    if (info) NetApiBufferFree(info);
    if (host.compare(0, 2, L"\\\\") == 0) host.erase(0, 2);
    if (host.empty()) return ERROR_NO_SUCH_DOMAIN;
    if (g_traceEnabled) wprintf(L"Auto DC: %ls -> %ls\n", domain.c_str(), host.c_str());
    path = L"LDAP://" + host + L"/" + path.substr(7);
    return ERROR_SUCCESS;
}


/***************************************************************************

    CPropSheetHost::CPropSheetHost()

***************************************************************************/

CPropSheetHost::CPropSheetHost(HINSTANCE hInstance, 
                               HWND hwndParent)
{
    m_hInst = hInstance;
    m_hwndParent = hwndParent;
    m_hwndHidden = NULL;
    m_ObjRefCount = 0;

    m_cfDSPropSheetConfig = RegisterClipboardFormat(CFSTR_DS_PROPSHEETCONFIG);
    m_cfDSObjectNames = RegisterClipboardFormat(CFSTR_DSOBJECTNAMES);
    m_cfDSDispSpecOptions = RegisterClipboardFormat(CFSTR_DSDISPLAYSPECOPTIONS);

    m_szHiddenWindowClass = TEXT("CPropSheetHostHiddenWindowClass");

#if 1
    m_pwszPrefix = PROP_SHEET_PREFIX_ADMIN;
#else
    m_pwszPrefix = PROP_SHEET_PREFIX_SHELL;
#endif
}

/***************************************************************************

    CPropSheetHost::~CPropSheetHost()

***************************************************************************/

CPropSheetHost::~CPropSheetHost()
{
}

/***************************************************************************

    CPropSheetHost::SetObject()

***************************************************************************/

HRESULT CPropSheetHost::SetObject(LPCWSTR pwszADsPath)
{
    CComPtr<IADs> spADsTemp;
    if (!pwszADsPath) return E_INVALIDARG;
    std::wstring path(pwszADsPath);
    TraceHost(L"SetObject: resolving DC");
    const DWORD dcError = ResolveLdapDC(path);
    if (dcError != ERROR_SUCCESS)
    {
        WCHAR msg[512] = {};
        swprintf_s(msg, L"Could not locate a writable domain controller for %ls (Windows error %lu).",
                   DomainForServerlessDN(path).c_str(), dcError);
        MessageBoxW(m_hwndParent, msg, L"PropSheetHost - Auto DC", MB_ICONERROR);
        return HRESULT_FROM_WIN32(dcError);
    }
    TraceHost(L"ADsGetObject");
    HRESULT hr = ADsGetObject(path.c_str(), IID_IADs, (LPVOID*)&spADsTemp);
    if(FAILED(hr))
    {
        return hr;
    }

    TraceHost(L"Bound");
    return SetObject(spADsTemp);
}

/***************************************************************************

    CPropSheetHost::SetObject()

***************************************************************************/

HRESULT CPropSheetHost::SetObject(IADs *pads)
{
    HRESULT hr = pads->QueryInterface(IID_IADs, (LPVOID*)&m_spADObject);

    return hr;
}

/***************************************************************************

    CPropSheetHost::Run()

***************************************************************************/

void CPropSheetHost::Run()
{
    if(!m_spADObject.p)
    {
        return;
    }

    // Create the hidden window.
    TraceHost(L"CreateHiddenWindow");
    m_hwndHidden = _CreateHiddenWindow();
    if(!m_hwndHidden)
    {
        return;
    }

    /*
    Display the proeprty sheet. This is a modal call and will not return 
    until the property sheet is dimissed.
    */
    _CreatePropertySheet();

    // Destroy the hidden window.
    DestroyWindow(m_hwndHidden);
}

/***************************************************************************

    CPropSheetHost::_CreateHiddenWindow()

***************************************************************************/

HWND CPropSheetHost::_CreateHiddenWindow()
{
    WNDCLASS  wc;

    if(!GetClassInfo(m_hInst, m_szHiddenWindowClass, &wc))
    {
        ZeroMemory(&wc, sizeof(wc));
           
        wc.style          = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc    = (WNDPROC)_HiddenWindowProc;
        wc.cbClsExtra     = 0;
        wc.cbWndExtra     = sizeof(CPropSheetHost*);
        wc.hInstance      = m_hInst;
        wc.hCursor        = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground  = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName  = m_szHiddenWindowClass;

        if(!RegisterClass(&wc))
        {
            return NULL;
        }
    }

    m_hwndHidden = CreateWindowEx(  0,
                                    m_szHiddenWindowClass,
                                    NULL,
                                    WS_OVERLAPPED |
                                        0,
                                    CW_USEDEFAULT,
                                    CW_USEDEFAULT,
                                    CW_USEDEFAULT,
                                    CW_USEDEFAULT,
                                    NULL,
                                    NULL,
                                    m_hInst,
                                    (LPVOID)this);

    return m_hwndHidden;
}

/***************************************************************************

    CPropSheetHost::_HiddenWindowProc()

***************************************************************************/

LRESULT CALLBACK CPropSheetHost::_HiddenWindowProc( HWND hWnd,
                                                    UINT uMessage,
                                                    WPARAM wParam,
                                                    LPARAM lParam)
{
    CPropSheetHost *pThis = (CPropSheetHost*)((LONG_PTR)GetWindowLongPtr(hWnd, VIEW_POINTER_OFFSET));

    switch (uMessage)
    {
    case WM_NCCREATE:
        {
            LPCREATESTRUCT lpcs = (LPCREATESTRUCT)lParam;
            pThis = (CPropSheetHost*)(lpcs->lpCreateParams);
            ::SetWindowLongPtr(hWnd, VIEW_POINTER_OFFSET, reinterpret_cast<LONG_PTR>(pThis));
        }
        break;

    case WM_CREATE:
        break;

    case WM_DESTROY:
        break;

    case WM_ADSPROP_NOTIFY_CHANGE:
        if (g_traceEnabled) OutputDebugString(TEXT("WM_ADSPROP_NOTIFY_CHANGE\n"));
        break;

    case WM_DSA_SHEET_CREATE_NOTIFY:
        {
            TraceHost(L"Secondary notification");
            PDSA_SEC_PAGE_INFO pSecPageInfo;
            
            // Extract the secondary sheet information from the wParam.
            if(pThis && S_OK == pThis->_ExtractSecPageInfo(wParam, &pSecPageInfo))
            {
                // Create a secondary property sheet.
                pThis->_CreateSecondaryPropertySheet(pSecPageInfo);
            }
            else
            {
                // Even if the extraction failed, the wParam needs to be freed.
                pSecPageInfo = (PDSA_SEC_PAGE_INFO)wParam;
            }

            /*
            The receiver of the  message must free the DSA_SEC_PAGE_INFO 
            structure when it is no longer needed.
            */
            TraceHost(L"Free secondary data");
            LocalFree(pSecPageInfo);
        }
        return 0;

    case WM_DSA_SHEET_CLOSE_NOTIFY:
        if(PROP_SHEET_HOST_ID == wParam)
        {
            if (g_traceEnabled) OutputDebugString(TEXT("PROP_SHEET_HOST_ID\n"));
        }
        return 0;

    default:
        break;
    }

    return DefWindowProc(hWnd, uMessage, wParam, lParam);
}

/***************************************************************************

    CPropSheetHost::_AddPagesForObject()

    This method will add all of the property pages for the specified object 
    by performing the following steps:
    
    1. Create an instance of the CLSID_DsPropertyPages object.
    
    2. Initialize the CLSID_DsPropertyPages object.
    
    3. Call the IShellPropSheetExt::AddPages method of the 
    CLSID_DsPropertyPages object. The CLSID_DsPropertyPages will enumerate 
    the admin property sheet extensions, create and initialize each 
    extension object and call the extension's IShellPropSheetExt::AddPages 
    method to cause the extension to add its pages to the property sheet.

***************************************************************************/

extern bool g_attributeOnly;

static void ReportAttributeStep(const wchar_t* step, HRESULT result)
{
    if (!g_attributeOnly) return;
    wchar_t buffer[256];
    swprintf_s(buffer, L"%ls: 0x%08lX", step, (unsigned long)result);
    if (g_traceEnabled) wprintf(L"%ls\n", buffer);
    if (FAILED(result)) MessageBoxW(NULL, buffer, L"Attribute Editor", MB_ICONERROR);
}

HRESULT CPropSheetHost::_AddPagesForObject(IADs *padsObject)
{
    HRESULT hr;
    
    // Get a copy of our IDataObject.
    CComPtr<IDataObject> spDataObject;
    hr = this->QueryInterface(IID_IDataObject, (LPVOID*)&spDataObject);
    if(FAILED(hr))
    {
        return hr;
    }

    // Create the DS property pages object.
    CComPtr<IShellExtInit> spExtInit;
    // Isolate the Attribute Editor extension to avoid loading it twice.
    static const CLSID editor = {0xc7436f12,0xa27f,0x4cab,{0xaa,0xca,0x2b,0xd2,0x7e,0xd1,0xb7,0x73}};
    hr = spExtInit.CoCreateInstance(g_attributeOnly ? editor : CLSID_DsPropertyPages);
    ReportAttributeStep(L"CoCreateInstance", hr);
    if(FAILED(hr))
    {
        return hr;
    }

    // Initialize the  DS property pages object.
    hr = spExtInit->Initialize(NULL, spDataObject, NULL);
    ReportAttributeStep(L"Initialize", hr);
    if(FAILED(hr))
    {
        return hr;
    }

    CComPtr<IShellPropSheetExt> spPropSheet;
    hr = spExtInit->QueryInterface(IID_IShellPropSheetExt, (LPVOID*)&spPropSheet);
    ReportAttributeStep(L"QueryInterface(IShellPropSheetExt)", hr);
    if(FAILED(hr))
    {
        return hr;
    }

    hr = spPropSheet->AddPages(_AddPagesCallback, (LPARAM)this);
    ReportAttributeStep(L"AddPages", hr);
    if(FAILED(hr))
    {
        return hr;
    }

    return hr;
}

/***************************************************************************

    CPropSheetHost::_CreatePropertySheet()

***************************************************************************/

void CPropSheetHost::_CreatePropertySheet()
{
    if(!m_spADObject.p)
    {
        return;
    }
    
    HRESULT hr;

    TraceHost(L"AddPages");
    hr = _AddPagesForObject(m_spADObject);
    if(FAILED(hr))
    {
        return;
    }

    /*
    The property page handle array should have been filled in _AddPagesForObject 
    when AddPages was called.
    */
    if(m_rgPageHandles.GetSize() == 0)
    {
        if (g_attributeOnly) MessageBoxW(NULL, L"AddPages returned no pages.", L"Attribute Editor", MB_ICONWARNING);
        return;
    }

    // Create the caption for the property sheet.
    CComBSTR sbstrTemp;
    hr = m_spADObject->get_Name(&sbstrTemp);
    if(S_OK == hr)
    {
        sbstrTemp += " ";
    }
    else
    {
        sbstrTemp = "";
    }
    sbstrTemp += m_pwszPrefix;
    sbstrTemp += " Properties";

    // Initialize the property sheet.
    PROPSHEETHEADER psh;

    ZeroMemory(&psh, sizeof(psh));

    USES_CONVERSION;

    // Fill out the PROPSHEETHEADER structure.
    psh.dwSize           = sizeof(PROPSHEETHEADER);
    psh.dwFlags          = PSH_DEFAULT;
    psh.hwndParent       = m_hwndParent;
    psh.hInstance        = NULL;
    psh.pszIcon          = NULL;
    psh.pszCaption       = W2T(sbstrTemp);
    psh.nPages           = (UINT)m_rgPageHandles.GetSize();
    psh.phpage           = m_rgPageHandles.GetData();
    psh.pfnCallback      = NULL;

    // Display the property sheet.
    TraceHost(L"Opening property sheet");
    if (PropertySheet(&psh) == -1 && g_attributeOnly)
        MessageBoxW(NULL, L"PropertySheet failed.", L"Attribute Editor", MB_ICONERROR);

    // Remove all page handles from the array.
    TraceHost(L"Property sheet returned");
    m_rgPageHandles.RemoveAll();
}

/***************************************************************************

    CPropSheetHost::_AddPagesCallback()

***************************************************************************/

BOOL CALLBACK CPropSheetHost::_AddPagesCallback(HPROPSHEETPAGE hPage, LPARAM lParam)
{
    CPropSheetHost *pThis = (CPropSheetHost*)lParam;
    
    BOOL accepted = pThis->m_rgPageHandles.Add(hPage);
    if (g_traceEnabled) wprintf(L"Page callback: accepted=%d\n", accepted);
    if (!accepted) return FALSE;

    return TRUE;
}

/***************************************************************************

    CPropSheetHost::_ExtractSecPageInfo()

***************************************************************************/

HRESULT CPropSheetHost::_ExtractSecPageInfo(WPARAM wParam, PDSA_SEC_PAGE_INFO *ppSecPageInfo)
{
    if(!wParam || !ppSecPageInfo)
    {
        return E_INVALIDARG;
    }

    OSVERSIONINFO osvi;

    osvi.dwOSVersionInfoSize = sizeof(osvi);
    if(GetVersionEx(&osvi))
    {
        // This functionality isn't supported prior to Windows 2000.
        if((osvi.dwPlatformId != VER_PLATFORM_WIN32_NT) || (osvi.dwMajorVersion < 5))
        {
            return E_UNEXPECTED;
        }
        
        /*
        Special case for Windows 2000. Need to insert an HWND member at the front 
        of the DSA_SEC_PAGE_INFO structure.
        */
        if((5 == osvi.dwMajorVersion) && (0 == osvi.dwMinorVersion))
        {
            SIZE_T sizeOldSize = LocalSize((HLOCAL)wParam);
            DWORD dwOffset = sizeof(HWND);

            *ppSecPageInfo = (PDSA_SEC_PAGE_INFO)LocalAlloc(GPTR, sizeOldSize + sizeof(HWND));
            if(!*ppSecPageInfo)
            {
                return E_OUTOFMEMORY;
            }

            LPBYTE pDest = (LPBYTE)*ppSecPageInfo;
            LPBYTE pSource = (LPBYTE)wParam;

            // Copy the original memory to the new block.
            CopyMemory(pDest + dwOffset, pSource, sizeOldSize);

            // Need to update the title offset.
            (*ppSecPageInfo)->offsetTitle += dwOffset;

            // Free the old memory.
            LocalFree((HLOCAL)wParam);
        }
        else
        {
            // Just return the original memory.
            *ppSecPageInfo = (PDSA_SEC_PAGE_INFO)wParam;
        }

        return S_OK;
    }

    return E_FAIL;
}

/***************************************************************************

    CPropSheetHost::_CreateSecondaryPropertySheet()

***************************************************************************/

// Isolate the notification decoder while diagnosing the Release-only failure.
#ifdef _MSC_VER
#pragma optimize("", off)
#endif
static bool ReadSecondaryPath(const void* block, size_t bytes,
                              std::wstring& path, std::wstring& report)
{
    path.clear();
    report = L"Linked object: invalid notification size";
    if (!block || bytes < sizeof(DSA_SEC_PAGE_INFO) || bytes > 1024*1024) return false;

    // Snapshot the variable-length allocation. Only the fixed header is a struct.
    std::vector<BYTE> raw(bytes);
    memcpy(raw.data(), block, bytes);
    DSA_SEC_PAGE_INFO header = {};
    memcpy(&header, raw.data(), sizeof(header));
    const DSOBJECTNAMES& names = header.dsObjectNames;
    const size_t base = offsetof(DSA_SEC_PAGE_INFO, dsObjectNames)
                      + offsetof(DSOBJECTNAMES, aObjects);
    const size_t offset = names.aObjects[0].offsetName;
    const size_t cls = names.aObjects[0].offsetClass;
    report = L"Linked object: bytes=" + std::to_wstring(bytes)
           + L", count=" + std::to_wstring(names.cItems)
           + L", DSOBJECT=" + std::to_wstring(base)
           + L", name=" + std::to_wstring(offset)
           + L", class=" + std::to_wstring(cls);
    if (names.cItems != 1 || offset < sizeof(DSOBJECT) ||
        offset >= bytes-base || offset % sizeof(WCHAR)) {
        report += L" (invalid object or offset)";
        return false;
    }

    // Member Of uses the start of the first DSOBJECT for this notification.
    const size_t start = base + offset;
    size_t limit = bytes;
    if (cls > offset && cls < bytes-base) limit = base + cls;
    const size_t chars = (limit-start)/sizeof(WCHAR);
    report += L", start=" + std::to_wstring(start);
    if (!chars) return false;
    std::vector<WCHAR> text(chars);
    memcpy(text.data(), raw.data()+start, chars*sizeof(WCHAR));
    size_t len = 0;
    while (len < chars && text[len]) ++len;
    if (!len || len == chars) {
        report += L" (missing name or terminator)";
        return false;
    }
    std::wstring value(text.data(),len);
    std::wstring prefix = L"LDAP://";
    if (!_wcsnicmp(value.c_str(),L"LDAP://",7)) value.erase(0,7);
    else if (!_wcsnicmp(value.c_str(),L"GC://",5)) { prefix=L"GC://"; value.erase(0,5); }
    const size_t eq = value.find(L'=');
    const size_t slash = value.find(L'/');
    const size_t dn = slash < eq ? slash+1 : 0;
    if (eq == std::wstring::npos || eq <= dn || eq+1 >= value.size() ||
        (dn && (!slash || value.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_:") != slash)) ||
        value.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-",dn) != eq) {
        report += L" (unrecognized path)";
        return false;
    }
    path = prefix + value;
    report += L" (valid)";
    return true;
}
#ifdef _MSC_VER
#pragma optimize("", on)
#endif

// Quote one Windows CRT argument, including embedded quotes and trailing slashes.
static std::wstring QuoteArg(const std::wstring& value)
{
    std::wstring arg = L"\"";
    size_t slashes = 0;
    for (wchar_t c : value)
    {
        if (c == L'\\') { ++slashes; continue; }
        arg.append(c == L'"' ? 2*slashes+1 : slashes, L'\\');
        slashes = 0;
        arg += c;
    }
    arg.append(2*slashes, L'\\');
    return arg + L"\"";
}

static DWORD OpenSeparateHost(const std::wstring& path)
{
    std::vector<WCHAR> exe(32768);
    DWORD n = GetModuleFileNameW(NULL, exe.data(), (DWORD)exe.size());
    if (!n) return GetLastError();
    if (n >= exe.size()) return ERROR_INSUFFICIENT_BUFFER;
    std::wstring args = QuoteArg(exe.data()) + L" " + QuoteArg(path);
    if (g_traceEnabled) args += L" /debug";
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe.data(), &args[0], NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) return GetLastError();
    TraceHost(L"Child started, PID", pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return ERROR_SUCCESS;
}

void CPropSheetHost::_CreateSecondaryPropertySheet(DSA_SEC_PAGE_INFO* info)
{
    std::wstring path;
    std::wstring report;
    TraceHost(L"Before LocalSize");
    const SIZE_T bytes = LocalSize(reinterpret_cast<HLOCAL>(info));
    TraceHost(L"Before path validation, bytes", (DWORD)bytes);
    const bool ok = ReadSecondaryPath(info, bytes, path, report);
    TraceHost(report.c_str());
    if (g_traceEnabled) wprintf(L"%ls\n", report.c_str());
    if (!ok)
    {
        MessageBoxW(m_hwndParent, g_traceEnabled ? report.c_str() : L"Could not read the linked object. Run with /debug for details.", L"PropSheetHost - linked object", MB_ICONERROR);
        return;
    }
    TraceHost(L"Launching separate host");
    DWORD error = OpenSeparateHost(path);
    if (error != ERROR_SUCCESS)
    {
        TraceHost(L"CreateProcess failed", error);
        WCHAR msg[160] = {};
        swprintf_s(msg, L"Could not launch group dialog (Windows error %lu).", error);
        MessageBoxW(m_hwndParent, msg, L"PropSheetHost", MB_ICONERROR);
    }
}
