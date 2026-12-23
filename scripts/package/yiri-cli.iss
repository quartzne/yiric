#ifndef Version
  #error Version, Programs and Icon are missing: run cmake -P scripts/package.cmake
#endif

[Setup]
AppId={{0EEF7057-8D1E-4F2E-8BC2-4029533AB9D9}
AppName=yiri
AppVersion=v{#Version}
AppVerName=yiri v{#Version}
AppPublisher=quartzne
AppPublisherURL=https://github.com/quartzne/yiric
AppSupportURL=https://github.com/quartzne/yiric/issues
AppUpdatesURL=https://github.com/quartzne/yiric/releases
VersionInfoVersion={#Version}.0.0.0
VersionInfoTextVersion=v{#Version}
VersionInfoProductTextVersion=v{#Version}
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DefaultDirName={localappdata}\Programs\yiri
DisableDirPage=yes
DisableProgramGroupPage=yes
CloseApplications=no
ChangesEnvironment=yes
ChangesAssociations=yes
ShowLanguageDialog=auto
WizardStyle=modern
LicenseFile={#Programs}\LICENSE
SetupIconFile={#Icon}
UninstallDisplayName=yiri
UninstallDisplayIcon={uninstallexe}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "korean"; MessagesFile: "compiler:Languages\Korean.isl"
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[Messages]
english.FinishedLabelNoIcons=yiri is installed. Open a new terminal and try "yiri doctor". It tells you what works on this computer.
korean.FinishedLabelNoIcons=yiri를 설치했습니다. 새 터미널을 열고 "yiri doctor"를 실행해 보세요. 이 컴퓨터에서 무엇이 되는지 알려 줍니다.
japanese.FinishedLabelNoIcons=yiri をインストールしました。新しいターミナルを開いて「yiri doctor」を実行してみてください。このコンピューターで何ができるかを表示します。

[CustomMessages]
english.InstallFailed=yiri was not installed. "yiri install" said:
korean.InstallFailed=yiri를 설치하지 못했습니다. "yiri install"이 알린 내용입니다.
japanese.InstallFailed=yiri をインストールできませんでした。「yiri install」の出力は次のとおりです。
english.UninstallFailed=yiri was not removed completely. "yiri uninstall" said:
korean.UninstallFailed=yiri를 모두 제거하지 못했습니다. "yiri uninstall"이 알린 내용입니다.
japanese.UninstallFailed=yiri を完全には削除できませんでした。「yiri uninstall」の出力は次のとおりです。

[Files]
Source: "{#Programs}\yiric.exe"; Flags: dontcopy
Source: "{#Programs}\yiri.exe"; Flags: dontcopy
Source: "{#Programs}\yiri.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Programs}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Programs}\NOTICE.md"; DestDir: "{app}"; Flags: ignoreversion

[Code]
function SetEnvironmentVariable(Name, Value: String): Boolean;
  external 'SetEnvironmentVariableW@kernel32.dll stdcall setuponly';

function LogAndJoin(const Lines: TArrayOfString): String;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to GetArrayLength(Lines) - 1 do begin
    Log(Lines[I]);
    Result := Result + Lines[I] + #13#10;
  end;
end;

function RunYiri(const Folder, Command: String; var Said: String): Boolean;
var
  ResultCode: Integer;
  Output: TExecOutput;
begin
  Said := '';
  try
    Result := ExecAndCaptureOutput(Folder + '\yiri.exe', Command, Folder, SW_SHOWNORMAL, ewWaitUntilTerminated, ResultCode, Output);
    if Result then begin
      Said := LogAndJoin(Output.StdOut) + LogAndJoin(Output.StdErr);
      Result := ResultCode = 0;
    end else
      Said := SysErrorMessage(ResultCode);
  except
    Result := False;
    Said := GetExceptionMessage;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Said: String;
begin
  Result := '';
  try
    ExtractTemporaryFile('yiric.exe');
    ExtractTemporaryFile('yiri.exe');
  except
    Result := GetExceptionMessage;
  end;
  if Result = '' then begin
    SetEnvironmentVariable('YIRI_YIRIC', ExpandConstant('{tmp}\yiric.exe'));
    if not RunYiri(ExpandConstant('{tmp}'), 'install', Said) then
      Result := CustomMessage('InstallFailed') + #13#10#13#10 + Said;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Said: String;
begin
  if (CurUninstallStep = usUninstall) and FileExists(ExpandConstant('{app}\yiri.exe')) then
    if not RunYiri(ExpandConstant('{app}'), 'uninstall', Said) then begin
      SuppressibleMsgBox(CustomMessage('UninstallFailed') + #13#10#13#10 + Said, mbCriticalError, MB_OK, IDOK);
      Abort;
    end;
end;
