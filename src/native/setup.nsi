Unicode true
!include "x64.nsh"
!include "WinVer.nsh"
ManifestSupportedOS Win10
Name "Replay Capture"
OutFile "..\..\publish\native\ReplayCaptureSetup.exe"
InstallDir "$LOCALAPPDATA\Programs\ReplayCapture"
RequestExecutionLevel user
SetCompressor /SOLID lzma
Icon "replay.ico"
UninstallIcon "replay.ico"
AutoCloseWindow true
!include "MUI2.nsh"
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Russian"
!define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\ReplayCapture"
!macro checkRunning
 check_again:
 System::Call 'kernel32::OpenMutexW(i 0x100000, i 0, w "Local\ReplayCapture.Native") p.r0'
 StrCmp $0 0 ready
 System::Call 'kernel32::CloseHandle(p r0)'
 MessageBox MB_ICONEXCLAMATION|MB_RETRYCANCEL "Replay Capture уже работает.$\r$\n$\r$\nСохраните нужный повтор или остановите запись. Затем нажмите правой кнопкой на значок Replay Capture рядом с часами и выберите «Выход».$\r$\n$\r$\nПосле закрытия приложения нажмите «Повторить»." /SD IDCANCEL IDRETRY check_again
 SetErrorLevel 1
 Abort
 ready:
!macroend
Function .onInit
 ${IfNot} ${RunningX64}
 ${OrIfNot} ${AtLeastWin10}
   MessageBox MB_ICONSTOP|MB_OK "Для Replay Capture требуется Windows 10 или 11 x64." /SD IDOK
   Abort
 ${EndIf}
 !insertmacro checkRunning
FunctionEnd
Function un.onInit
 !insertmacro checkRunning
FunctionEnd
Section
 SetOutPath "$INSTDIR"
 File "..\..\publish\native\ReplayCapture.exe"
 WriteUninstaller "$INSTDIR\Uninstall.exe"
 CreateShortcut "$SMPROGRAMS\Replay Capture.lnk" "$INSTDIR\ReplayCapture.exe"
 CreateShortcut "$DESKTOP\Replay Capture.lnk" "$INSTDIR\ReplayCapture.exe"
 WriteRegStr HKCU "${KEY}" "DisplayName" "Replay Capture"
 WriteRegStr HKCU "${KEY}" "DisplayVersion" "1.4.0"
 WriteRegStr HKCU "${KEY}" "DisplayIcon" "$INSTDIR\ReplayCapture.exe"
 WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
 IfSilent +2
 Exec '"$INSTDIR\ReplayCapture.exe"'
SectionEnd
Section "Uninstall"
 Delete "$INSTDIR\ReplayCapture.exe"
 Delete "$INSTDIR\Uninstall.exe"
 RMDir "$INSTDIR"
 Delete "$SMPROGRAMS\Replay Capture.lnk"
 Delete "$DESKTOP\Replay Capture.lnk"
 DeleteRegKey HKCU "${KEY}"
 DeleteRegKey HKCU "Software\ReplayCapture"
 DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "ReplayCapture"
SectionEnd
