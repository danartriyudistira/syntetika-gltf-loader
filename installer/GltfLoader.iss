#define MyAppName "Syntetika glTF Loader"
#define MyAppVersion "1.1.1"
#define MyAppPublisher "Syntetika"
#define MyAppURL "https://github.com/danartriyudistira/syntetika-gltf-loader"

[Setup]
AppId={{8F9B3A42-6D14-4E59-9C28-7A3E1D5B8042}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} v{#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={userdocs}\Resolume Arena\Extra Effects
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename=Syntetika-GltfLoader-Setup-v{#MyAppVersion}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
CloseApplicationsFilter=*.dll,Arena.exe,Avenue.exe
RestartApplications=no
UninstallDisplayName={#MyAppName} (Resolume FFGL Plugin)
UninstallFilesDir={app}\_uninstall_gltf_loader

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Messages]
SelectDirLabel3=Setup will install {#MyAppName} into the following Resolume Extra Effects folder.
SelectDirBrowseLabel=To continue, click Next. If your Resolume Arena Extra Effects folder is in a different location, click Browse.
FinishedLabelNoIcons=Setup has finished installing {#MyAppName} on your computer.%n%nRestart Resolume Arena, then open the Sources tab and load "glTF Loader".

[Dirs]
Name: "{app}"
Name: "{app}\_uninstall_gltf_loader"; Attribs: hidden

[Files]
Source: "..\bin\GltfLoader.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\INSTALL-RELEASE.txt"; DestDir: "{app}\_uninstall_gltf_loader"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}\_uninstall_gltf_loader"; Flags: ignoreversion

[Run]
Filename: "notepad.exe"; Parameters: """{app}\_uninstall_gltf_loader\INSTALL-RELEASE.txt"""; Description: "View Quick Start Guide (INSTALL-RELEASE.txt)"; Flags: postinstall nowait skipifsilent unchecked
Filename: "{autopf64}\Resolume Arena\Arena.exe"; Description: "Launch Resolume Arena"; Flags: postinstall nowait skipifsilent unchecked; Check: FileExists(ExpandConstant('{autopf64}\Resolume Arena\Arena.exe'))

[UninstallDelete]
Type: dirifempty; Name: "{app}\_uninstall_gltf_loader"
