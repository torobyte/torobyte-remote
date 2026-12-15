; Torobyte Soporte Rápido — Ejecutable portátil sin UAC (optimizado para evitar falsos positivos)
Unicode true
RequestExecutionLevel user
CRCCheck on
SetCompressor zlib
AutoCloseWindow true
ShowInstDetails nevershow

!define /ifndef TARGET_ARCH x64
!define /ifndef APP_BUILD_DIR "..\..\..\..\build\windows\${TARGET_ARCH}\release"
!define /ifndef VERSION_NUMERIC "2.3.31.0"
!define PRODUCT_VERSION "${VERSION}"

Name "Torobyte Soporte Rápido ${PRODUCT_VERSION}"
Caption "Torobyte Soporte Rápido"
Icon "${__FILEDIR__}\..\..\resources\windows\crossdesk.ico"
OutFile "torobyte-soporte-rapido-win-${TARGET_ARCH}-${PRODUCT_VERSION}.exe"

VIProductVersion "${VERSION_NUMERIC}"
VIAddVersionKey /LANG=1034 "CompanyName" "Torobyte Servicios Informáticos"
VIAddVersionKey /LANG=1034 "FileDescription" "Torobyte Soporte Rápido (Asistencia Remota Portátil)"
VIAddVersionKey /LANG=1034 "FileVersion" "${PRODUCT_VERSION}"
VIAddVersionKey /LANG=1034 "LegalCopyright" "Copyright (C) Torobyte"
VIAddVersionKey /LANG=1034 "OriginalFilename" "torobyte-soporte-rapido-win-${TARGET_ARCH}-${PRODUCT_VERSION}.exe"
VIAddVersionKey /LANG=1034 "ProductName" "Torobyte Soporte Rápido"
VIAddVersionKey /LANG=1034 "ProductVersion" "${PRODUCT_VERSION}"

Page instfiles

Section "TorobyteQuickSupport"
    SetOutPath "$LOCALAPPDATA\Torobyte\QuickSupport"
    File /oname=TorobyteQuickSupport.exe "${APP_BUILD_DIR}\crossdesk.exe"
    File "${APP_BUILD_DIR}\crossdesk_privacy_cursor_helper.exe"
    File "${APP_BUILD_DIR}\crossdesk_privacy_window.dll"
    File "${APP_BUILD_DIR}\slint_cpp.dll"
    File "${APP_BUILD_DIR}\wgc_plugin.dll"
    File /nonfatal /x crossdesk_unlock.dll /x crossdesk_privacy_window.dll /x slint_cpp.dll /x wgc_plugin.dll "${APP_BUILD_DIR}\*.dll"
    Exec '"$LOCALAPPDATA\Torobyte\QuickSupport\TorobyteQuickSupport.exe" "--sr-parent-exe=$EXEPATH"'
SectionEnd
