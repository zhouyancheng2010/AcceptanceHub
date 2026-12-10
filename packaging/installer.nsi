; ============================================================================
; AcceptanceHub NSIS 安装器（setup.exe）
;
;   用户级安装：%LOCALAPPDATA%\AcceptanceHub，全程不请求管理员（RequestExecutionLevel user）
;   中文界面；创建开始菜单 + 桌面快捷方式；写入 HKCU 卸载项；安装完成后可立即启动
;
; 由 scripts/pack-nsis.ps1 调用，宏来源：
;   /DCTX_VERSION=1.0.0          /DCTX_BUILDID=564e39b-20261210-1614
;   /DSTAGE=<payload 目录>        /DOUTFILE=<输出 setup.exe 路径>
; ============================================================================

Unicode true
SetCompressor /SOLID lzma
SetCompressorDictSize 32

!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "WinVer.nsh"

!ifndef CTX_VERSION
  !define CTX_VERSION "1.0.0"
!endif
!ifndef CTX_BUILDID
  !define CTX_BUILDID "dev-local"
!endif
!ifndef STAGE
  !error "缺少 /DSTAGE=<payload 目录>"
!endif
!ifndef OUTFILE
  !define OUTFILE "AcceptanceHub-setup.exe"
!endif

Name "AcceptanceHub ${CTX_VERSION}"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\AcceptanceHub"
InstallDirRegKey HKCU "Software\AcceptanceHub" "InstallDir"
RequestExecutionLevel user
BrandingText "AcceptanceHub ${CTX_VERSION} (${CTX_BUILDID})"
ShowInstDetails show
ShowUninstDetails show
XPStyle on

VIProductVersion "${CTX_VERSION}.0"
VIAddVersionKey /LANG=2052 "ProductName" "AcceptanceHub 验收与体检控制台"
VIAddVersionKey /LANG=2052 "FileDescription" "AcceptanceHub 安装程序"
VIAddVersionKey /LANG=2052 "FileVersion" "${CTX_VERSION}"
VIAddVersionKey /LANG=2052 "ProductVersion" "${CTX_VERSION} (${CTX_BUILDID})"
VIAddVersionKey /LANG=2052 "CompanyName" "AcceptanceHub"
VIAddVersionKey /LANG=2052 "LegalCopyright" "内部交付物"

; ---------------------------------------------------------------- 界面（中文）
!define MUI_ABORTWARNING
!define MUI_ICON "${NSISDIR}\Contrib\Graphics\Icons\modern-install.ico"
!define MUI_UNICON "${NSISDIR}\Contrib\Graphics\Icons\modern-uninstall.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "${NSISDIR}\Contrib\Graphics\Wizard\win.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "${NSISDIR}\Contrib\Graphics\Wizard\win.bmp"

!define MUI_WELCOMEPAGE_TITLE "安装 AcceptanceHub ${CTX_VERSION}"
!define MUI_WELCOMEPAGE_TEXT "本向导将把 AcceptanceHub 安装到当前用户目录：$\r$\n$\r$\n  $LOCALAPPDATA\AcceptanceHub$\r$\n$\r$\n· 免管理员权限（用户级安装，不改系统目录、不写 HKLM）$\r$\n· 数据库保存在安装目录的 data\ 子目录$\r$\n· 卸载时默认保留 data\（可自行选择删除）$\r$\n$\r$\n构建版本：${CTX_BUILDID}$\r$\n$\r$\n点击「下一步」继续。"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES

!define MUI_FINISHPAGE_RUN "$INSTDIR\启动.cmd"
!define MUI_FINISHPAGE_RUN_TEXT "安装完成后立即启动 AcceptanceHub"
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\说明.txt"
!define MUI_FINISHPAGE_SHOWREADME_TEXT "查看使用说明（说明.txt）"
!define MUI_FINISHPAGE_LINK "访问地址：http://127.0.0.1:18080/（启动后由程序自动选择实际端口）"
!define MUI_FINISHPAGE_LINK_LOCATION "http://127.0.0.1:18080/"
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"

; ---------------------------------------------------------------- 安装
Function .onInit
  ${IfNot} ${AtLeastWin10}
    MessageBox MB_ICONSTOP "AcceptanceHub 需要 Windows 10 或更高版本（x64）。"
    Abort
  ${EndIf}

  ; 已有安装则确认覆盖（data\ 保留）；进程检测交给 启动.ps1（pid 文件）
  ${If} ${FileExists} "$INSTDIR\accepthub-server.exe"
    MessageBox MB_OKCANCEL|MB_ICONINFORMATION "检测到已安装的 AcceptanceHub：$\r$\n  $INSTDIR$\r$\n$\r$\n继续将覆盖程序文件（data\ 中的数据库会保留）。是否继续？" IDOK +2
    Abort
  ${EndIf}
FunctionEnd

Section "AcceptanceHub 程序" SecMain
  SectionIn RO
  SetOutPath "$INSTDIR"
  SetOverwrite on

  ; payload：exe / db\ / web\ / nginx\ / 启动.cmd / 启动.ps1 / 停止.cmd / 说明.txt / VERSION.txt
  File /r "${STAGE}\*.*"

  ; 用户数据目录（升级/卸载默认保留）
  CreateDirectory "$INSTDIR\data"
  CreateDirectory "$INSTDIR\data\logs"
  CreateDirectory "$INSTDIR\data\run"
  CreateDirectory "$INSTDIR\data\temp"

  WriteRegStr HKCU "Software\AcceptanceHub" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "Software\AcceptanceHub" "Version" "${CTX_VERSION}"
  WriteRegStr HKCU "Software\AcceptanceHub" "BuildId" "${CTX_BUILDID}"

  ; 卸载项（HKCU：用户级，不触发 UAC）
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "DisplayName" "AcceptanceHub ${CTX_VERSION}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "DisplayVersion" "${CTX_VERSION}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "DisplayIcon" "$INSTDIR\accepthub-server.exe"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "Publisher" "AcceptanceHub"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "Comments" "BUILD_ID=${CTX_BUILDID}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "BuildId" "${CTX_BUILDID}"
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "NoModify" 1
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub" "NoRepair" 1

  WriteUninstaller "$INSTDIR\uninstall.exe"

  ; 快捷方式（指向 启动.cmd，图标取后端 exe）
  CreateDirectory "$SMPROGRAMS\AcceptanceHub"
  CreateShortCut "$SMPROGRAMS\AcceptanceHub\AcceptanceHub.lnk" "$INSTDIR\启动.cmd" "" "$INSTDIR\accepthub-server.exe" 0
  CreateShortCut "$SMPROGRAMS\AcceptanceHub\停止 AcceptanceHub.lnk" "$INSTDIR\停止.cmd" "" "$INSTDIR\accepthub-server.exe" 0
  CreateShortCut "$SMPROGRAMS\AcceptanceHub\卸载 AcceptanceHub.lnk" "$INSTDIR\uninstall.exe"
  CreateShortCut "$DESKTOP\AcceptanceHub.lnk" "$INSTDIR\启动.cmd" "" "$INSTDIR\accepthub-server.exe" 0

  DetailPrint "已安装到 $INSTDIR（BUILD_ID=${CTX_BUILDID}）"
SectionEnd

Section "开始菜单与桌面快捷方式" SecShortcuts
  ; 快捷方式在 SecMain 里已创建；保留空节便于以后拆分
SectionEnd

; ---------------------------------------------------------------- 卸载
Section "Uninstall"
  ; 先停服务（若还在跑）
  ${If} ${FileExists} "$INSTDIR\data\nginx.conf"
    ExecWait '"$INSTDIR\nginx\nginx.exe" -p "$INSTDIR\nginx" -c "$INSTDIR\data\nginx.conf" -s quit'
  ${EndIf}
  ${If} ${FileExists} "$INSTDIR\data\run\backend.pid"
    FileOpen $9 "$INSTDIR\data\run\backend.pid" r
    FileRead $9 $8
    FileClose $9
    ExecWait 'taskkill /PID $8 /T /F'
  ${EndIf}

  Delete "$DESKTOP\AcceptanceHub.lnk"
  Delete "$SMPROGRAMS\AcceptanceHub\AcceptanceHub.lnk"
  Delete "$SMPROGRAMS\AcceptanceHub\停止 AcceptanceHub.lnk"
  Delete "$SMPROGRAMS\AcceptanceHub\卸载 AcceptanceHub.lnk"
  RMDir "$SMPROGRAMS\AcceptanceHub"

  ; 程序文件（不含 data\）
  Delete "$INSTDIR\accepthub-server.exe"
  Delete "$INSTDIR\启动.cmd"
  Delete "$INSTDIR\启动.ps1"
  Delete "$INSTDIR\停止.cmd"
  Delete "$INSTDIR\说明.txt"
  Delete "$INSTDIR\VERSION.txt"
  Delete "$INSTDIR\uninstall.exe"
  RMDir /r "$INSTDIR\db"
  RMDir /r "$INSTDIR\web"
  RMDir /r "$INSTDIR\nginx"

  DeleteRegKey HKCU "Software\AcceptanceHub"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\AcceptanceHub"

  ; 数据目录单独确认：默认保留，避免误删业务数据（静默卸载一律保留）
  IfSilent KeepData
  MessageBox MB_YESNO|MB_ICONQUESTION "是否同时删除数据目录？$\r$\n$\r$\n  $INSTDIR\data$\r$\n$\r$\n选择「否」将保留账号与业务数据（推荐）。" IDNO KeepData
  RMDir /r "$INSTDIR\data"
KeepData:
  RMDir "$INSTDIR"
SectionEnd
