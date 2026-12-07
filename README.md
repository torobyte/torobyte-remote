<div align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/branding/torobyte-banner-dark.png" />
    <source media="(prefers-color-scheme: light)" srcset="docs/branding/torobyte-banner-light.png" />
    <img src="docs/branding/torobyte-banner-light.png" width="460" alt="Torobyte — Servicios Informáticos" />
  </picture>

  <h1>Torobyte Remote</h1>
  <p><strong>Escritorio remoto ligero, rápido y multiplataforma en español para macOS y Windows, personalizado por Torobyte Servicios Informáticos.</strong></p>

  <p>
    <a href="https://github.com/torobyte/torobyte-remote/releases">Descargar última versión</a> ·
    <a href="https://github.com/torobyte/torobyte-remote/actions">Compilaciones (Actions)</a> ·
    <a href="#instalación">Guía de instalación</a> ·
    <a href="#compilación-automática-en-github">Compilación</a> ·
    <a href="https://github.com/torobyte/torobyte-remote/issues">Soporte e incidencias</a>
  </p>

  <p>
    <img src="https://img.shields.io/badge/plataformas-macOS%20%7C%20Windows-0078D4?style=flat-square" alt="Plataformas: macOS | Windows" />
    <img src="https://img.shields.io/badge/idioma-Espa%C3%B1ol%20por%20defecto-00A4EF?style=flat-square" alt="Idioma: Español por defecto" />
    <a href="https://github.com/torobyte/torobyte-remote/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/torobyte/torobyte-remote/build.yml?style=flat-square&label=compilaci%C3%B3n" alt="Estado de compilación" /></a>
    <a href="https://github.com/torobyte/torobyte-remote/releases"><img src="https://img.shields.io/github/v/release/torobyte/torobyte-remote?style=flat-square&label=versi%C3%B3n" alt="Última versión" /></a>
    <a href="LICENSE"><img src="https://img.shields.io/badge/licencia-GPL--3.0-blue?style=flat-square" alt="Licencia GPL-3.0" /></a>
  </p>
</div>

---

## Descripción general

**Torobyte Remote** es la distribución personalizada en español de soporte y control remoto desarrollada sobre el motor de código abierto [CrossDesk](https://github.com/kunkundi/crossdesk) y [MiniRTC](https://github.com/kunkundi/minirtc). Permite brindar asistencia técnica remota y administrar equipos **Windows** y **macOS** con baja latencia, cifrado de extremo a extremo y sin configuraciones complejas.

### Características principales

- **Español por defecto:** la interfaz de escritorio, los permisos del sistema en macOS y el instalador de Windows vienen configurados en español desde el primer inicio.
- **Conexión por ID de 9 dígitos:** conecta de forma rápida y segura mediante ID y contraseña de acceso.
- **Conexión directa por IP en LAN/VPN:** conéctate directamente dentro de redes locales o VPN sin depender de servidores en la nube.
- **DeskHub (muro de equipos):** visualiza, agrupa y controla múltiples escritorios en simultáneo, con distribución de archivos por lotes.
- **Video y audio de alto rendimiento:** soporte para **H.265**, **H.264** y **AV1** (con aceleración por hardware en equipos compatibles), ajuste de resolución remota, calidad, tasa de cuadros y audio remoto.
- **Transferencia de archivos en doble panel:** explora carpetas locales y remotas lado a lado con arrastrar y soltar.
- **Seguridad y privacidad:** cifrado SRTP, pantalla de privacidad durante la sesión, restricción opcional a **dispositivos de confianza** y soporte completo para **servidor propio (self-hosted)**.
- **Acceso desatendido en Windows:** servicio del sistema para controlar equipos incluso desde la pantalla de inicio de sesión o bloqueo.

---

<a id="instalación"></a>

## Descargas e instalación

Descarga el paquete correspondiente a tu sistema operativo desde la sección de **[Releases](https://github.com/torobyte/torobyte-remote/releases)** (o desde los **Artifacts** de la última ejecución en **[GitHub Actions](https://github.com/torobyte/torobyte-remote/actions)**):

| Sistema operativo | Arquitectura | Paquete | Uso recomendado |
| --- | --- | --- | --- |
| **Windows 10 / 11** | 64 bits (`x64`) | `torobyte-remote-win-x64-*.exe` | Instalador completo (incluye servicio para pantalla de bloqueo) |
| **Windows 10 / 11** | 64 bits (`x64`) | `torobyte-remote-win-x64-portable-*.zip` | Versión portable sin instalación |
| **Windows 10** | 32 bits (`x86`) | `torobyte-remote-win-x86-*.exe` | Instalador completo 32 bits |
| **Windows 10** | 32 bits (`x86`) | `torobyte-remote-win-x86-portable-*.zip` | Versión portable 32 bits |
| **macOS 14.0+** | Apple Silicon (`arm64` — M1/M2/M3/M4) | `torobyte-remote-macos-arm64-*.pkg` | Instalador `.pkg` nativo para Mac con chip Apple |
| **macOS 14.0+** | Intel (`x64`) | `torobyte-remote-macos-x64-*.pkg` | Instalador `.pkg` para Mac con procesador Intel |
| **Windows 10 / 11 (Host)** | 64 / 32 bits | `torobyte-remote-host-win-x64-*.exe` | **Torobyte Remote Host** (solo recepción de soporte, inicio automático y logo Torobyte) |
| **macOS 14.0+ (Host)** | Apple Silicon / Intel | `torobyte-remote-host-macos-arm64-*.pkg` | **Torobyte Remote Host** (solo recepción de soporte, inicio automático y logo Torobyte) |

### Notas importantes en el primer inicio

- **macOS:** al abrir **Torobyte Remote** por primera vez, concede los permisos de **Grabación de pantalla** y **Accesibilidad** en *Ajustes del Sistema → Privacidad y seguridad* para permitir la captura y el control del teclado/ratón. Si el paquete aún no cuenta con firma Apple Developer ID, haz clic derecho sobre el `.pkg` → **Abrir** para autorizarlo en Gatekeeper.
- **Windows:** si Windows SmartScreen muestra un aviso de editor desconocido en paquetes sin firma Authenticode, selecciona **Más información → Ejecutar de todas formas**.

---

## Guía rápida de uso

1. **En el equipo a asistir:** abre **Torobyte Remote**, espera a que indique estado conectado y comparte el **ID de 9 dígitos** junto con la **contraseña** que aparecen en la pantalla principal.
2. **En el equipo del técnico:** ingresa el ID remoto, pulsa **Conectar** e introduce la contraseña.
3. **Red local (sin Internet):** cambia al modo **IP directa** desde el selector superior izquierdo e ingresa `IP:52888` y la contraseña local de 6 caracteres.

---

<a id="compilación-automática-en-github"></a>

## Compilación automática en GitHub

Este repositorio incluye el flujo de trabajo [`.github/workflows/build.yml`](.github/workflows/build.yml) configurado para compilar automáticamente **macOS (`arm64` y `x64`)** y **Windows (`x64` y `x86`, instalador y portable)**:

- **Al hacer `push` a `main`:** compila todas las variantes y deja los instaladores listos en los **Artifacts** del run en [Actions](https://github.com/torobyte/torobyte-remote/actions).
- **Ejecución manual:** desde **Actions → Compilar Torobyte Remote (macOS y Windows) → Run workflow**, donde puedes elegir compilar solo macOS, solo Windows o ambos.
- **Publicar una nueva versión en Releases:** crea y sube una etiqueta `v*`:
  ```bash
  git tag v1.7.8
  git push origin v1.7.8
  ```
  El flujo compilará las 6 variantes y creará automáticamente el Release con todos los archivos adjuntos.

### Compilación local desde el código fuente

Requiere [Xmake](https://xmake.io/) `>= 3.1.1` y clonar con submódulos:

```bash
git clone --recurse-submodules https://github.com/torobyte/torobyte-remote.git
cd torobyte-remote
```

- **macOS (Apple Silicon):**
  ```bash
  xmake f -c -m release --target_minver=14.0 --CROSSDESK_VERSION=1.7.8 --USE_CUDA=false -y
  xmake b -vy crossdesk
  ./apps/desktop/scripts/macos/pkg_arm64.sh 1.7.8
  ```
- **Windows (`x64`, desde Developer PowerShell de Visual Studio 2022 con Clang y NSIS):**
  ```powershell
  xmake f -c -p windows -a x64 -m release --CROSSDESK_VERSION=1.7.8 --CROSSDESK_PORTABLE=false --USE_CUDA=false -y
  xmake b -vy crossdesk
  .\apps\desktop\scripts\windows\pkg.ps1 -Arch x64 -Version v1.7.8
  ```

---

## Identidad y soporte Torobyte

<div align="center">
  <img src="docs/branding/torobot-mascot.jpg" width="760" alt="ToroBot — Mascota Oficial de Torobyte Servicios Informáticos" />
</div>

Si encuentras algún error o deseas proponer una mejora para **Torobyte Remote**, abre una incidencia en la pestaña **[Issues](https://github.com/torobyte/torobyte-remote/issues)**.

---

## Licencia y créditos

**Torobyte Remote** es una versión modificada y personalizada en español basada en **[CrossDesk](https://github.com/kunkundi/crossdesk)** y **[MiniRTC](https://github.com/kunkundi/minirtc)**.  
Se distribuye bajo los términos de la licencia **GNU General Public License v3.0 (`GPL-3.0-only`)**. Consulta el archivo [LICENSE](LICENSE) para más detalles.
