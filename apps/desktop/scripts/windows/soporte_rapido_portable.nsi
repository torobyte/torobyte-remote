; Torobyte Soporte Rápido — Ejecutable portátil 100% sin instalación ni UAC
Unicode true
RequestExecutionLevel user
SilentInstall silent
CRCCheck off
SetCompressor /SOLID lzma

!define /ifndef TARGET_ARCH x64
!define /ifndef APP_BUILD_DIR "..\..\..\..\build\windows\${TARGET_ARCH}\release"
!define PRODUCT_VERSION "${VERSION}"

Name "Torobyte Soporte Rápido ${PRODUCT_VERSION}"
Icon "${__FILEDIR__}\..\..\resources\windows\crossdesk.ico"
OutFile "torobyte-soporte-rapido-win-${TARGET_ARCH}-${PRODUCT_VERSION}.exe"

Section "RunPortable"
    InitPluginsDir
    SetOutPath "$PLUGINSDIR"
    File /oname=TorobyteRemote.exe "${APP_BUILD_DIR}\crossdesk.exe"
    File "${APP_BUILD_DIR}\crossdesk_privacy_cursor_helper.exe"
    File "${APP_BUILD_DIR}\crossdesk_privacy_window.dll"
    File "${APP_BUILD_DIR}\slint_cpp.dll"
    File "${APP_BUILD_DIR}\wgc_plugin.dll"
    File /nonfatal /x crossdesk_unlock.dll /x crossdesk_privacy_window.dll /x slint_cpp.dll /x wgc_plugin.dll "${APP_BUILD_DIR}\*.dll"
    ExecWait '"$PLUGINSDIR\TorobyteRemote.exe" "--sr-parent-exe=$EXEPATH"'
SectionEnd
