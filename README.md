# PropSheetHost

Open the native **Active Directory Users and Computers (ADUC)** properties dialog for an Active Directory object without starting the MMC console. Pass an LDAP path from PowerShell, a shortcut, or a local launcher. The dialog includes the **Attribute Editor** on supported objects.

This project extends Microsoft's PropSheetHost sample with automatic domain controller discovery, direct access to the Attribute Editor, and navigation between linked objects in separate processes.

## Quick start

On a Windows computer with the ADUC components installed, open PowerShell in the folder containing `PropSheetHost.exe`. Replace the example distinguished name (DN) with one from your directory.

```powershell
.\PropSheetHost.exe "LDAP://CN=Alex Smith,OU=Users,DC=example,DC=com"
```

If the Active Directory PowerShell module is available, you can look up the DN by account name.

```powershell
.\PropSheetHost.exe "LDAP://$((Get-ADUser -Identity 'asmith').DistinguishedName)"
```

Run the program without arguments to enter an LDAP path interactively.

## Command-line options

```text
PropSheetHost.exe "<LDAP path>" [/attributes | /attributes-dc] [/debug]
```

| Option | Behavior |
| --- | --- |
| No options | Opens the full properties dialog, including the Attribute Editor when available. |
| `/attributes` | Opens only the Attribute Editor. Supports automatic DC discovery. |
| `/attributes-dc` | Opens only the Attribute Editor and also supplies the server through the COM display options. Requires an explicit server name without a port. |
| `/debug` | Enables console diagnostics and per-process trace files. Can be combined with either editor mode. |

Options are case-insensitive and follow the LDAP path. Use the uppercase `LDAP://` prefix and quote the entire path.

### Choose a specific domain controller

```powershell
.\PropSheetHost.exe "LDAP://dc01.example.com/CN=Alex Smith,OU=Users,DC=example,DC=com"
```

For a serverless DN ending in `DC=example,DC=com`, PropSheetHost derives `example.com` and asks Windows for a writable domain controller using `DsGetDcNameW`. It inserts the returned DNS name before binding to the object. Explicit server names and ports are preserved. Paths without a usable domain suffix pass through unchanged.

### Open only the Attribute Editor

```powershell
.\PropSheetHost.exe "LDAP://CN=Alex Smith,OU=Users,DC=example,DC=com" /attributes
```

To diagnose how the editor handles an explicit server, use the following command.

```powershell
.\PropSheetHost.exe "LDAP://dc01.example.com/CN=Alex Smith,OU=Users,DC=example,DC=com" /attributes-dc /debug
```

### Navigate group memberships

Open a user's **Member Of** tab and double-click a group. PropSheetHost launches another instance of the same executable for the linked object. The original dialog stays open. You can follow additional links from the new dialog when the property page supports them.

Each process owns its dialog and inherits the debug setting. Close each dialog separately. A serverless link can resolve to a different DC from the original dialog.

## Build and deploy

### Build prerequisites

- Visual Studio 2022 or 2026 with **Desktop development with C++**.
- A Windows SDK, the MSVC x64/x86 build tools, and ATL for the selected toolset.
- The supplied project targets **v143**. In Visual Studio 2026, install the v143 components or retarget the project and install matching ATL components.

### Build Release x64

1. Open [PropSheetHost.sln](PropSheetHost.sln).
2. Select **Release** and **x64**.
3. Choose **Build → Rebuild Solution**.
4. Run `x64\Release\PropSheetHost.exe` outside Visual Studio.

Alternatively, run this command from a Visual Studio Developer PowerShell in the repository root.

```powershell
msbuild .\PropSheetHost.sln /t:Rebuild /p:Configuration=Release /p:Platform=x64
```

### Client requirements

The supplied Release configuration links the C++ runtime statically (`/MT`). Copy the executable to a Windows client with **RSAT Active Directory Domain Services and Lightweight Directory Services Tools** installed. The native ADUC property pages must be available locally. No .NET runtime is required by PropSheetHost.

Check the RSAT capability on Windows 10 or 11 from an elevated PowerShell session.

```powershell
Get-WindowsCapability -Online -Name 'Rsat.ActiveDirectory.DS-LDS.Tools*'
```

The client must be able to resolve and reach the directory. The process uses the current Windows security context. Active Directory permissions determine which attributes the user can read or change.

For a web application with an existing local launcher, keep passing the LDAP path as one argument to the executable on the user's workstation. A server-side process opens its UI in the server's session.

## Diagnostics

Normal operation creates no trace files. With `/debug`, each process writes diagnostic steps to `%TEMP%\PropSheetHost-<PID>.log`. The console also reports COM requests and page creation results. Old log files remain until you remove them.

```powershell
.\PropSheetHost.exe "LDAP://CN=Alex Smith,OU=Users,DC=example,DC=com" /debug
```

To inspect the two most recent traces after opening a group, run the following command.

```powershell
Get-ChildItem "$env:TEMP\PropSheetHost-*.log" | Sort-Object LastWriteTime -Descending | Select-Object -First 2 | ForEach-Object { $_.Name; Get-Content $_.FullName }
```

| Symptom | What to check |
| --- | --- |
| Build fails on `atlbase.h` | Install the x86/x64 ATL component matching the project's platform toolset. |
| DC discovery fails | Check the trailing DC components, domain DNS resolution, and connectivity. Try an explicit writable DC. |
| ADSI Edit reports `0x80005000` | Verify the DN and try the same path with an explicit DC. |
| Attribute Editor is missing | Run with `/attributes /debug`. Check the result of `DsAdminAdvancedViewClipFormat` and whether the page callback accepted a page. |
| A linked group fails to open | Check the original process log for path validation and the child PID, then inspect the child log if a process started. |

## Implementation notes

- [Main.cpp](Main.cpp) handles Unicode command-line arguments, interactive input, and COM initialization.
- [DataObj.cpp](DataObj.cpp) implements `IDataObject`. It supplies `DSPROVIDER_ADVANCED` and answers `DsAdminAdvancedViewClipFormat` with a Win32 `BOOL` set to `TRUE` in a `TYMED_HGLOBAL` buffer. The editor requested this additional format during testing.
- [PropSheetHost.cpp](PropSheetHost.cpp) resolves domain controllers, hosts the property pages, and handles `WM_DSA_SHEET_CREATE_NOTIFY`. The hidden window stores the host pointer at full pointer width on x64.
- For the **Member Of** notification observed during testing, the name offset was relative to the first `DSOBJECT`. The decoder copies the allocation and validates the offset and string bounds before launching a child process. This interpretation is specific to the observed notification.
- MSVC optimization is disabled locally around `ReadSecondaryPath` after a Release-only crash (`0xC000001D`). The decoder was also rewritten, so the exact cause was never isolated. Test an optimized Release build outside Visual Studio before changing this workaround.

The advanced-view format and linked-object layout depend on Windows component behavior. Verify both when deploying to a new Windows or RSAT version.

## Release smoke test

- [ ] Open a serverless user DN and verify that the Attribute Editor is present.
- [ ] Repeat with an explicit DC and compare the selected object.
- [ ] Open the same user with `/attributes` and verify that only the editor appears.
- [ ] Double-click a group under **Member Of**, confirm the group identity, then close it and verify that the original dialog remains open.
- [ ] Verify that normal operation creates no new logs and that `/debug` produces separate traces for both processes.

## References and license

- [Microsoft Learn — Hosting ADUC property sheets](https://learn.microsoft.com/en-us/windows/win32/ad/active-directory-users-and-computers-property-sheets)
- [Microsoft Learn — DsGetDcNameW](https://learn.microsoft.com/en-us/windows/win32/api/dsgetdc/nf-dsgetdc-dsgetdcnamew)
- [Original sample notes](Readme.txt)
- [MIT license](LICENSE)
