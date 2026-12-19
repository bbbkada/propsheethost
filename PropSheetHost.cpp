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
    wprintf(L"Auto DC: %ls -> %ls\\n", domain.c_str(), host.c_str());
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
    const DWORD dcError = ResolveLdapDC(path);
    if (dcError != ERROR_SUCCESS)
    {
        WCHAR msg[512] = {};
        swprintf_s(msg, L"Could not locate a writable domain controller for %ls (Windows error %lu).",
                   DomainForServerlessDN(path).c_str(), dcError);
        MessageBoxW(m_hwndParent, msg, L"PropSheetHost - Auto DC", MB_ICONERROR);
        return HRESULT_FROM_WIN32(dcError);
    }
    HRESULT hr = ADsGetObject(path.c_str(), IID_IADs, (LPVOID*)&spADsTemp);
    if(FAILED(hr))
    {
        return hr;
    }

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
        OutputDebugString(TEXT("WM_ADSPROP_NOTIFY_CHANGE\n"));
        break;

    case WM_DSA_SHEET_CREATE_NOTIFY:
        {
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
            LocalFree(pSecPageInfo);
        }
        return 0;

    case WM_DSA_SHEET_CLOSE_NOTIFY:
        if(PROP_SHEET_HOST_ID == wParam)
        {
            OutputDebugString(TEXT("PROP_SHEET_HOST_ID\n"));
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
    wprintf(L"%ls\n", buffer);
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
    if (PropertySheet(&psh) == -1 && g_attributeOnly)
        MessageBoxW(NULL, L"PropertySheet failed.", L"Attribute Editor", MB_ICONERROR);

    // Remove all page handles from the array.
    m_rgPageHandles.RemoveAll();
}

/***************************************************************************

    CPropSheetHost::_AddPagesCallback()

***************************************************************************/

BOOL CALLBACK CPropSheetHost::_AddPagesCallback(HPROPSHEETPAGE hPage, LPARAM lParam)
{
    CPropSheetHost *pThis = (CPropSheetHost*)lParam;
    
    BOOL accepted = pThis->m_rgPageHandles.Add(hPage);
    if (g_attributeOnly) wprintf(L"Page callback: accepted=%d\n", accepted);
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

static bool ReadSecondaryPath(const DSA_SEC_PAGE_INFO* info, size_t bytes, std::wstring& path)
{
    if (!info || bytes < sizeof(*info)) return false;
    const DSOBJECTNAMES& names = info->dsObjectNames;
    const size_t available = bytes - offsetof(DSA_SEC_PAGE_INFO, dsObjectNames);
    if (!names.cItems || names.cItems > (available - offsetof(DSOBJECTNAMES, aObjects)) / sizeof(DSOBJECT))
        return false;
    const size_t offset = names.aObjects[0].offsetName;
    if (offset < offsetof(DSOBJECTNAMES, aObjects) + names.cItems * sizeof(DSOBJECT)
        || offset >= available || offset % sizeof(WCHAR)) return false;
    const WCHAR* name = reinterpret_cast<const WCHAR*>(
        reinterpret_cast<const BYTE*>(&names) + offset);
    const WCHAR* end = wmemchr(name, 0, (available - offset) / sizeof(WCHAR));
    if (!end || end == name) return false;
    path.assign(name, end);
    if (!_wcsnicmp(name, L"LDAP://", 7) || !_wcsnicmp(name, L"GC://", 5))
        return true;
    const size_t eq = path.find(L'=');
    if (!eq || eq == std::wstring::npos || path.find_first_of(L"/:") < eq) return false;
    path.insert(0, L"LDAP://");
    return true;
}

void CPropSheetHost::_CreateSecondaryPropertySheet(DSA_SEC_PAGE_INFO* info)
{
    std::wstring path;
    if (!ReadSecondaryPath(info, LocalSize(reinterpret_cast<HLOCAL>(info)), path))
    {
        MessageBoxW(m_hwndParent, L"Invalid secondary object data (DSOBJECTNAMES).",
                    L"PropSheetHost", MB_ICONERROR);
        return;
    }
    HWND owner = info->hwndParentSheet;
    CPropSheetHost* child = new CPropSheetHost(m_hInst, owner);
    child->AddRef();
    HRESULT hr = child->SetObject(path.c_str());
    if (SUCCEEDED(hr))
        child->Run();
    else
    {
        WCHAR msg[160] = {};
        swprintf_s(msg, L"Could not open the linked AD object (0x%08lX).", (unsigned long)hr);
        MessageBoxW(owner, msg, L"PropSheetHost", MB_ICONERROR);
    }
    child->Release();
}
