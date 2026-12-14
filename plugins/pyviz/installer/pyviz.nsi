; pyviz 音频可视化 —— OBS 插件 Windows 安装向导
; 编译：makensis -DVER=0.1.0 -DDLL=<pyviz.dll> -DDATA=<data/pyviz> -DOUTFILE=<exe> pyviz.nsi

Unicode true
SetCompressor /SOLID lzma
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"

!ifndef VER
  !define VER "0.1.0"
!endif
!ifndef DLL
  !define DLL "..\bin\64bit\pyviz.dll"
!endif
!ifndef DATA
  !define DATA "..\data\pyviz"
!endif
!ifndef OUTFILE
  !define OUTFILE "pyviz-OBS-plugin-${VER}-win64-setup.exe"
!endif

!define APPNAME "pyviz 音频可视化"
!define SHORTNAME "pyviz"
!define PLUGNAME "pyviz"
!define PUBLISHER "xxjsynjd"
!define REGUNINST "Software\Microsoft\Windows\CurrentVersion\Uninstall\pyviz-OBS-plugin"

Name "${APPNAME}"
BrandingText "${APPNAME} v${VER} (OBS x64)"
OutFile "${OUTFILE}"
RequestExecutionLevel admin
InstallDir "$APPDATA\obs-studio\plugins\${PLUGNAME}"
InstallDirRegKey HKLM "${REGUNINST}" "InstallLocation"
ShowInstDetails show
ShowUninstDetails show

VIProductVersion "${VER}.0"
VIAddVersionKey "ProductName" "${APPNAME}"
VIAddVersionKey "FileDescription" "OBS Studio 音频可视化插件安装程序"
VIAddVersionKey "FileVersion" "${VER}"
VIAddVersionKey "ProductVersion" "${VER}"
VIAddVersionKey "LegalCopyright" "GPL-2.0"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "安装 ${APPNAME}"
!define MUI_WELCOMEPAGE_TEXT "这个向导会把「媒体源(高级)」（音频可视化，源 ID pyviz_source）装进 OBS Studio。$\r$\n$\r$\n装好后 OBS 里 来源 -> + -> 媒体源(高级)，13 个可视化模块开箱可用。$\r$\n$\r$\n插件目录：$\r$\n$INSTDIR$\r$\n$\r$\n布局编辑器为 Win32 原生实现（不依赖 Qt）：属性页里点「编辑界面布局...」直接打开，可拖拽/缩放/吸附/改层级。"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH

!insertmacro MUI_LANGUAGE "SimpChinese"

Var OBSDIR

Function .onInit
  SetShellVarContext all          ; $APPDATA 指向 C:\ProgramData
  ReadRegStr $0 HKLM "SOFTWARE\OBS Studio" "InstallLocation"
  ${If} $0 == ""
    ReadRegStr $0 HKLM "SOFTWARE\WOW6432Node\OBS Studio" "InstallLocation"
  ${EndIf}
  ${If} $0 != ""
    StrCpy $OBSDIR $0
  ${Else}
    StrCpy $OBSDIR ""
    MessageBox MB_OK|MB_ICONINFORMATION "没能从注册表里找到 OBS Studio。$\r$\n$\r$\n这不影响安装：插件会装进全局插件目录，OBS 启动时自动扫描。$\r$\n如果你用的是便携版，装完后把 pyviz 文件夹复制到 $\"<便携版目录>\obs-plugins\$\" 并把 data\pyviz 放到 $\"<便携版目录>\data\obs-plugins\pyviz$\" 即可。"
  ${EndIf}
  ReadRegStr $1 HKLM "${REGUNINST}" "InstallLocation"
  ${If} $1 != ""
    StrCpy $INSTDIR $1
  ${EndIf}
FunctionEnd

Section "OBS 插件（必需）" SEC_CORE
  SectionIn RO
  SetOutPath "$INSTDIR\bin\64bit"
  Delete "$INSTDIR\bin\64bit\pyviz.dll"
  File "${DLL}"
  SetOutPath "$INSTDIR\data\pyviz"
  File /r "${DATA}\*.*"
  SetOutPath "$INSTDIR"
  FileOpen $9 "$INSTDIR\安装说明.txt" w
  FileWriteUTF16LE $9 "pyviz 音频可视化（OBS 插件）v${VER} —— Windows x64$\r$\n$\r$\n1. 已装到：$INSTDIR$\r$\n   bin\64bit\pyviz.dll + data\pyviz\（effect 与语言文件）$\r$\n2. 重启 OBS（完全退出再打开）$\r$\n3. 来源 -> + -> 媒体源(高级)，选媒体文件后调可视化参数$\r$\n$\r$\n布局编辑器：属性页「编辑界面布局...」打开 Win32 原生编辑器（无 Qt 依赖），$\r$\n可拖拽/8向缩放/吸附/层级(上·下·顶·底)/旋转/九宫格对齐/铺满/复位；$\r$\n回车保存、Esc 取消回滚。参数编辑与裁剪四边仍走属性页。$\r$\n$\r$\n若 OBS 提示加载失败，把日志 %APPDATA%\obs-studio\logs\ 最新文件发到$\r$\nhttps://github.com/xxjsynjd/Python-Audio-to-Video-Visualizer-Tools-OBS-Edition/issues$\r$\n$\r$\nGPL-2.0 许可，源码同上仓库。$\r$\n"
  FileClose $9
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  WriteRegStr HKLM "${REGUNINST}" "DisplayName" "${APPNAME}（OBS 插件）"
  WriteRegStr HKLM "${REGUNINST}" "DisplayVersion" "${VER}"
  WriteRegStr HKLM "${REGUNINST}" "Publisher" "${PUBLISHER}"
  WriteRegStr HKLM "${REGUNINST}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${REGUNINST}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKLM "${REGUNINST}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKLM "${REGUNINST}" "NoModify" 1
  WriteRegDWORD HKLM "${REGUNINST}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKLM "${REGUNINST}" "EstimatedSize" "$0"
SectionEnd

Section "开始菜单快捷方式" SEC_SHORTCUT
  SetShellVarContext all
  CreateDirectory "$SMPROGRAMS\pyviz"
  CreateShortCut "$SMPROGRAMS\pyviz\插件目录.lnk" "$INSTDIR"
  CreateShortCut "$SMPROGRAMS\pyviz\卸载 ${SHORTNAME} 插件.lnk" "$INSTDIR\Uninstall.exe"
  SetShellVarContext current
SectionEnd

Section "Uninstall"
  SetShellVarContext all
  Delete "$INSTDIR\bin\64bit\pyviz.dll"
  Delete "$INSTDIR\data\pyviz\poly.effect"
  Delete "$INSTDIR\data\pyviz\solid.effect"
  Delete "$INSTDIR\data\pyviz\locale\zh-CN.ini"
  Delete "$INSTDIR\data\pyviz\locale\en-US.ini"
  Delete "$INSTDIR\安装说明.txt"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR\data\pyviz\locale"
  RMDir "$INSTDIR\data\pyviz"
  RMDir "$INSTDIR\data"
  RMDir "$INSTDIR\bin\64bit"
  RMDir "$INSTDIR\bin"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\pyviz\插件目录.lnk"
  Delete "$SMPROGRAMS\pyviz\卸载 ${SHORTNAME} 插件.lnk"
  RMDir "$SMPROGRAMS\pyviz"
  DeleteRegKey HKLM "${REGUNINST}"
  SetShellVarContext current
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_CORE} "pyviz.dll 与 data/pyviz，OBS 的「媒体源(高级)」可视化输入源。"
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_SHORTCUT} "在开始菜单建一个 pyviz 文件夹，方便找目录和卸载。"
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Function un.onInit
  SetShellVarContext all
  MessageBox MB_YESNO|MB_ICONQUESTION "确定卸载 ${APPNAME}（OBS 插件）吗？" IDYES +2
  Abort
FunctionEnd
