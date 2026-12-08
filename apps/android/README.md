# Torobyte Remote para Android

Cliente nativo de escritorio remoto para Android (arm64-v8a, Android 8.0 / API 26+), basado en CrossDesk (GPL-3.0) y MiniRTC (LGPL-3.0), preconfigurado en español para `remoto.torobyte.com:9099`.

## Requisitos de compilación

- JDK 17 o superior
- Android SDK Platform 36.1, Build Tools 36.0.0, NDK `28.2.13676358`
- Xmake 3.1.1+, Python 3.9+, Git, CMake

## Compilación desde código fuente

```sh
git submodule update --init --recursive
cd apps/android
./gradlew :app:assembleRelease
```

El APK compilado se genera en `apps/android/app/build/outputs/apk/release/`.
Para instalarlo en un dispositivo Android, firma el APK con `zipalign -P 16` y `apksigner`.
