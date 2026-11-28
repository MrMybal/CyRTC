---
id: platforms
title: Préparer les plateformes
description: Configurer les chaînes natives et gérer les autorisations et ressources de capture.
section: Manuel
parent: getting-started
order: 5
previous: video#configure
next: troubleshooting#first-checks
kind: guide
sourceRevision: 2
---

## Chaînes de compilation natives {#toolchains}

| Plateforme | Prérequis |
| --- | --- |
| Windows | Visual Studio 2022 C++20 ou clang-cl/STL MSVC compatibles, SDK Windows avec C++/WinRT ; SDK récent pour WGC |
| Linux | GCC 12+ ou Clang récent, paquets de développement des codecs choisis, PipeWire et pont ALSA optionnel |
| macOS | AppleClang C++20, SDK contenant ScreenCaptureKit (12.3+), prise en charge Objective-C++/ARC |
| Android | NDK C++20 ; API 26 pour le chemin de capture combiné, dépendances compilées par ABI |

La configuration prend en charge les compilations Windows et Linux natives. Android dispose d'une couverture en compilation croisée. Les sources macOS sont fournies mais nécessitent une validation de compilation native. Le comportement physique du microphone, de la caméra et de l'écran, ainsi que les autorisations, nécessitent des essais sur chaque plateforme cible.

Sous Windows, utilisez les préréglages depuis un terminal développeur, ou configurez le préréglage production avec `-G "Visual Studio 17 2022" -A x64` et un préfixe de dépendances installées. Les bibliothèques des SDK natifs restent privées à l'implémentation.

Sous Ubuntu, une installation complète des dépendances peut utiliser :

```sh
sudo apt-get install cmake ninja-build pkg-config libopus-dev libspeexdsp-dev \
  libyuv-dev libopenh264-dev libpipewire-0.3-dev libspa-0.2-dev libasound2-dev
cmake --preset production -G Ninja
cmake --build --preset production
ctest --preset production
```

Sous macOS, fournissez les paquets de codecs équivalents et un SDK adapté. ScreenCaptureKit est lié faiblement ; l'hôte doit fournir les déclarations d'usage de la caméra et obtenir le consentement d'enregistrement de l'écran.

Pour Android, définissez `CMAKE_TOOLCHAIN_FILE` vers `build/cmake/android.toolchain.cmake` du NDK, `ANDROID_ABI=arm64-v8a` et `ANDROID_PLATFORM=android-26`. Désactivez les tests/exemples de l'hôte et fournissez un préfixe de dépendances Android. Ne liez jamais de codecs de l'hôte à une compilation croisée.

## Autorisations et propriété de la capture {#capture}

| Plateforme | Chemin de capture et action de l'hôte |
| --- | --- |
| Windows | DXGI pour les écrans, WGC pour les fenêtres, Media Foundation pour les caméras ; vérifier la disponibilité à l'exécution et les autorisations système |
| Linux | Tampons caméra V4L2 ; images d'écran/fenêtre PipeWire issues d'un descripteur distant et d'un identifiant de nœud autorisés par portail, fournis par l'hôte |
| macOS | ScreenCaptureKit et AVFoundation ; l'application obtient les consentements d'enregistrement et de caméra |
| Android | Lecteur d'images Camera2 et surface de lecteur MediaProjection ; l'hôte obtient le consentement et crée/gère le VirtualDisplay |

CyRTC n'ouvre pas les dialogues du portail. Pour PipeWire, fournissez `ScreenCaptureOptions::nativeFd` et `nativeNodeId` ; la source prend possession du descripteur. Consultez le contrat décrit dans `Capture.hpp`. Les formats et la gestion du curseur varient selon le moteur.

Pour la capture d'écran Android, démarrez la source, récupérez l'`ANativeWindow*` emprunté via `androidCaptureSurface`, enveloppez-le dans une Surface Java et connectez le VirtualDisplay de l'hôte. La fenêtre reste valide jusqu'à l'arrêt de la source. Libérez le VirtualDisplay avant cet arrêt. Gérez la révocation des autorisations et le cycle de vie applicatif sur le thread de contrôle de l'hôte.
