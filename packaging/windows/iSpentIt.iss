; Per-user iSpentIt installer. tools/package.py writes setup-defines.iss and compiles this script.
; AppId is uuid5(DNS, "com.stefanwessels.iSpentIt"). Do not change it: upgrades replace this install.
#ifndef SourceDir
  #error Compile this script through tools/package.py so SourceDir is defined.
#endif

[Setup]
AppId={{1A2C68AE-0812-5A79-84BA-0D09968674D4}}
AppName=iSpentIt
AppVersion={#AppVersion}
AppPublisher=Stefan Wessels
AppCopyright=(c) 2026 Stefan Wessels
VersionInfoVersion={#VersionInfo}
VersionInfoProductName=iSpentIt
VersionInfoDescription=iSpentIt
DefaultDirName={localappdata}\Programs\iSpentIt
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
PrivilegesRequired=lowest
OutputDir={#OutputDir}
OutputBaseFilename={#SetupBaseName}
SetupIconFile={#SetupIcon}
UninstallDisplayIcon={app}\iSpentIt.exe
UninstallDisplayName=iSpentIt
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
CloseApplications=yes
CloseApplicationsFilter=iSpentIt.exe
RestartApplications=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
#ifdef SignSetup
SignTool=ispentit
SignedUninstaller=yes
#endif

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\iSpentIt"; Filename: "{app}\iSpentIt.exe"
Name: "{autodesktop}\iSpentIt"; Filename: "{app}\iSpentIt.exe"

[Registry]
Root: HKCU; Subkey: "Software\Classes\.ispentit"; ValueType: string; ValueName: ""; ValueData: "iSpentIt.Document"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\.ispentit\OpenWithProgids"; ValueType: string; ValueName: "iSpentIt.Document"; ValueData: ""
Root: HKCU; Subkey: "Software\Classes\.spentit\OpenWithProgids"; ValueType: string; ValueName: "iSpentIt.Document"; ValueData: ""
Root: HKCU; Subkey: "Software\Classes\iSpentIt.Document"; ValueType: string; ValueName: ""; ValueData: "iSpentIt file"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\iSpentIt.Document\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\iSpentIt.exe,0"
Root: HKCU; Subkey: "Software\Classes\iSpentIt.Document\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\iSpentIt.exe"" ""%1"""
Root: HKCU; Subkey: "Software\Classes\Applications\iSpentIt.exe"; ValueType: string; ValueName: ""; ValueData: "iSpentIt"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\Applications\iSpentIt.exe\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\iSpentIt.exe"" ""%1"""
Root: HKCU; Subkey: "Software\Classes\Applications\iSpentIt.exe\SupportedTypes"; ValueType: string; ValueName: ".ispentit"; ValueData: ""
Root: HKCU; Subkey: "Software\Classes\Applications\iSpentIt.exe\SupportedTypes"; ValueType: string; ValueName: ".spentit"; ValueData: ""

[Run]
Filename: "{app}\iSpentIt.exe"; Description: "Open iSpentIt"; Flags: postinstall nowait skipifsilent
; A silent update has no checkbox. Open the installed app after that install.
Filename: "{app}\iSpentIt.exe"; Flags: nowait skipifnotsilent
