; Set search path
Unicode true
!addincludedir "${__FILEDIR__}"
!addplugindir /x86-unicode "${__FILEDIR__}"
!define /ifndef TARGET_ARCH x64
!define /ifndef APP_BUILD_DIR "..\..\..\..\build\windows\${TARGET_ARCH}\release"

; Installer initial constants
!ifdef HOST_ONLY
!define PRODUCT_NAME "Torobyte Remoto Host"
!define APP_NAME "Torobyte Remoto Host"
!define UNINSTALL_REG_KEY "TorobyteRemoteHost"
!define OUTFILE_PREFIX "torobyte-remote-host"
!else
!define PRODUCT_NAME "Torobyte Remoto"
!define APP_NAME "Torobyte Remoto"
!define UNINSTALL_REG_KEY "TorobyteRemote"
!define OUTFILE_PREFIX "torobyte-remote"
!endif
!define PRODUCT_VERSION "${VERSION}"
!define PRODUCT_VERSION_NUMERIC "${VERSION_NUMERIC}"
!define PRODUCT_PUBLISHER "Torobyte"
!define PRODUCT_WEB_SITE "https://remoto.torobyte.com/"
!define UNLOCK_CLSID "{FBEC31A3-7425-4EB0-9A95-C0F61B79CF3A}"
!define UNLOCK_PROVIDER "Software\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\${UNLOCK_CLSID}"
!define UNLOCK_COM "Software\Classes\CLSID\${UNLOCK_CLSID}"
!define PRODUCT_SERVICE_NAME "TorobyteRemoteService"

; Installer icon path
!define MUI_ICON "${__FILEDIR__}\..\..\resources\windows\crossdesk.ico"

; Compression settings
SetCompressor /FINAL lzma

; Request admin privileges (needed to write HKLM)
RequestExecutionLevel admin

; ------ MUI Modern UI Definition ------
!include "MUI.nsh"
!include "nsDialogs.nsh"
!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES

; Add run-after-install option
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Ejecutar ${PRODUCT_NAME}"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchApp

!insertmacro MUI_PAGE_FINISH
UninstPage custom un.DataPage un.LeaveDataPage
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Spanish"
!insertmacro MUI_RESERVEFILE_INSTALLOPTIONS
; ------ End of MUI Definition ------

; Include LogicLib for process handling
!include "LogicLib.nsh"
!include "x64.nsh"
!include "FileFunc.nsh"
Var UpdateMode
Var PurgeCheckbox
Var PurgeLocalData
Var ExitLockActive
Var ExitLockInput
Var ExitLockPass

Function .onInit
    !if "${TARGET_ARCH}" == "x64"
        ${IfNot} ${RunningX64}
            MessageBox MB_ICONSTOP|MB_OK "Para Windows de 32 bits, usa el instalador x86 de Torobyte Remote." /SD IDOK
            SetErrorLevel 1
            Abort
        ${EndIf}
    !endif
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/CROSSDESK_UPDATE" $1
    StrCpy $UpdateMode 0
    ${IfNot} ${Errors}
        StrCpy $UpdateMode 1
    ${EndIf}
FunctionEnd

Name "${PRODUCT_NAME} ${PRODUCT_VERSION}"
OutFile "${OUTFILE_PREFIX}-win-${TARGET_ARCH}-${PRODUCT_VERSION}.exe"
VIProductVersion "${PRODUCT_VERSION_NUMERIC}"
VIAddVersionKey /LANG=${LANG_SPANISH} "CompanyName" "Torobyte"
VIAddVersionKey /LANG=${LANG_SPANISH} "FileDescription" "Instalador de ${PRODUCT_NAME}"
VIAddVersionKey /LANG=${LANG_SPANISH} "FileVersion" "${PRODUCT_VERSION}"
VIAddVersionKey /LANG=${LANG_SPANISH} "LegalCopyright" "Copyright (C) Torobyte / CrossDesk contributors (GPL-3.0)"
VIAddVersionKey /LANG=${LANG_SPANISH} "OriginalFilename" "${OUTFILE_PREFIX}-win-${TARGET_ARCH}-${PRODUCT_VERSION}.exe"
VIAddVersionKey /LANG=${LANG_SPANISH} "ProductName" "${PRODUCT_NAME}"
VIAddVersionKey /LANG=${LANG_SPANISH} "ProductVersion" "${PRODUCT_VERSION}"
!if "${TARGET_ARCH}" == "x64"
    InstallDir "$PROGRAMFILES64\${PRODUCT_NAME}"
!else
    InstallDir "$PROGRAMFILES\${PRODUCT_NAME}"
!endif
InstallDirRegKey HKCU "Software\${PRODUCT_NAME}" "InstallDir"
ShowInstDetails show

Section "MainSection"
    ; The updater has already coordinated shutdown. Never kill unrelated
    ; instances by name during an unattended upgrade.
    ${If} $UpdateMode = 1
        Goto installApp
    ${EndIf}
    ; Check if TorobyteRemote or legacy CrossDesk is running
    nsProcess::_KillProcess "CrossDesk.exe"
    Pop $R0
    StrCpy $1 "TorobyteRemote.exe"
    
    nsProcess::_FindProcess "$1"
    Pop $R0
    ${If} $R0 = 0  ;
        MessageBox MB_ICONQUESTION|MB_YESNO "Torobyte Remoto se está ejecutando. ¿Deseas cerrarlo y continuar con la instalación?" IDYES closeApp IDNO cancelInstall
    ${Else}
        Goto installApp
    ${EndIf}

closeApp:
    nsProcess::_KillProcess "$1"
    Pop $R0
    Sleep 500
    Goto installApp

cancelInstall:
    SetDetailsPrint both
    MessageBox MB_ICONEXCLAMATION|MB_OK "La instalación fue cancelada."
    Abort

installApp:
    Call StopInstalledService

    SetOutPath "$INSTDIR"
    ; The signed release determines file versions, not filesystem timestamps.
    SetOverwrite on

    ; Clean up legacy CrossDesk.exe & legacy CrossDeskService on upgrade
    Delete "$INSTDIR\CrossDesk.exe"
    nsExec::ExecToLog '"$SYSDIR\sc.exe" stop CrossDeskService'
    Pop $0
    nsExec::ExecToLog '"$SYSDIR\sc.exe" delete CrossDeskService'
    Pop $0

    ; Main application executable path
    File /oname=TorobyteRemote.exe "${APP_BUILD_DIR}\crossdesk.exe"
    !ifdef HOST_ONLY
        FileOpen $0 "$INSTDIR\torobyte_host_only.flag" w
        FileWrite $0 "1"
        FileClose $0
    !else
        Delete "$INSTDIR\torobyte_host_only.flag"
    !endif
    File "${APP_BUILD_DIR}\crossdesk_updater.exe"
    ; Bundle service-side binaries required by the Windows service flow
    File "${APP_BUILD_DIR}\crossdesk_service.exe"
    File "${APP_BUILD_DIR}\crossdesk_session_helper.exe"
    File "${APP_BUILD_DIR}\crossdesk_privacy_cursor_helper.exe"
    File "${APP_BUILD_DIR}\crossdesk_privacy_window.dll"
    ; Require the Slint runtime so an incomplete build cannot be packaged.
    File "${APP_BUILD_DIR}\slint_cpp.dll"
    ; Bundle the remaining runtime DLLs from the release output directory
    File /x crossdesk_unlock.dll /x crossdesk_privacy_window.dll /x slint_cpp.dll "${APP_BUILD_DIR}\*.dll"
    ; Amyuni usbmmidd_v2 virtual display driver for headless hosts. xmake
    ; copies apps\desktop\resources\windows\usbmmidd_v2 into the release
    ; output directory after building crossdesk; its License.txt ships with it.
    File /r "${APP_BUILD_DIR}\usbmmidd_v2"


    ; LogonUI loads this DLL as SYSTEM. Always use the native, protected
    ; system directory even when the user chooses a custom application folder.
    !if "${TARGET_ARCH}" == "x64"
        SetRegView 64
        ${DisableX64FSRedirection}
    !else
        ${IfNot} ${RunningX64}
    !endif
        SetOutPath "$SYSDIR"
        File "${APP_BUILD_DIR}\crossdesk_unlock.dll"
        WriteRegStr HKLM "${UNLOCK_COM}\InprocServer32" "" "$SYSDIR\crossdesk_unlock.dll"
        WriteRegStr HKLM "${UNLOCK_COM}\InprocServer32" "ThreadingModel" "Apartment"
        WriteRegStr HKLM "${UNLOCK_PROVIDER}" "" "TorobyteRemoto"
        SetOutPath "$INSTDIR"
    !if "${TARGET_ARCH}" == "x64"
        ${EnableX64FSRedirection}
        SetRegView 32
    !else
        ${EndIf}
    !endif

    Call RegisterInstalledService
    Call InstallRemotePrinter

    ; Import the previous user's startup preference after installing service
    ; binaries. The migration CLI also runs during a silent updater install.
    ClearErrors
    ExecWait '"$INSTDIR\TorobyteRemote.exe" --autostart-migrate' $0
    ${If} ${Errors}
    ${OrIf} $0 != 0
        DetailPrint "Torobyte Remote reintentará migrar el inicio automático la próxima vez que se abra."
        IfSilent +2
        MessageBox MB_ICONEXCLAMATION|MB_OK "Torobyte Remote reintentará migrar el inicio automático la próxima vez que se abra."
    ${EndIf}

    ; Write uninstall information
    WriteUninstaller "$INSTDIR\uninstall.exe"

    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "DisplayName" "${PRODUCT_NAME}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "UninstallString" "$INSTDIR\uninstall.exe"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "URLInfoAbout" "${PRODUCT_WEB_SITE}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "DisplayIcon" "$INSTDIR\TorobyteRemote.exe"
    WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "NoModify" 1
    WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "NoRepair" 1
    WriteRegStr HKCU "Software\${PRODUCT_NAME}" "InstallDir" "$INSTDIR"
SectionEnd

Section -AdditionalIcons
    ; Remove legacy and duplicate shortcuts in BOTH Current User and Public/All Users contexts
    SetShellVarContext current
    Delete "$DESKTOP\CrossDesk.lnk"
    Delete "$DESKTOP\Torobyte Remote.lnk"
    Delete "$DESKTOP\Torobyte Remote Host.lnk"
    Delete "$DESKTOP\Torobyte Remoto.lnk"
    Delete "$DESKTOP\Torobyte Remoto Host.lnk"
    Delete "$SMPROGRAMS\CrossDesk.lnk"
    Delete "$SMPROGRAMS\Torobyte Remote.lnk"
    Delete "$SMPROGRAMS\Torobyte Remote Host.lnk"
    Delete "$SMPROGRAMS\Torobyte Remoto.lnk"
    Delete "$SMPROGRAMS\Torobyte Remoto Host.lnk"

    SetShellVarContext all
    Delete "$DESKTOP\CrossDesk.lnk"
    Delete "$DESKTOP\Torobyte Remote.lnk"
    Delete "$DESKTOP\Torobyte Remote Host.lnk"
    Delete "$DESKTOP\Torobyte Remoto.lnk"
    Delete "$DESKTOP\Torobyte Remoto Host.lnk"
    Delete "$SMPROGRAMS\CrossDesk.lnk"
    Delete "$SMPROGRAMS\Torobyte Remote.lnk"
    Delete "$SMPROGRAMS\Torobyte Remote Host.lnk"
    Delete "$SMPROGRAMS\Torobyte Remoto.lnk"
    Delete "$SMPROGRAMS\Torobyte Remoto Host.lnk"

    ; Create a single clean shortcut in All Users (Public Desktop & Start Menu)
    CreateShortCut "$DESKTOP\${PRODUCT_NAME}.lnk" "$INSTDIR\TorobyteRemote.exe" "" "$INSTDIR\TorobyteRemote.exe"
    CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}.lnk" "$INSTDIR\TorobyteRemote.exe" "" "$INSTDIR\TorobyteRemote.exe"
    SetShellVarContext current

    ; If the user ran the installer silently without the built-in updater,
    ; reopen Torobyte Remoto automatically once installation completes.
    ${If} $UpdateMode = 0
        IfSilent 0 +2
        Exec "$INSTDIR\TorobyteRemote.exe"
    ${EndIf}
SectionEnd

Section "Uninstall"
    ; Check if TorobyteRemote is running
    StrCpy $1 "TorobyteRemote.exe"
    
    nsProcess::_FindProcess "$1"
    Pop $R0
    ${If} $R0 = 0
        MessageBox MB_ICONQUESTION|MB_YESNO "Torobyte Remoto se está ejecutando. ¿Deseas cerrarlo y desinstalar?" IDYES closeApp IDNO cancelUninstall
    ${Else}
        Goto uninstallApp
    ${EndIf}

closeApp:
    nsProcess::_KillProcess "$1"
    Pop $R0
    Sleep 500
    Goto uninstallApp

cancelUninstall:
    SetDetailsPrint both
    MessageBox MB_ICONEXCLAMATION|MB_OK "La desinstalación fue cancelada."
    Abort

uninstallApp:
    ClearErrors
    ExecWait '"$INSTDIR\TorobyteRemote.exe" --autostart-uninstall' $0
    ${If} ${Errors}
    ${OrIf} $0 != 0
        MessageBox MB_ICONEXCLAMATION|MB_OK "No se pudo eliminar el inicio automático de Torobyte Remote. Elimina cualquier tarea restante en el Programador de tareas."
    ${EndIf}

    ; LogonUI loads this DLL as SYSTEM. Always use the native, protected
    ; system directory even when the user chooses a custom application folder.
    !if "${TARGET_ARCH}" == "x64"
        SetRegView 64
        ${DisableX64FSRedirection}
    !else
        ${IfNot} ${RunningX64}
    !endif
        DeleteRegKey HKLM "${UNLOCK_PROVIDER}"
        DeleteRegKey HKLM "${UNLOCK_COM}"
        Delete /REBOOTOK "$SYSDIR\crossdesk_unlock.dll"
    !if "${TARGET_ARCH}" == "x64"
        ${EnableX64FSRedirection}
        SetRegView 32
    !else
        ${EndIf}
    !endif

    Call un.UnregisterInstalledService
    Call un.RemoveRemotePrinter
    ${If} $PurgeLocalData == ${BST_CHECKED}
        ClearErrors
        ExecWait '"$INSTDIR\TorobyteRemote.exe" --purge-local-data' $0
        ${If} ${Errors}
        ${OrIf} $0 != 0
            MessageBox MB_ICONSTOP|MB_OK "No se pudieron eliminar todos los datos de Torobyte Remote. Cierra cualquier programa que esté usando esos archivos y vuelve a ejecutar la desinstalación." /SD IDOK
            SetErrorLevel 1
            Quit
        ${EndIf}
    ${EndIf}
    Call un.RemoveUsbmmiddDriver

    ; Delete main executable and uninstaller
    Delete "$INSTDIR\TorobyteRemote.exe"
    Delete "$INSTDIR\CrossDesk.exe"
    Delete "$INSTDIR\crossdesk_updater.exe"
    Delete "$INSTDIR\crossdesk_service.exe"
    Delete "$INSTDIR\crossdesk_session_helper.exe"
    Delete "$INSTDIR\crossdesk_privacy_cursor_helper.exe"
    Delete "$INSTDIR\crossdesk_privacy_window.dll"
    Delete "$INSTDIR\uninstall.exe"

    ; Leave the install directory before removing it
    SetOutPath "$TEMP"

    ; Recursively delete installation directory
    RMDir /r "$INSTDIR"

    ; Delete desktop and start menu shortcuts in both contexts
    SetShellVarContext current
    Delete "$DESKTOP\${PRODUCT_NAME}.lnk"
    Delete "$DESKTOP\Torobyte Remote.lnk"
    Delete "$SMPROGRAMS\${PRODUCT_NAME}.lnk"
    Delete "$SMPROGRAMS\Torobyte Remote.lnk"
    SetShellVarContext all
    Delete "$DESKTOP\${PRODUCT_NAME}.lnk"
    Delete "$DESKTOP\Torobyte Remote.lnk"
    Delete "$SMPROGRAMS\${PRODUCT_NAME}.lnk"
    Delete "$SMPROGRAMS\Torobyte Remote.lnk"
    SetShellVarContext current

    ; Delete registry uninstall entry
    DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}"

    ; Delete remembered install dir
    DeleteRegKey HKCU "Software\${PRODUCT_NAME}"
SectionEnd

; ------ Functions ------
Function un.DataPage
    !insertmacro MUI_HEADER_TEXT "Desinstalar Torobyte Remote" "Los datos locales se conservan por defecto para futuras reinstalaciones."
    nsDialogs::Create 1018
    Pop $0
    ${If} $0 == error
        Abort
    ${EndIf}
    StrCpy $ExitLockActive "0"
    IfFileExists "$INSTDIR\TorobyteRemote.exe" 0 +5
        nsExec::Exec '"$INSTDIR\TorobyteRemote.exe" --is-exit-lock-enabled'
        Pop $1
        ${If} $1 == 0
            StrCpy $ExitLockActive "1"
        ${EndIf}
    ${NSD_CreateCheckbox} 0 4u 100% 14u "Eliminar también los datos locales de Torobyte Remote"
    Pop $PurgeCheckbox
    ${NSD_CreateLabel} 12u 23u 94% 38u "Elimina el ID del equipo, contraseñas guardadas, dispositivos de confianza, ajustes, historial de conexiones y registros. Esta acción no se puede deshacer."
    Pop $0
    ${If} $ExitLockActive == "1"
        ${NSD_CreateLabel} 0 68u 100% 14u "Protección contra cierre activa — ingresa la clave para desinstalar:"
        Pop $0
        ${NSD_CreatePassword} 0 84u 100% 14u ""
        Pop $ExitLockInput
    ${EndIf}
    nsDialogs::Show
FunctionEnd

Function un.LeaveDataPage
    ${If} $ExitLockActive == "1"
        ${NSD_GetText} $ExitLockInput $ExitLockPass
        ${If} $ExitLockPass == ""
            MessageBox MB_ICONSTOP|MB_OK "Debes ingresar la contraseña de protección contra cierre para desinstalar Torobyte Remoto."
            Abort
        ${EndIf}
        nsExec::Exec '"$INSTDIR\TorobyteRemote.exe" --verify-exit-lock "$ExitLockPass"'
        Pop $1
        ${If} $1 != 0
            MessageBox MB_ICONSTOP|MB_OK "Contraseña de protección incorrecta. No se puede desinstalar Torobyte Remoto."
            Abort
        ${EndIf}
    ${EndIf}
    ${NSD_GetState} $PurgeCheckbox $PurgeLocalData
FunctionEnd

Function LaunchApp
    ${If} $UpdateMode = 1
        Return
    ${EndIf}
    Exec "$INSTDIR\TorobyteRemote.exe"
FunctionEnd

Function .onInstFailed
    SetErrorLevel 1
FunctionEnd

Function InstallRemotePrinter
    DetailPrint "Instalando impresora virtual Torobyte Remote Printer..."
    ExecWait '"$INSTDIR\TorobyteRemote.exe" --install-remote-printer' $0
FunctionEnd

Function un.RemoveRemotePrinter
    DetailPrint "Eliminando impresora virtual Torobyte Remote Printer..."
    ExecWait '"$INSTDIR\TorobyteRemote.exe" --uninstall-remote-printer' $0
FunctionEnd

Function StopInstalledService
    IfFileExists "$INSTDIR\TorobyteRemote.exe" 0 stop_with_sc
    IfFileExists "$INSTDIR\crossdesk_service.exe" 0 stop_with_sc

    DetailPrint "Deteniendo el servicio actual de Torobyte Remoto"
    ExecWait '"$INSTDIR\TorobyteRemote.exe" --service-stop' $0
    ${If} $0 = 0
        Return
    ${EndIf}

stop_with_sc:
    DetailPrint "Deteniendo el servicio de Torobyte Remoto mediante el Administrador de servicios"
    ExecWait '"$SYSDIR\sc.exe" stop CrossDeskService' $0
    ExecWait '"$SYSDIR\sc.exe" stop ${PRODUCT_SERVICE_NAME}' $0
    ${If} $0 != 0
    ${AndIf} $0 != 1060
    ${AndIf} $0 != 1062
        MessageBox MB_ICONSTOP|MB_OK "No se pudo detener el servicio actual de Torobyte Remoto. Se cancelará la instalación."
        Abort
    ${EndIf}
    Sleep 1500
FunctionEnd

Function RegisterInstalledService
    IfFileExists "$INSTDIR\TorobyteRemote.exe" 0 missing_service_binary
    IfFileExists "$INSTDIR\crossdesk_service.exe" 0 missing_service_binary
    IfFileExists "$INSTDIR\crossdesk_session_helper.exe" 0 missing_service_binary

    DetailPrint "Registrando el servicio de Torobyte Remoto"
    ExecWait '"$INSTDIR\TorobyteRemote.exe" --service-install' $0
    ${If} $0 != 0
        MessageBox MB_ICONSTOP|MB_OK "No se pudo registrar el servicio de Torobyte Remoto. Se cancelará la instalación."
        Abort
    ${EndIf}

    ; Enable unattended SYSTEM lock-screen / pre-login host by default so technicians
    ; can always view and type passwords on the Windows Login / Lock screen.
    !if "${TARGET_ARCH}" == "x64"
        SetRegView 64
    !endif
    WriteRegDWORD HKLM "SOFTWARE\CrossDesk\Unattended" "Enabled" 1
    WriteRegDWORD HKLM "SOFTWARE\CrossDesk\Unattended" "SharedIdentityVersion" 1
    !if "${TARGET_ARCH}" == "x64"
        SetRegView 32
    !endif

    ; Ensure the Windows lock-screen/SAS service starts automatically and immediately,
    ; recovers on failure, and registers user-session autostart on login.
    nsExec::ExecToLog '"$SYSDIR\sc.exe" config ${PRODUCT_SERVICE_NAME} start= auto'
    Pop $0
    nsExec::ExecToLog '"$SYSDIR\sc.exe" failure ${PRODUCT_SERVICE_NAME} reset= 86400 actions= restart/3000/restart/5000/restart/10000'
    Pop $0
    ExecWait '"$INSTDIR\TorobyteRemote.exe" --service-start' $0
    ${If} $0 != 0
        nsExec::ExecToLog '"$SYSDIR\sc.exe" start ${PRODUCT_SERVICE_NAME}'
        Pop $0
    ${EndIf}
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Run" "TorobyteRemote" '"$INSTDIR\TorobyteRemote.exe" --autostart'
    DetailPrint "Servicio de Torobyte Remoto registrado e iniciado"

    Return

missing_service_binary:
    MessageBox MB_ICONSTOP|MB_OK "Faltan archivos del servicio de Torobyte Remoto en el instalador. Se cancelará la instalación."
    Abort
FunctionEnd

Function un.UnregisterInstalledService
    ; Also disarm unattended startup when removal must fall back to sc.exe.
    DeleteRegValue HKLM "Software\Microsoft\Windows\CurrentVersion\Run" "TorobyteRemote"
    ${If} ${RunningX64}
        SetRegView 64
    ${EndIf}
    DeleteRegKey HKLM "Software\CrossDesk\Unattended"
    SetRegView 32
    IfFileExists "$INSTDIR\TorobyteRemote.exe" 0 unregister_with_sc

    DetailPrint "Deteniendo el servicio de Torobyte Remoto"
    ExecWait '"$INSTDIR\TorobyteRemote.exe" --service-stop' $0
    ${If} $0 = 0
        DetailPrint "Eliminando el servicio de Torobyte Remoto"
        ExecWait '"$INSTDIR\TorobyteRemote.exe" --service-uninstall' $0
        ${If} $0 = 0
            Return
        ${EndIf}
    ${EndIf}

unregister_with_sc:
    DetailPrint "Eliminando el servicio de Torobyte Remote mediante el Administrador de servicios"
    ExecWait '"$SYSDIR\sc.exe" stop ${PRODUCT_SERVICE_NAME}' $0
    ${If} $0 != 0
    ${AndIf} $0 != 1060
    ${AndIf} $0 != 1062
        MessageBox MB_ICONSTOP|MB_OK "No se pudo detener el servicio de Torobyte Remote. Se cancelará la desinstalación."
        Abort
    ${EndIf}
    Sleep 1500

    ExecWait '"$SYSDIR\sc.exe" delete ${PRODUCT_SERVICE_NAME}' $0
    ${If} $0 != 0
    ${AndIf} $0 != 1060
        MessageBox MB_ICONSTOP|MB_OK "No se pudo eliminar el servicio de Torobyte Remote. Se cancelará la desinstalación."
        Abort
    ${EndIf}
FunctionEnd

; The session helper (or an elevated CrossDesk) installs the bundled usbmmidd
; driver on first headless use and records HKLM\SOFTWARE\CrossDesk\
; UsbmmiddDriverInstalled in the 64-bit registry view. Only a driver CrossDesk
; installed is removed here; one set up by the user for other software stays.
; The native driver installer resolves usbmmIdd.dll relative to the working
; directory, so run it from the driver folder. Failures are logged, not fatal:
; the driver can still be removed from Device Manager.
Function un.RemoveUsbmmiddDriver
    ${If} ${RunningX64}
        StrCpy $3 "$INSTDIR\usbmmidd_v2\deviceinstaller64.exe"
        SetRegView 64
    ${Else}
        StrCpy $3 "$INSTDIR\usbmmidd_v2\deviceinstaller.exe"
    ${EndIf}
    ClearErrors
    ReadRegDWORD $0 HKLM "Software\CrossDesk" "UsbmmiddDriverInstalled"
    ${If} ${Errors}
        Goto done
    ${EndIf}

    ; 1 = installed by CrossDesk, 2 = removal attempted or pending.
    ; A device with the same hardware ID may have been installed since the
    ; last uninstall. A pending marker permits only a read-only query.
    ${If} $0 == 1
        ; Record the attempt first so interruption cannot authorize another removal.
        ClearErrors
        WriteRegDWORD HKLM "Software\CrossDesk" "UsbmmiddDriverInstalled" 2
        ${If} ${Errors}
            DetailPrint "Could not record pending usbmmidd removal; leaving the driver untouched"
            Goto done
        ${EndIf}
    ${ElseIf} $0 != 2
        Goto done
    ${EndIf}

    IfFileExists "$3" 0 done
    SetOutPath "$INSTDIR\usbmmidd_v2"
    ${If} $0 == 2
        Goto confirm_absence
    ${EndIf}

    DetailPrint "Removing the usbmmidd virtual display driver installed by CrossDesk"
    ; Unplug every virtual monitor first (the driver allows up to four).
    StrCpy $1 0
unplug_loop:
    nsExec::ExecToLog '"$3" enableidd 0'
    Pop $2
    IntOp $1 $1 + 1
    ${If} $2 = 0
    ${AndIf} $1 < 4
        Goto unplug_loop
    ${EndIf}
    nsExec::ExecToLog '"$3" stop usbmmidd'
    Pop $2
    nsExec::ExecToLog '"$3" remove usbmmidd'
    Pop $2
    ${If} $2 = 1
        DetailPrint "usbmmidd driver removal requires a restart; keeping its installation marker"
        Goto leave_driver_dir
    ${ElseIf} $2 != 0
        DetailPrint "usbmmidd driver removal returned $2; keeping its installation marker. Remove 'USB Mobile Monitor Virtual Display' from Device Manager if it remains"
        Goto leave_driver_dir
    ${EndIf}

confirm_absence:
    ; DevCon may return zero even when a per-device removal failed. Check all
    ; devices (including non-present ones) and require the bundled tool's exact
    ; absence message; errors, unknown or truncated output must keep ownership.
    nsExec::ExecToStack '"$3" findall usbmmidd'
    Pop $2
    Pop $4
    ${If} $2 != 0
    ${OrIf} $4 S!= "No matching devices found.$\r$\n"
        DetailPrint "Could not confirm usbmmidd removal (query returned $2); keeping its installation marker"
        DetailPrint "$4"
        Goto leave_driver_dir
    ${EndIf}

    DeleteRegValue HKLM "Software\CrossDesk" "UsbmmiddDriverInstalled"
    DeleteRegKey /ifempty HKLM "Software\CrossDesk"

leave_driver_dir:
    SetOutPath "$TEMP"
done:
    SetRegView 32
FunctionEnd
