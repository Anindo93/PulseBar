; PulseBar's setup. makensis setup/PulseBar.nsi (from the source folder, after `make`)
Unicode true
Target amd64-unicode
!include MUI2.nsh
!include LogicLib.nsh
!define VERSION 1.0.0
!define UNINST "Software\Microsoft\Windows\CurrentVersion\Uninstall\PulseBar"
!define TASK "PulseBar sensors"
Name "PulseBar"
OutFile "..\PulseBar-Setup.exe"
InstallDir "$PROGRAMFILES64\PulseBar"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
ManifestDPIAware true
BrandingText "PulseBar ${VERSION}"
VIProductVersion "${VERSION}.0"
VIAddVersionKey ProductName "PulseBar"
VIAddVersionKey FileDescription "PulseBar setup"
VIAddVersionKey FileVersion "${VERSION}"
VIAddVersionKey ProductVersion "${VERSION}"
VIAddVersionKey LegalCopyright "GPL 3.0. Based on BatteryHub by its contributors"

!define MUI_ICON "..\res\app.ico"
!define MUI_UNICON "..\res\app.ico"
!define MUI_ABORTWARNING
!define MUI_COMPONENTSPAGE_SMALLDESC
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Start PulseBar now"
!define MUI_FINISHPAGE_RUN_FUNCTION StartApp
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; Setup runs as administrator; the app must not. Explorer starts it as the signed-in user.
Function StartApp
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\PulseBar.exe"'
FunctionEnd

!macro StopRunning
  nsExec::Exec 'schtasks.exe /end /tn "${TASK}"'
  Pop $0
  ${If} ${FileExists} "$INSTDIR\PulseBar.exe"
    ExecWait '"$INSTDIR\PulseBar.exe" --quit'
  ${EndIf}
  Sleep 500
!macroend

Section "PulseBar" SecApp
  SectionIn RO
  SetRegView 64
  !insertmacro StopRunning
  SetOutPath "$INSTDIR"
  File "..\PulseBar.exe"
  File "..\third_party\headsetcontrol.exe"
  File "..\LICENSE"
  File "..\NOTICE.txt"
  File "..\THIRD_PARTY_NOTICES.txt"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\PulseBar.lnk" "$INSTDIR\PulseBar.exe"
  WriteRegStr HKLM "${UNINST}" "DisplayName" "PulseBar"
  WriteRegStr HKLM "${UNINST}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST}" "DisplayIcon" "$INSTDIR\PulseBar.exe"
  WriteRegStr HKLM "${UNINST}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKLM "${UNINST}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST}" "NoRepair" 1
SectionEnd

Section "Processor temperature" SecTemp
  SetRegView 64
  ReadRegStr $0 HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\PawnIO" "DisplayVersion"
  ${If} $0 == ""
    InitPluginsDir
    File "/oname=$PLUGINSDIR\PawnIO_setup.exe" "..\third_party\PawnIO_setup.exe"
    DetailPrint "Installing the PawnIO driver"
    ExecWait '"$PLUGINSDIR\PawnIO_setup.exe" -install -silent' $1
    DetailPrint "PawnIO setup finished ($1)"
  ${EndIf}
  ; At sign-in, for administrators, with full rights and no time limit.
  InitPluginsDir
  FileOpen $2 "$PLUGINSDIR\task.xml" w
  FileWriteUTF16LE /BOM $2 '<?xml version="1.0" encoding="UTF-16"?>$\r$\n<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">$\r$\n'
  FileWriteUTF16LE $2 '<RegistrationInfo><Description>Reads the processor temperature and SATA drive health for PulseBar.</Description></RegistrationInfo>$\r$\n'
  FileWriteUTF16LE $2 '<Triggers><LogonTrigger><Enabled>true</Enabled></LogonTrigger></Triggers>$\r$\n'
  FileWriteUTF16LE $2 '<Principals><Principal id="Author"><GroupId>S-1-5-32-544</GroupId><RunLevel>HighestAvailable</RunLevel></Principal></Principals>$\r$\n'
  FileWriteUTF16LE $2 '<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>7</Priority></Settings>$\r$\n'
  FileWriteUTF16LE $2 '<Actions Context="Author"><Exec><Command>"$INSTDIR\PulseBar.exe"</Command><Arguments>--sensors</Arguments></Exec></Actions>$\r$\n</Task>$\r$\n'
  FileClose $2
  nsExec::ExecToLog 'schtasks.exe /create /f /tn "${TASK}" /xml "$PLUGINSDIR\task.xml"'
  Pop $0
  ${If} $0 != 0
    DetailPrint "The sensor task could not be created ($0). Everything but the processor temperature works."
  ${Else}
    nsExec::Exec 'schtasks.exe /run /tn "${TASK}"'
    Pop $0
  ${EndIf}
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecApp} "The taskbar strip with system readings and device batteries. It runs without administrator rights."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecTemp} "For AMD Ryzen. Installs the signed PawnIO driver and a small background task with administrator rights. It also reads the health of SATA drives."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Function .onInit
  SetRegView 64
  ReadRegStr $0 HKLM "HARDWARE\DESCRIPTION\System\CentralProcessor\0" "VendorIdentifier"
  ${If} $0 != "AuthenticAMD"
    !insertmacro UnselectSection ${SecTemp}
  ${EndIf}
FunctionEnd

Section "Uninstall"
  SetRegView 64
  !insertmacro StopRunning
  nsExec::Exec 'schtasks.exe /delete /f /tn "${TASK}"'
  Pop $0
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "PulseBar"
  DeleteRegKey HKCU "Software\PulseBar"
  RMDir /r "$LOCALAPPDATA\PulseBar"
  Delete "$SMPROGRAMS\PulseBar.lnk"
  Delete "$INSTDIR\PulseBar.exe"
  Delete "$INSTDIR\headsetcontrol.exe"
  Delete "$INSTDIR\LICENSE"
  Delete "$INSTDIR\NOTICE.txt"
  Delete "$INSTDIR\THIRD_PARTY_NOTICES.txt"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  DeleteRegKey HKLM "${UNINST}"
  ; PawnIO stays: other monitoring programs may use it. It has its own entry in Windows' app list.
SectionEnd
