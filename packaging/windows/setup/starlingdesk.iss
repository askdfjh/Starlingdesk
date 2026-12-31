; Starlingdesk Windows 安装器（Inno Setup 6.3+）
; 交互式向导：欢迎页 → 目录选择 → 进度 → 完成，用户全程可见。
; 产物：dist\win\Starlingdesk-Setup.exe
; 构建：先运行 build-win.sh 组装 dist\win\Starlingdesk\ 载荷，再执行
;       iscc packaging/windows/setup/starlingdesk.iss  （Windows 上）
;
; 前置载荷（由 build-win.sh 产出，本脚本直接引用，不再打 payload.zip）：
;   dist\win\Starlingdesk\Starlingdesk.exe + Qt DLL + 运行库 + Qt 插件
;   dist\win\Starlingdesk\bin\tailscale*.exe + wintun.dll
;   dist\win\Starlingdesk\bin\sunshine\  bin\moonlight\

#define MyAppName "Starlingdesk"
#define MyAppVersion "1.0.6"
#define MyAppExeName "Starlingdesk.exe"
; 仓库根目录（本文件在 packaging/windows/setup/ 下）
#define ROOT "..\..\.."

[Setup]
AppId={{7A3E9C51-2D46-4B08-9F1E-A5C80D72B314}}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppName}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
; 用户可在向导里自行修改安装目录（不再锁死）
; 本机 Inno 为 6.0.2，只认 x64（x64compatible 需 6.3+）
ArchitecturesInstallIn64BitMode=x64
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
PrivilegesRequired=admin
OutputDir={#ROOT}\dist\win
OutputBaseFilename=Starlingdesk-Setup
ChangesAssociations=yes
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\starlingdesk.ico

[Languages]
; 自带语言包不含中文时退回英文，避免构建机差异导致编译失败
#if FileExists(CompilerPath + "Languages\ChineseSimplified.isl")
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
#else
Name: "english"; MessagesFile: "compiler:Default.isl"
#endif

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式(&D)"; \
    GroupDescription: "附加任务："

[Files]
; 安装前若文件被占用会提示关闭（CloseApplications 默认开启）
Source: "{#ROOT}\dist\win\Starlingdesk\*"; DestDir: "{app}"; \
    Flags: ignoreversion recursesubdirs createallsubdirs

[Dirs]
; Starlingdesk 数据目录放开给普通用户（Sunshine 配置已迁到用户 LocalAppData）
Name: "{commonappdata}\Starlingdesk"; Permissions: users-modify
; Windows 版 Sunshine 启动 apply_config() 时仍会固定尝试创建 <exe目录>\config
Name: "{app}\bin\sunshine\config"; Permissions: users-modify

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; \
    Tasks: desktopicon

[Registry]
; 双击 .starling 配置文件直接导入
Root: HKCR; Subkey: ".starling"; ValueType: string; ValueName: ""; ValueData: "Starlingdesk.Config"; Flags: uninsdeletevalue
Root: HKCR; Subkey: "Starlingdesk.Config"; ValueType: string; ValueName: ""; ValueData: "Starlingdesk 服务器配置"; Flags: uninsdeletekey
Root: HKCR; Subkey: "Starlingdesk.Config\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\starlingdesk.ico"
Root: HKCR; Subkey: "Starlingdesk.Config\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
; 点击 starlingdesk:// 分享口令链接直接唤起
Root: HKCR; Subkey: "starlingdesk"; ValueType: string; ValueName: ""; ValueData: "URL:Starlingdesk Protocol"; Flags: uninsdeletekey
Root: HKCR; Subkey: "starlingdesk"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""
Root: HKCR; Subkey: "starlingdesk\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\starlingdesk.ico"
Root: HKCR; Subkey: "starlingdesk\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""

[Run]
; UIAccess：把随包的自签代码签名证书装进本机受信任根与受信任发布者，
; Windows 才会给带 uiAccess=true 的 Starlingdesk.exe 授予 UIAccess（操作 UAC 管理员确认框）
Filename: "certutil.exe"; Parameters: "-addstore -f Root ""{app}\starlingdesk-codesign.cer"""; \
    Flags: runhidden; StatusMsg: "安装 UIAccess 代码签名证书..."
Filename: "certutil.exe"; Parameters: "-addstore -f TrustedPublisher ""{app}\starlingdesk-codesign.cer"""; \
    Flags: runhidden
; runasoriginaluser：必须以普通用户身份启动，走资源管理器/AppInfo 的 UIAccess 校验路径；
; 以安装器的高权限直接拉起会绕过 AppInfo，拿不到 UIAccess
Filename: "{app}\{#MyAppExeName}"; Description: "启动 {#MyAppName}"; \
    Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallRun]
; 卸载时清掉本产品的自签证书（按 Subject 精确匹配，不碰其它证书）
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -Command ""Get-ChildItem Cert:\LocalMachine\Root,Cert:\LocalMachine\TrustedPublisher -ErrorAction SilentlyContinue | Where-Object {{ $_.Subject -like '*Starlingdesk Code Signing*' }} | Remove-Item -Force -ErrorAction SilentlyContinue"""; \
    Flags: runhidden; RunOnceId: "DelCodeSignCert"
Filename: "{app}\bin\tailscaled.exe"; Parameters: "uninstall-system-daemon"; \
    Flags: runhidden; RunOnceId: "DelSvc"
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=Starlingdesk-Tailscaled"; \
    Flags: runhidden; RunOnceId: "DelFw1"
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=Starlingdesk-Sunshine"; \
    Flags: runhidden; RunOnceId: "DelFw2"
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=Starlingdesk-App"; \
    Flags: runhidden; RunOnceId: "DelFw3"
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=Starlingdesk-Ports-TCP"; \
    Flags: runhidden; RunOnceId: "DelFw4"
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=Starlingdesk-Ports-UDP"; \
    Flags: runhidden; RunOnceId: "DelFw5"

[UninstallDelete]
Type: filesandordirs; Name: "{commonappdata}\Starlingdesk"
; 网络层（tailscaled）自己的数据目录
Type: filesandordirs; Name: "{commonappdata}\Starling"
; 旧产品名遗留的数据目录
Type: filesandordirs; Name: "{commonappdata}\RemoteDesk"

[Code]
const
  // 网络层服务名（third_party/tailscale 已改品牌为 Starling，
  // 与上游 tailscaled_windows.go 的 serviceName 常量保持一致）
  ServiceName = 'Starling';
  // 旧版安装器注册的服务名（升级场景需清理）
  LegacyServiceName = 'Tailscale';

// ===== 冲突检测：已安装的官方 Tailscale / Sunshine 与本产品撞服务名/撞端口 =====

// 官方 Tailscale 客户端：注册表卸载项（HKLM/HKCU/32 位视图）+ 安装目录
function OfficialTailscaleFound: Boolean;
begin
  Result :=
    RegKeyExists(HKLM, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Tailscale') or
    RegKeyExists(HKLM, 'SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Tailscale') or
    RegKeyExists(HKCU, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Tailscale') or
    DirExists(ExpandConstant('{pf}\Tailscale'));
end;

// 官方 Sunshine：注册表卸载项 + 安装目录 + SunshineService 服务
// （与我们撞被控端口段 47984-48010，且服务名 SunshineService 与本产品无冲突但端口必冲突）
function OfficialSunshineFound: Boolean;
begin
  Result :=
    RegKeyExists(HKLM, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Sunshine') or
    RegKeyExists(HKLM, 'SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Sunshine') or
    RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\SunshineService') or
    DirExists(ExpandConstant('{pf}\Sunshine'));
end;

function InitializeSetup: Boolean;
var
  Conflicts: string;
begin
  Result := True;
  Conflicts := '';

  if OfficialTailscaleFound then
    Conflicts := Conflicts + '·  Tailscale 官方客户端（与本产品固定 UDP 41641 端口/路由冲突）' + #13#10;
  if OfficialSunshineFound then
    Conflicts := Conflicts + '·  Sunshine 官方版（与本产品共用被控端口段 47984-48010）' + #13#10;

  if Conflicts <> '' then
  begin
    MsgBox(
      '检测到以下软件与 Starlingdesk 冲突，请先卸载它们，再重新运行本安装器：' + #13#10#13#10 +
      Conflicts + #13#10 +
      '安装已取消，未对系统做任何更改。', 
      mbCriticalError, MB_OK);
    Result := False; // 有冲突：中止安装，不进入向导
  end;
  // 没冲突：正常继续，进入安装向导
end;

// 执行命令，隐藏窗口，等待结束。返回退出码（失败返回 -1）
function RunHidden(const Exe, Params: string): Integer;
var
  R: Integer;
begin
  Result := -1;
  if Exec(Exe, Params, '', SW_HIDE, ewWaitUntilTerminated, R) then
    Result := R;
end;

// 服务存在且 binPath 指向我们的安装目录时停掉并删除；返回是否为我们的旧服务
// 只认 binPath 归属，不会误删同名的官方 Tailscale 服务
function StopOurService(const AName: string): Boolean;
var
  ImgPath, AppDir: string;
begin
  Result := False;
  AppDir := ExpandConstant('{app}');
  // 直接读注册表 ImagePath（原生 Unicode），避免 sc qc 的 GBK 输出在中文安装路径下匹配失败
  if RegQueryStringValue(HKLM, 'SYSTEM\CurrentControlSet\Services\' + AName, 'ImagePath', ImgPath) then
  begin
    if Pos(Uppercase(AppDir), Uppercase(ImgPath)) > 0 then
    begin
      Result := True;
      RunHidden('sc.exe', 'stop ' + AName);
      RunHidden('sc.exe', 'delete ' + AName);
    end;
  end;
end;

// 等服务真停下来（sc query 出现 STOPPED 或消失），最多 10 秒
procedure WaitForServiceStop(const AName: string);
var
  TmpFile, Cmd: string;
  Buf: AnsiString;
  R, I: Integer;
begin
  TmpFile := ExpandConstant('{tmp}\rd-svc.txt');
  for I := 1 to 10 do
  begin
    Cmd := '/C sc query ' + AName + ' > "' + TmpFile + '" 2>&1';
    Exec(ExpandConstant('{cmd}'), Cmd, '', SW_HIDE, ewWaitUntilTerminated, R);
    // 服务不存在（sc query 报 1060）也算停了
    if LoadStringFromFile(TmpFile, Buf) and
       ((Pos('STOPPED', String(Buf)) > 0) or (Pos('1060', String(Buf)) > 0)) then
      Break;
    Sleep(1000);
  end;
  DeleteFile(TmpFile);
end;

// 安装前：关掉旧实例与服务，避免文件被锁
function PrepareToInstall(var NeedsRestart: Boolean): string;
begin
  Result := '';
  RunHidden('taskkill.exe', '/IM Starlingdesk.exe /F');
  // 旧版产品名是 RemoteDesk，升级时也要先杀掉，避免文件被锁
  RunHidden('taskkill.exe', '/IM RemoteDesk.exe /F');
  RunHidden('taskkill.exe', '/IM sunshine.exe /F');
  // 旧版（Go 安装器时代）服务名是 Tailscale；当前是 Starling。只清指向我们目录的
  if StopOurService(LegacyServiceName) then
    WaitForServiceStop(LegacyServiceName);
  if StopOurService(ServiceName) then
    WaitForServiceStop(ServiceName);
  Sleep(500);
end;

// 安装完成：服务注册、端口固定、防火墙放行
procedure CurStepChanged(CurStep: TSetupStep);
var
  App, Tailscaled, Sunshine: string;
  OldStateDir, NewStateDir, OldStateFile, NewStateFile: string;
begin
  if CurStep <> ssPostInstall then
    Exit;

  App := ExpandConstant('{app}');
  DeleteFile(App + '\bin\tailscaled.exe.orig-bak');
  Tailscaled := App + '\bin\tailscaled.exe';
  Sunshine := App + '\bin\sunshine\sunshine.exe';

  // 状态目录统一到 {commonappdata}\Starling，与官方 Tailscale 目录隔离
  OldStateDir := ExpandConstant('{commonappdata}') + '\Tailscale';
  NewStateDir := ExpandConstant('{commonappdata}') + '\Starling';
  OldStateFile := OldStateDir + '\server-state.conf';
  NewStateFile := NewStateDir + '\server-state.conf';
  ForceDirectories(NewStateDir);
  // 收紧新目录 ACL（仅 SYSTEM 与 Administrators 完全控制，普通用户不可读私钥）
  RunHidden('icacls.exe', '"' + NewStateDir + '" /inheritance:r /grant:r *S-1-5-18:(OI)(CI)F *S-1-5-32-544:(OI)(CI)F');
  // 旧版未指定 --state 时状态落在 ProgramData\Tailscale：仅在目标不存在时复制迁移，
  // 覆盖安装不丢登录态与节点 IP；旧目录保留不动，留作冷备份（新版不再读写它）
  if (not FileExists(NewStateFile)) and FileExists(OldStateFile) then
    CopyFile(OldStateFile, NewStateFile, False);

  // 网络层注册为系统服务（服务已存在时该命令会失败，忽略即可）
  RunHidden(Tailscaled, 'install-system-daemon');
  // 固定 UDP 41641：随机端口打洞基本必然失败只能靠中继
  // binPath 整体必须包一层引号，否则 sc 会在路径空格处截断，--port 丢失；
  // --state 显式指定独立状态文件，子进程透传修复后会解析它
  RunHidden('sc.exe', 'config ' + ServiceName + ' binPath= "\"' + Tailscaled + '\" --port=41641 --state=' + NewStateFile + '"');
  RunHidden('sc.exe', 'start ' + ServiceName);

  // 防火墙：可执行程序 + 被控端口段（TCP 47984-48010 / UDP 47998-48000）
  // 先清旧产品名（RemoteDesk-*）遗留的规则，再按新名重建
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=RemoteDesk-Tailscaled');
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=RemoteDesk-Sunshine');
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=RemoteDesk-RemoteDesk');
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=RemoteDesk-Ports-TCP');
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=RemoteDesk-Ports-UDP');
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=Starlingdesk-Tailscaled');
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=Starlingdesk-Sunshine');
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=Starlingdesk-App');
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=Starlingdesk-Ports-TCP');
  RunHidden('netsh.exe', 'advfirewall firewall delete rule name=Starlingdesk-Ports-UDP');
  // Tailscaled 需要公网/局域网 UDP 打洞，保持全网放行；被控端、主程序互传与端口段仅允许 Starling 虚拟网段（100.64.0.0/10）
  RunHidden('netsh.exe', 'advfirewall firewall add rule name=Starlingdesk-Tailscaled dir=in action=allow program="' + Tailscaled + '" enable=yes profile=any');
  RunHidden('netsh.exe', 'advfirewall firewall add rule name=Starlingdesk-Sunshine dir=in action=allow program="' + Sunshine + '" remoteip=100.64.0.0/10 enable=yes profile=any');
  RunHidden('netsh.exe', 'advfirewall firewall add rule name=Starlingdesk-App dir=in action=allow program="' + App + '\Starlingdesk.exe" remoteip=100.64.0.0/10 enable=yes profile=any');
  RunHidden('netsh.exe', 'advfirewall firewall add rule name=Starlingdesk-Ports-TCP dir=in action=allow protocol=TCP localport=47984-48010 remoteip=100.64.0.0/10 enable=yes profile=any');
  RunHidden('netsh.exe', 'advfirewall firewall add rule name=Starlingdesk-Ports-UDP dir=in action=allow protocol=UDP localport=47998-48010 remoteip=100.64.0.0/10 enable=yes profile=any');

  // Sunshine Web 凭据不在这里写：口令由账号服务在登录时下发，
  // 壳启动被控端前用 `sunshine --creds` 写入，安装包内不含任何固定凭据。
end;

// 目录页校验：UIAccess 只对位于 Program Files 等管理员专属目录的已签名程序生效，
// 装到其它目录时 Windows 不会授予 UIAccess（远程无法操作管理员窗口或非安全桌面 UAC 确认框）
function NextButtonClick(CurPageID: Integer): Boolean;
var
  PfPrefix, SelectedDir: string;
begin
  Result := True;
  if CurPageID = wpSelectDir then
  begin
    PfPrefix := AddBackslash(Uppercase(ExpandConstant('{autopf}')));
    SelectedDir := AddBackslash(Uppercase(WizardDirValue));
    if Pos(PfPrefix, SelectedDir) <> 1 then
    begin
      if MsgBox('安装目录不在 ' + ExpandConstant('{autopf}') + ' 下。' + #13#10#13#10 +
                'Windows 只对安装在 Program Files 等安全目录的已签名程序启用 UIAccess，' +
                '装在其它目录时远程将无法操作管理员窗口或非变暗模式下的 UAC 确认框。' + #13#10#13#10 +
                '仍要继续安装吗？',
                mbConfirmation, MB_YESNO) = IDNO then
        Result := False;
    end;
  end;
end;
