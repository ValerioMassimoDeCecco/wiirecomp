#define AppVersion GetEnv("WII_STUDIO_VERSION")
#define StudioExe GetEnv("WII_STUDIO_EXE")
#if AppVersion == "" || StudioExe == ""
  #error WII_STUDIO_VERSION and WII_STUDIO_EXE must be supplied
#endif

[Setup]
AppId=WiiRecomp.Studio
AppName=WiiRecomp Studio
AppVersion={#AppVersion}
AppPublisher=WiiRecomp
SetupIconFile=studio.ico
DefaultDirName={localappdata}\Programs\WiiRecomp Studio
DefaultGroupName=WiiRecomp Studio
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputBaseFilename=WiiRecomp_Studio_Setup
Compression=lzma2
SolidCompression=yes
UninstallDisplayIcon={app}\WiiRecomp_Studio.exe
RestartApplications=no

[Languages]
Name: "italian"; MessagesFile: "compiler:Languages\Italian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "startmenuicon"; Description: "Crea collegamento nel menu Start"; Flags: checkedonce
Name: "desktopicon"; Description: "Crea collegamento sul desktop"; Flags: unchecked

[Files]
Source: "{#StudioExe}"; DestDir: "{app}"; Flags: ignoreversion

[InstallDelete]
Type: files; Name: "{app}\WiiRecompLauncher.exe"
Type: files; Name: "{userprograms}\WiiRecomp Launcher.lnk"

[Icons]
Name: "{userprograms}\WiiRecomp Studio"; Filename: "{app}\WiiRecomp_Studio.exe"; WorkingDir: "{app}"; Tasks: startmenuicon
Name: "{userdesktop}\WiiRecomp Studio"; Filename: "{app}\WiiRecomp_Studio.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\WiiRecomp_Studio.exe"; WorkingDir: "{app}"; Flags: nowait; Check: RestartStudio
Filename: "{app}\WiiRecomp_Studio.exe"; WorkingDir: "{app}"; Description: "Avvia WiiRecomp Studio"; Flags: nowait postinstall skipifsilent; Check: not RestartStudio

[Code]
function RestartStudio: Boolean;
begin
  Result := ExpandConstant('{param:RESTARTSTUDIO|0}') = '1';
end;
