; Installeur de rvfCubaseLayout (Inno Setup 6), construit en local par
;   cmake --build build --config Release --target installer
; Résultat : dist\rvfCubaseLayout_setup_<version>.exe (dist\ est ignoré par git).

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef OutDir
  #define OutDir "..\dist"
#endif
; Fichiers compilés (passés par CMake ; valeurs par défaut pour une compilation à la main avec ISCC)
#ifndef LayoutDll
  #define LayoutDll "..\build\Release\reaper_rvfCubaseLayout.dll"
#endif
#ifndef SrcDir
  #define SrcDir ".."
#endif
#define BuildDate GetDateTimeString('yyyy-mm-dd', '-', '')

[Setup]
; Identifiant fixe : une nouvelle version remplace la précédente (même entrée dans Applications)
AppId=rvfCubaseLayout
AppName=rvfCubaseLayout
AppVersion={#AppVersion} ({#BuildDate})
AppVerName=rvfCubaseLayout {#AppVersion} ({#BuildDate})
AppPublisher=rvf
; Le dossier choisi est le dossier de ressources de REAPER (Options > Show REAPER resource path) :
; à changer seulement pour un REAPER portable
DefaultDirName={userappdata}\REAPER
DirExistsWarning=no
AppendDefaultDirName=no
DisableProgramGroupPage=yes
UsePreviousAppDir=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutDir}
OutputBaseFilename=rvfCubaseLayout_setup_{#AppVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; Désinstalleur rangé avec nos réglages, pas à la racine du dossier de REAPER
UninstallFilesDir={app}\rvfCubaseLayout\uninstall
UninstallDisplayName=rvfCubaseLayout
CloseApplications=no

[InstallDelete]
; Ancien nom du projet : chargerait les mêmes actions en double
Type: files; Name: "{app}\UserPlugins\reaper_rvfStudio.dll"

[Files]
Source: "{#LayoutDll}";    DestDir: "{app}\UserPlugins"; Flags: ignoreversion
Source: "{#SrcDir}\LICENSE"; DestDir: "{app}\rvfCubaseLayout"; Flags: ignoreversion
Source: "{#SrcDir}\THIRD_PARTY_NOTICES.txt"; DestDir: "{app}\rvfCubaseLayout"; Flags: ignoreversion

[Code]
// Un programme est-il lancé ? (WMI ; en cas d'erreur on suppose que non)
function IsRunning(ExeName: String): Boolean;
var
  Locator, Service, Found: Variant;
begin
  Result := False;
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Found := Service.ExecQuery('SELECT ProcessId FROM Win32_Process WHERE Name = ''' + ExeName + '''');
    Result := Found.Count > 0;
  except
  end;
end;

// Les fichiers ouverts sont verrouillés : on demande de fermer REAPER avant de copier
function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if IsRunning('reaper.exe') then
    Result := 'REAPER is running. Close REAPER, then click Back and Next to try again.'
  // Extension sous son ancien nom déjà là : les deux DLL enregistreraient les mêmes actions. On ne la supprime pas nous-mêmes
  else if FileExists(ExpandConstant('{app}\UserPlugins\reaper_rvfReaperLayout.dll')) then
    Result := 'reaper_rvfReaperLayout.dll is already in the UserPlugins folder. Both extensions register the same actions: '
      + 'move it out of this folder, then click Back and Next to try again.';
end;

function InitializeUninstall(): Boolean;
begin
  Result := True;
  if IsRunning('reaper.exe') then
  begin
    MsgBox('REAPER is running. Close REAPER before uninstalling.', mbError, MB_OK);
    Result := False;
  end;
end;
