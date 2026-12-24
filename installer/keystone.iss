; Windows installer for Keystone.  Build the Release VST3 first, then:  ISCC installer\keystone.iss
#ifndef AppVer
  #define AppVer "1.1.0"
#endif

[Setup]
AppId={{980EF12A-2C9C-4831-BB43-0321E67B635E}
AppName=Keystone
AppVersion={#AppVer}
AppPublisher=deadlyAman
DefaultDirName={autocf64}\VST3\Keystone.vst3
UninstallFilesDir={autopf64}\deadlyAman\Keystone
DisableDirPage=yes
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=commandline
OutputDir=..\dist
OutputBaseFilename=Keystone-{#AppVer}-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "..\build\Keystone_artefacts\Release\VST3\Keystone.vst3\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Messages]
FinishedLabel=Keystone is installed. In FL Studio: Options, Manage plugins, Find installed plugins.
