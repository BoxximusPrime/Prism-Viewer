; Prism installer: installer.bat builds it from the staged viewer (stage.bat), with
;   makensis /DVERSION=<major.minor.patch> /DBUILD=<version-commit> /DSOURCE=<staged folder> /DOUTFILE=<setup.exe> prism.nsi
; Installs for the current user only (no administrator prompt) to %LOCALAPPDATA%\Programs\Prism. Settings, caches and
; logs live apart, in %LOCALAPPDATA%\Prism (src/runtime_paths.cpp), and survive an upgrade or uninstall.
; SLURLs: secondlife:// and x-grid-location-info:// run `prism.exe -url "%1"`, as the official viewer's installer
; registers them (src/slurl_handoff.h). Written under HKCU, they take precedence over another viewer's machine-wide ones.

Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma
RequestExecutionLevel user

!ifndef VERSION | BUILD | SOURCE | OUTFILE
  !error "Run installer.bat, which defines VERSION, BUILD, SOURCE and OUTFILE"
!endif

!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Prism"

Name "Prism"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\Prism"
InstallDirRegKey HKCU "Software\Prism" "InstallDir"
BrandingText "Prism ${BUILD}"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Prism"
VIAddVersionKey "FileDescription" "Prism installer"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${BUILD}"
VIAddVersionKey "LegalCopyright" ""

!include MUI2.nsh
!include FileFunc.nsh

!define MUI_ICON "..\ui\prism.ico"
!define MUI_UNICON "..\ui\prism.ico"
!define MUI_ABORTWARNING
!define MUI_COMPONENTSPAGE_NODESC
!define MUI_FINISHPAGE_RUN "$INSTDIR\prism.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Start Prism"

!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; A running viewer holds prism.exe and its libraries open.
!macro WAIT_FOR_PRISM_TO_CLOSE
  wait_prism:
  FindWindow $0 "PrismWindow"
  StrCmp $0 0 done_prism
  MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "Prism is running. Close it, then choose Retry." /SD IDCANCEL IDRETRY wait_prism
  Abort
  done_prism:
!macroend

!macro REGISTER_URL scheme
  WriteRegStr HKCU "Software\Classes\${scheme}" "" "URL:Second Life"
  WriteRegStr HKCU "Software\Classes\${scheme}" "URL Protocol" ""
  WriteRegStr HKCU "Software\Classes\${scheme}\DefaultIcon" "" '"$INSTDIR\prism.exe",0'
  ; The URL is the last argument: the viewer ignores anything after it.
  WriteRegStr HKCU "Software\Classes\${scheme}\shell\open\command" "" '"$INSTDIR\prism.exe" -url "%1"'
!macroend

; Only when the link still opens this Prism: another viewer may have taken it since.
!macro UNREGISTER_URL scheme
  ReadRegStr $0 HKCU "Software\Classes\${scheme}\shell\open\command" ""
  StrCmp $0 '"$INSTDIR\prism.exe" -url "%1"' 0 +2
  DeleteRegKey HKCU "Software\Classes\${scheme}"
!macroend

Section "Prism" SecViewer
  SectionIn RO
  !insertmacro WAIT_FOR_PRISM_TO_CLOSE
  SetOutPath "$INSTDIR"
  ; A file the new build no longer has would otherwise stay (a removed shader, a stale page).
  RMDir /r "$INSTDIR\shaders"
  RMDir /r "$INSTDIR\ui"
  RMDir /r "$INSTDIR\data"
  RMDir /r "$INSTDIR\licenses"
  File /r "${SOURCE}\*.*"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  CreateShortcut "$SMPROGRAMS\Prism.lnk" "$INSTDIR\prism.exe"
  WriteRegStr HKCU "Software\Prism" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "Prism"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${BUILD}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "Publisher" "Prism"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" '"$INSTDIR\prism.exe",0'
  WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "EstimatedSize" $0
SectionEnd

Section "Open Second Life links in Prism" SecLinks
  !insertmacro REGISTER_URL "secondlife"
  !insertmacro REGISTER_URL "x-grid-location-info"
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

Section "Desktop shortcut" SecDesktop
  CreateShortcut "$DESKTOP\Prism.lnk" "$INSTDIR\prism.exe"
SectionEnd

Section "Uninstall"
  !insertmacro WAIT_FOR_PRISM_TO_CLOSE
  !insertmacro UNREGISTER_URL "secondlife"
  !insertmacro UNREGISTER_URL "x-grid-location-info"
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
  Delete "$SMPROGRAMS\Prism.lnk"
  Delete "$DESKTOP\Prism.lnk"
  ; Only what the installer put there, in case the folder was shared with something else.
  RMDir /r "$INSTDIR\shaders"
  RMDir /r "$INSTDIR\ui"
  RMDir /r "$INSTDIR\data"
  RMDir /r "$INSTDIR\licenses"
  Delete "$INSTDIR\*.exe"
  Delete "$INSTDIR\*.dll"
  RMDir "$INSTDIR"
  DeleteRegKey HKCU "${UNINSTALL_KEY}"
  DeleteRegKey HKCU "Software\Prism"
  MessageBox MB_YESNO|MB_DEFBUTTON2 "Also delete Prism's settings, cache and logs?" /SD IDNO IDNO keep_data
  RMDir /r "$LOCALAPPDATA\Prism"
  keep_data:
SectionEnd
