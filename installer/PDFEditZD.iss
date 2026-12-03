; SPDX-License-Identifier: GPL-3.0-only
; The Windows installer for PDFEditZD, made with Inno Setup (https://jrsoftware.org/isinfo.php,
; version 6.3 or later; 7 is fine). It wraps the self-contained folder the `deploy` target
; makes. Build it through the `installer` target, which fills in the version and the folders:
;
;   cmake --build build-win --target installer   ->  build-win/installer/PDFEditZD-<version>-Setup.exe
;
; What Setup does on a PC:
; - installs for the current user (%LOCALAPPDATA%\Programs\PDFEditZD), so it needs no
;   administrator. For every user of the PC instead: run it with /ALLUSERS as an administrator.
; - adds a Start Menu shortcut (and a desktop one if asked) and an entry in Windows' list of
;   installed apps, to uninstall it from.
; - registers PDFEditZD as a program that opens .pdf files, so it's offered in "Open with" and
;   in Settings > Default apps. It can't make itself the default: Windows only lets the user
;   do that, so the last page offers to open that Settings page.
; - asks for PDFEditZD to be closed first if it's running (it holds the AppMutex below; see
;   main.cpp).
; Settings, saved signatures and custom stamps (%APPDATA%\PDFEditZD) are never touched, by
; upgrades or by uninstalling.
;
; Silent install, for a script: PDFEditZD-<version>-Setup.exe /VERYSILENT /SUPPRESSMSGBOXES

#ifndef AppVersion
  #error AppVersion is not set: build through the installer target (or pass /DAppVersion=x.y.z)
#endif
; The folder to pack (the deploy target's) and where the Setup program goes. Relative paths
; are from this file's folder.
#ifndef SourceDir
  #define SourceDir "..\build-win\deploy\PDFEditZD"
#endif
#ifndef OutputDir
  #define OutputDir "..\build-win\installer"
#endif

#define AppName "PDFEditZD"
#define AppExe "pdfeditzd.exe"
; The name of PDFEditZD's kind of .pdf file in the registry.
#define ProgId "PDFEditZD.pdf"
#define AppUrl "https://github.com/coreyzd/PDFEditZD"

[Setup]
; Identifies PDFEditZD to Windows across versions (an upgrade replaces the old one). Never
; change it.
AppId={{381EE49E-06F0-4D77-951E-F9213B825B09}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppName}
AppPublisherURL={#AppUrl}
AppSupportURL={#AppUrl}/issues
VersionInfoVersion={#AppVersion}
VersionInfoDescription={#AppName} Setup

; Per user by default, no administrator needed; /ALLUSERS on the command line for the whole PC.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=commandline
DefaultDirName={autopf}\{#AppName}
DisableProgramGroupPage=yes
; 64-bit Windows 10 (1809) or 11: what Qt 6 runs on.
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763

OutputDir={#OutputDir}
OutputBaseFilename={#AppName}-{#AppVersion}-Setup
SetupIconFile=..\src\icon\PDFEditZD.ico
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#AppName}
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes

; Explorer is told that the "Open with" choices changed.
ChangesAssociations=yes
; PDFEditZD holds this while it runs: Setup and the uninstaller ask for it to be closed first.
AppMutex=PDFEditZD-Running

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[InstallDelete]
; An upgrade: the last version's libraries go first, since their names change with versions
; (libicudt78.dll) and old ones would otherwise stay behind.
Type: files; Name: "{app}\*.dll"
Type: filesandordirs; Name: "{app}\plugins"
Type: filesandordirs; Name: "{app}\licenses"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Registry]
; HKA is HKEY_CURRENT_USER for a per-user install and HKEY_LOCAL_MACHINE for /ALLUSERS.
;
; PDFEditZD's kind of .pdf file: its name, icon and how to open one.
Root: HKA; Subkey: "Software\Classes\{#ProgId}"; ValueType: string; ValueName: ""; ValueData: "PDF Document"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\{#ProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#AppExe},0"
Root: HKA; Subkey: "Software\Classes\{#ProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExe}"" ""%1"""
; Offered for .pdf files. The .pdf key's own default value is left alone: that's the other
; programs', and Windows goes by the user's choice anyway.
Root: HKA; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: string; ValueName: "{#ProgId}"; ValueData: ""; Flags: uninsdeletevalue
; The program itself, as "Open with" lists it.
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExe}"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "{#AppName}"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExe}\SupportedTypes"; ValueType: string; ValueName: ".pdf"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExe}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExe}"" ""%1"""
; Listed in Settings > Default apps.
Root: HKA; Subkey: "Software\{#AppName}"; Flags: uninsdeletekeyifempty
Root: HKA; Subkey: "Software\{#AppName}\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "{#AppName}"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\{#AppName}\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "A lightweight PDF viewer and editor."
Root: HKA; Subkey: "Software\{#AppName}\Capabilities\FileAssociations"; ValueType: string; ValueName: ".pdf"; ValueData: "{#ProgId}"
Root: HKA; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "{#AppName}"; ValueData: "Software\{#AppName}\Capabilities"; Flags: uninsdeletevalue
; "pdfeditzd" from the Run box (Win+R) or a shortcut finds the program.
Root: HKA; Subkey: "Software\Microsoft\Windows\CurrentVersion\App Paths\{#AppExe}"; ValueType: string; ValueName: ""; ValueData: "{app}\{#AppExe}"; Flags: uninsdeletekey

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent
; Not offered once PDFEditZD is the default (an upgrade).
Filename: "{code:DefaultAppsPage}"; Description: "Open Windows Settings to make {#AppName} the default app for PDF files"; Flags: shellexec nowait postinstall skipifsilent; Check: NotTheDefaultYet

[Code]
// Windows Settings > Default apps. Windows 11 goes straight to PDFEditZD's page there, by its
// name under RegisteredApplications (the user's or the PC's); Windows 10 shows the Default
// apps page ("Choose default apps by file type" is at its foot).
function DefaultAppsPage(Param: String): String;
begin
  if IsAdminInstallMode then
    Result := 'ms-settings:defaultapps?registeredAppMachine={#AppName}'
  else
    Result := 'ms-settings:defaultapps?registeredAppUser={#AppName}';
end;

// The user's choice for .pdf, which only Windows itself may write.
function NotTheDefaultYet: Boolean;
var
  Chosen: String;
begin
  Result := True;
  if RegQueryStringValue(HKEY_CURRENT_USER,
       'Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\.pdf\UserChoice',
       'ProgId', Chosen) then
    Result := CompareText(Chosen, '{#ProgId}') <> 0;
end;
