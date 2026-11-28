---
id: getting-started
title: Compiler et intégrer
description: Choisir les dépendances, compiler la bibliothèque et lier un consommateur CMake.
section: Manuel
parent: overview
order: 1
previous: overview#integration
next: quickstart#goal
kind: guide
sourceRevision: 2
---

## Prérequis {#requirements}

Utilisez CMake 3.24+, un compilateur C++20 et CyTransport 0.1. L'audio nécessite aussi CyDSP. Le pont de périphériques optionnel nécessite CyAudioCore 0.2 Core/Devices. Fournissez des cibles existantes, les chemins explicites `CYRTC_CYTRANSPORT_SOURCE_DIR`, `CYRTC_CYDSP_SOURCE_DIR`, `CYRTC_CYAUDIOCORE_SOURCE_DIR`, des dépôts voisins ou des paquets installés via `CMAKE_PREFIX_PATH`. CMake ne télécharge aucune dépendance.

Pour les compilations principales, `CYRTC_USE_SIBLING_CHECKOUTS` active la recherche des dépôts voisins. Les cibles existantes sont prioritaires, suivies des répertoires sources explicites, des dépôts voisins et des paquets installés. Utilisez un dépôt CyAudioCore à jour avec ses corrections de files et d'AMidi pour Clang/Android, ou désactivez le pont avec `CYRTC_WITH_CYAUDIOCORE=OFF`.

## Compiler depuis les sources {#build}

```sh
git clone https://github.com/MrMybal/CyRTC.git
cd CyRTC
cmake --preset portable -G Ninja
cmake --build --preset portable
ctest --preset portable
```

Ces commandes supposent que Ninja et les dépendances CyTransport/CyDSP sont disponibles. Sous Windows, exécutez-les dans un environnement de compilation configuré. `portable` compile les deux pipelines sans codecs externes, périphériques ni capture native. Utilisez `core` pour Core seul, `release` pour les bibliothèques optionnelles disponibles, ou `production` pour exiger Opus, SpeexDSP, libyuv et OpenH264. Le nom du préréglage production ne définit pas la maturité de la version.

| Option | Effet |
| --- | --- |
| `CYRTC_BUILD_AUDIO`, `CYRTC_BUILD_VIDEO` | Choisir les cibles des pipelines |
| `CYRTC_WITH_CYAUDIOCORE` | Activer le pont Core/Devices |
| `CYRTC_BUILD_CAPTURE` | Compiler les sources de capture native |
| `CYRTC_WITH_OPUS`, `CYRTC_WITH_SPEEXDSP` | `AUTO`, `ON` ou `OFF` pour les dépendances audio |
| `CYRTC_WITH_LIBYUV`, `CYRTC_WITH_OPENH264`, `CYRTC_WITH_PIPEWIRE` | `AUTO`, `ON` ou `OFF` pour les dépendances vidéo |
| `CYRTC_BUILD_TESTS`, `CYRTC_BUILD_EXAMPLES` | Compiler les suites de tests et les exemples |
| `CYRTC_INSTALL` | Générer les règles d'installation et de paquet |

`AUTO` accepte l'absence d'une bibliothèque ; `ON` fait échouer la configuration si elle manque. Sans Opus, mu-law reste disponible. Sans SpeexDSP ou libyuv, l'implémentation portable NLMS ou de conversion/redimensionnement est utilisée. La vidéo nécessite OpenH264 ou un codec fourni par l'application. Opus/libyuv acceptent `CYRTC_OPUS_SOURCE_DIR`/`CYRTC_LIBYUV_SOURCE_DIR` ; SpeexDSP/OpenH264 acceptent `CYRTC_SPEEXDSP_ROOT`/`CYRTC_OPENH264_ROOT`. Les paquets installés et pkg-config sont aussi pris en charge lorsque cela s'applique.

## Installer et consommer {#consume}

```sh
cmake --install build/portable --config Release --prefix build/install
```

```cmake
find_package(CyRTC 0.1 CONFIG REQUIRED COMPONENTS Audio Video)
target_link_libraries(my_app PRIVATE CyRTC::Audio CyRTC::Video)
```

Ajoutez les préfixes d'installation de CyRTC et de ses dépendances au `CMAKE_PREFIX_PATH` du consommateur. Le paquet exporte Core et les cibles Audio/Video activées ; demander un composant désactivé fait échouer la configuration. Les archives statiques conservent leurs exigences de liaison aux dépendances. Installez des dépendances équivalentes même si la compilation initiale utilisait des chemins sources, et conservez leurs notices de distribution.

Pour intégrer les sources, ajoutez CyRTC avec `add_subdirectory` après avoir fourni les dépendances, puis liez les mêmes cibles. Consultez les [chaînes de compilation des plateformes](doc:platforms#toolchains).
