[Setup]
AppId=ObsDynamicDelay
AppName=Dynamic Delay for OBS Studio
AppVersion={#PluginVersion}
AppPublisher=Dynamic Delay contributors
DefaultDirName={commonappdata}\obs-studio\plugins\obs-dynamic-delay
DisableProgramGroupPage=yes
DisableDirPage=no
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=commandline
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#ArtifactDir}
OutputBaseFilename=obs-dynamic-delay-{#PluginVersion}-Windows-x64-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
LicenseFile={#PluginDir}\LICENSE
CloseApplications=yes
RestartApplications=no
UninstallDisplayName=Dynamic Delay for OBS Studio

[Files]
Source: "{#PluginDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
