#define AppVersion GetEnv("WII_STUDIO_VERSION")
#define StudioExe GetEnv("WII_STUDIO_EXE")
#define LauncherExe GetEnv("WII_LAUNCHER_EXE")
#if AppVersion == "" || StudioExe == "" || LauncherExe == ""
  #error WII_STUDIO_VERSION, WII_STUDIO_EXE and WII_LAUNCHER_EXE must be supplied
#endif

[Setup]
AppId=WiiRecomp.Studio
AppName=WiiRecomp Studio
AppVersion={#AppVersion}
AppPublisher=WiiRecomp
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
Name: "desktopicon"; Description: "Crea collegamento sul desktop"; Flags: unchecked

[Files]
Source: "{#StudioExe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#LauncherExe}"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{userprograms}\WiiRecomp Studio"; Filename: "{app}\WiiRecomp_Studio.exe"; WorkingDir: "{app}"
Name: "{userprograms}\WiiRecomp Launcher"; Filename: "{app}\WiiRecompLauncher.exe"; WorkingDir: "{app}"
Name: "{userdesktop}\WiiRecomp Studio"; Filename: "{app}\WiiRecomp_Studio.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\WiiRecomp_Studio.exe"; WorkingDir: "{app}"; Flags: nowait; Check: RestartStudio
Filename: "{app}\WiiRecomp_Studio.exe"; WorkingDir: "{app}"; Description: "Avvia WiiRecomp Studio"; Flags: nowait postinstall skipifsilent; Check: not RestartStudio

[Code]
function RestartStudio: Boolean;
begin
  Result := ExpandConstant('{param:RESTARTSTUDIO|0}') = '1';
end;
