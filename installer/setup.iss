; Inno Setup skript pro PictureViewer.
; Kompilace v CI:  iscc /DAppVersion=0.16 /DSourceDir=..\dist\PictureViewer setup.iss
;
; Uživatelská data (config.ini, profily, cache miniatur) žijí v AppData —
; instalátor se jich nedotýká, aktualizace je tedy zachová. Odinstalátor je
; smaže, jen když to uživatel výslovně potvrdí.

#ifndef AppVersion
  #define AppVersion "0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist\PictureViewer"
#endif

[Setup]
AppId={{8F4B1E5A-9C2D-4E7B-A1F3-6D8E0B2C5A91}
AppName=PictureViewer
AppVersion={#AppVersion}
AppPublisher=Jiri Krejci
AppPublisherURL=https://github.com/iamjk78/PictureViewer_v2
DefaultDirName={autopf}\PictureViewer
DefaultGroupName=PictureViewer
UninstallDisplayIcon={app}\PictureViewer.exe
OutputBaseFilename=PictureViewer-Setup
OutputDir=output
Compression=lzma2
SolidCompression=yes
; Jen 64bitový Windows na x64 (nebo ARM64 s emulací) — exe je x64 a jinde by se nespustilo.
; Qt 6.12 vyžaduje Windows 10 1809.
MinVersion=10.0.17763
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
; Výchozí instalace bez oprávnění správce (do profilu uživatele) — díky tomu
; proběhne i tichá aktualizace (/VERYSILENT) bez UAC dialogu. Uživatel může
; v dialogu zvolit instalaci pro všechny uživatele (vyžaduje správce).
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
; Zavřít běžící aplikaci před instalací (relevantní pro ruční spuštění).
CloseApplications=yes

[Languages]
Name: "czech"; MessagesFile: "compiler:Languages\Czech.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
czech.RemoveUserData=Chcete odstranit také nastavení, profily a mezipaměť náhledů aplikace PictureViewer?%n%nVašich obrázků a dokumentů se to netýká.
english.RemoveUserData=Do you also want to remove PictureViewer settings, profiles and thumbnail cache?%n%nYour pictures and documents are not affected.

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; \
    GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

; Při aktualizaci odstranit knihovny předchozí verze: jiná verze Qt má jiné
; názvy souborů a staré pluginy by se načítaly spolu s novými. Jen vyjmenované
; vzory uvnitř {app} — do složky si mohl uživatel uložit i vlastní soubory.
[InstallDelete]
Type: files; Name: "{app}\Qt6*.dll"
Type: files; Name: "{app}\avcodec-*.dll"
Type: files; Name: "{app}\avformat-*.dll"
Type: files; Name: "{app}\avutil-*.dll"
Type: files; Name: "{app}\swresample-*.dll"
Type: files; Name: "{app}\swscale-*.dll"
Type: files; Name: "{app}\opengl32sw.dll"
Type: files; Name: "{app}\D3Dcompiler_47.dll"
Type: files; Name: "{app}\dxcompiler.dll"
Type: files; Name: "{app}\dxil.dll"
Type: files; Name: "{app}\vc_redist.x64.exe"
Type: files; Name: "{app}\generic\q*.dll"
Type: dirifempty; Name: "{app}\generic"
Type: files; Name: "{app}\iconengines\q*.dll"
Type: dirifempty; Name: "{app}\iconengines"
Type: files; Name: "{app}\imageformats\q*.dll"
Type: dirifempty; Name: "{app}\imageformats"
Type: files; Name: "{app}\multimedia\*mediaplugin.dll"
Type: dirifempty; Name: "{app}\multimedia"
Type: files; Name: "{app}\networkinformation\q*.dll"
Type: dirifempty; Name: "{app}\networkinformation"
Type: files; Name: "{app}\platforms\q*.dll"
Type: dirifempty; Name: "{app}\platforms"
Type: files; Name: "{app}\sqldrivers\q*.dll"
Type: dirifempty; Name: "{app}\sqldrivers"
Type: files; Name: "{app}\styles\q*.dll"
Type: dirifempty; Name: "{app}\styles"
Type: files; Name: "{app}\tls\q*.dll"
Type: dirifempty; Name: "{app}\tls"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; \
    Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\licenses\*"; DestDir: "{app}\licenses"; \
    Flags: ignoreversion recursesubdirs skipifsourcedoesntexist
Source: "..\LICENSE"; DestDir: "{app}\licenses"; DestName: "LICENSE.txt"; \
    Flags: ignoreversion skipifsourcedoesntexist

[Icons]
Name: "{group}\PictureViewer"; Filename: "{app}\PictureViewer.exe"
Name: "{autodesktop}\PictureViewer"; Filename: "{app}\PictureViewer.exe"; \
    Tasks: desktopicon

[Run]
; Ruční instalace: nabídnout spuštění zaškrtávátkem na závěrečné stránce.
Filename: "{app}\PictureViewer.exe"; \
    Description: "{cm:LaunchProgram,PictureViewer}"; \
    Flags: nowait postinstall skipifsilent

; Tichá aktualizace spuštěná z aplikace (UpdateChecker předává /AUTOSTART=1):
; aplikaci po instalaci spustit znovu. Položka výše to nezajistí — má
; skipifsilent, takže se při /VERYSILENT přeskočí a uživateli po aktualizaci
; zůstala aplikace zavřená.
; runasoriginaluser: pokud instalace běží se zvýšenými právy (uživatel dřív
; zvolil instalaci pro všechny uživatele), aplikace se NESMÍ spustit jako
; správce — zapisovala by nastavení a profily do profilu správce.
Filename: "{app}\PictureViewer.exe"; \
    Flags: nowait runasoriginaluser; \
    Check: WantsAutoStart

[Code]
// true, když byl instalátor spuštěn s /AUTOSTART=1 (viz UpdateChecker).
function WantsAutoStart: Boolean;
begin
  Result := ExpandConstant('{param:AUTOSTART|0}') = '1';
end;

// Nastavení a mezipaměti se mažou jen po výslovném souhlasu; tichá odinstalace
// je vždy ponechá. Mezipaměť v uživatelem zvolené složce zůstává.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if (CurUninstallStep <> usPostUninstall) or UninstallSilent then
    Exit;
  if MsgBox(CustomMessage('RemoveUserData'), mbConfirmation,
            MB_YESNO or MB_DEFBUTTON2) = IDYES then
  begin
    DelTree(ExpandConstant('{localappdata}\JiriKrejci\PictureViewer'), True, True, True);
    RemoveDir(ExpandConstant('{localappdata}\JiriKrejci'));
    DelTree(ExpandConstant('{localappdata}\cache\PictureViewer'), True, True, True);
  end;
end;
