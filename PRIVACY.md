# Política de Privacidad de Torobyte Remote

Última actualización: 7 de diciembre de 2026

[Español](#español) | [English](#english)

## Español

Última actualización: 7 de diciembre de 2026

Torobyte Remote respeta tu privacidad y la seguridad de tus datos. Esta política explica cómo se procesa la información al utilizar los clientes de escritorio y móviles de Torobyte Remote con el servidor `remoto.torobyte.com`, así como tus controles locales de autorización y privacidad.

### 1. Alcance

Esta política aplica a las aplicaciones de escritorio (Windows y macOS), cliente web y aplicación móvil Android de Torobyte Remote (basadas en software libre CrossDesk bajo licencia GPL-3.0).

### 2. Información procesada y finalidad

**Conexión y autenticación de dispositivos.** Para registrar equipos, verificar credenciales, consultar el estado en línea y establecer sesiones remotas, el cliente y el servidor procesan el ID del dispositivo, credenciales de acceso y registros básicos de conexión.

**Información de red necesaria.** El establecimiento de conexiones P2P y retransmisión (relay/TURN) requiere direcciones IP y puertos de red para comunicación y diagnóstico técnico. No se recopilan datos de geolocalización ni telemetría publicitaria.

**Contenido de sesiones remotas.** Al conectarte a un equipo remoto se transmiten video, audio, entradas de teclado y ratón, portapapeles (cuando lo envías o copias) y archivos transferidos entre ambos dispositivos. Conéctate únicamente a equipos propios o autorizados.

Torobyte Remote no incluye publicidad, rastreadores de anuncios ni analítica de comportamiento.

### 3. Almacenamiento y seguridad local

**Datos locales en Android.** La identidad del dispositivo y las contraseñas que decidas recordar se cifran localmente usando Android Keystore / AES-GCM y se excluyen de las copias de seguridad del dispositivo.

**Vistas previas remotas.** Desactivadas por defecto. Si decides activarlas en Ajustes → Privacidad, se guarda localmente una miniatura por equipo conectado y puedes borrarlas en cualquier momento.

**Conexiones cifradas.** Todas las conexiones de señalización utilizan TLS con verificación de certificado y las sesiones multimedia utilizan cifrado DTLS/SRTP de extremo a extremo.

### 4. Permisos móviles y consentimiento

**Autorización de red.** Antes de conectarse por primera vez al servidor, la aplicación solicita tu consentimiento. Puedes revisar esta política o revocar el consentimiento en Ajustes → Privacidad.

**Permisos del sistema.** La app de Android actúa únicamente como controlador remoto y no captura tu pantalla local, cámara ni micrófono. Los archivos se envían y guardan mediante el selector nativo de Android.

### 5. Contacto

Para consultas sobre privacidad o gestión de tus registros en el servidor de Torobyte, visita `https://remoto.torobyte.com`.

---

## English

Last updated: December 7, 2026

Torobyte Remote respects your privacy and data security. This policy explains how information is processed when using the Torobyte Remote desktop, web, and Android clients with `remoto.torobyte.com`, as well as your local privacy controls.

### 1. Scope

This policy applies to Torobyte Remote desktop (Windows and macOS), web client, and Android mobile applications (based on open-source CrossDesk under GPL-3.0).

### 2. Information processed and purposes

**Device connections and authentication.** To register devices, verify credentials, check online status, and establish remote sessions, the client and server process device IDs, authentication data, and basic operational logs.

**Necessary network information.** Establishing P2P and TURN relay connections requires network IP addresses and ports. No advertising trackers or behavioral analytics are included.

**Remote-session content.** During an active remote session, video, audio, keyboard/mouse input, clipboard text (when explicitly sent or copied), and files are transferred between the participating devices. Connect only to devices you own or are authorized to access.

### 3. Storage and security

**Local Android data.** Device identity and passwords you choose to save are encrypted locally with Android Keystore / AES-GCM and excluded from device backups.

**Encrypted transport.** Signaling connections verify TLS certificates and remote media streams use end-to-end DTLS/SRTP encryption.

### 4. Mobile permissions and consent

Before connecting for the first time, the Android app asks for your network consent. You can review this policy or withdraw consent anytime in Settings → Privacy. The Android app acts strictly as a controller and never captures your phone's screen, camera, or microphone.

### 5. Contact

For questions regarding privacy or server records, visit `https://remoto.torobyte.com`.
