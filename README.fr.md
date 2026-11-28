<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/fr/overview">Manuel</a><br>
      <a href="https://github.com/MrMybal/CyRTC">Dépôt</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle"><strong>CyRTC</strong><br><sub>Audio/vidéo temps réel en C++20</sub></td>
    <td width="300" align="right" valign="top">
      <p><sub>Licence de la bibliothèque</sub><br><a href="LICENSE"><strong>MIT</strong></a></p>
      <p><sub>Version</sub><br><a href="VERSION.fr.md"><strong>0.1.0</strong></a><br><strong>EN DÉVELOPPEMENT</strong></p>
    </td>
  </tr>
</table>

<h1 align="center">CyRTC</h1>

Une bibliothèque de communication C++20 modulaire pour les applications CyTransport. CyRTC négocie les appels, transporte les trames audio/vidéo et fournit des threads de traitement optionnels. CyDSP apporte les primitives audio ; CyAudioCore fournit les périphériques microphone et haut-parleur optionnels.

> **EN DÉVELOPPEMENT · 0.1.0**
>
> Disponible sous forme de sources pour l'intégration et l'évaluation sur les cibles. Consultez les [notes de version et limites connues](VERSION.fr.md).

## À propos de CyRTC

Négociez les codecs sur un flux fiable `cyrtc/1.0` et envoyez les médias dans des datagrammes non fiables dimensionnés selon la MTU. Un pipeline audio peut mélanger les participants de plusieurs sessions. La vidéo est fournie par des rappels I420 ou RGBA empruntés. L'application choisit son interface, son moteur de rendu et son transport.

Le format réseau est propre à CyRTC et n'est pas interopérable avec RTP/WebRTC. L'hôte gère l'authentification et le chiffrement du transport, la connectivité et les dialogues d'autorisation. Les en-têtes des SDK natifs et codecs restent privés.

## Fonctionnalités

- **Core :** négociation, fragmentation/réassemblage, tampons de gigue audio adaptatifs et vidéo temporisés, horloges partagées, rapports de perte et contrôle du débit vidéo.
- **Audio :** mono à 48 kHz, annulation d'écho sur 10 ms, Opus sur 20 ms avec PLC/FEC, intégration au rappel de l'hôte, mixage des participants, mode muet et CyAudioCore Core/Devices optionnel.
- **Vidéo :** conversion/redimensionnement libyuv ou portable, encodage/décodage logiciel OpenH264, récupération par images clés, restitution selon l'horloge audio et interfaces de codec/capture personnalisées.
- **Capture native :** Windows DXGI/WGC/Media Foundation, Linux PipeWire/V4L2, macOS ScreenCaptureKit/AVFoundation et Android MediaProjection/Camera2. Les autorisations et le comportement matériel nécessitent une validation par l'hôte sur la cible.
- **Modules :** cibles statiques `CyRTC::Core`, `CyRTC::Audio`, `CyRTC::Video` et regroupement `CyRTC::CyRTC` ; sélection indépendante des pipelines, de la capture et des bibliothèques externes.

---

## Installation

CyRTC est distribué sous forme de sources. Utilisez CMake 3.24+, C++20 et CyTransport 0.1.x. L’audio nécessite aussi CyDSP ; les périphériques audio natifs nécessitent CyAudioCore 0.2.x. Fournissez des en-têtes et binaires de dépendances compatibles avec chaque ABI cible.

Installez une compilation, ajoutez son préfixe et ceux des dépendances à `CMAKE_PREFIX_PATH`, puis liez les composants choisis :

```cmake
find_package(CyRTC 0.1 CONFIG REQUIRED COMPONENTS Audio Video)
target_link_libraries(my_app PRIVATE CyRTC::Audio CyRTC::Video)
```

## Sources, compilation et bibliothèques nécessaires

Placez CyTransport et CyDSP à côté de CyRTC, fournissez des chemins explicites `CYRTC_*_SOURCE_DIR` ou utilisez des paquets installés. Le pont de périphériques optionnel nécessite aussi CyAudioCore. La configuration ne télécharge aucune dépendance.

```sh
git clone https://github.com/MrMybal/CyRTC.git
cd CyRTC
cmake --preset portable -G Ninja
cmake --build --preset portable
ctest --preset portable
cmake --install build/portable --config Release --prefix build/install
```

Cette compilation portable désactive les codecs externes, les périphériques et la capture native. Utilisez `core` pour Core seul, `release` pour les bibliothèques optionnelles disponibles ou `production` pour exiger Opus, SpeexDSP, libyuv et OpenH264. Le nom du préréglage n'indique pas la maturité de la version. Exécutez Ninja dans un environnement de compilation configuré ; Windows accepte aussi le générateur Visual Studio 2022.

`CYRTC_WITH_OPUS`, `CYRTC_WITH_SPEEXDSP`, `CYRTC_WITH_LIBYUV`, `CYRTC_WITH_OPENH264` et `CYRTC_WITH_PIPEWIRE` acceptent `AUTO`, `ON` ou `OFF`. Sans Opus, mu-law reste disponible. NLMS et la conversion portables restent disponibles sans SpeexDSP/libyuv. La vidéo nécessite OpenH264 ou un codec personnalisé.

Consultez le [guide de compilation](Documentation/Documentation.html#/fr/getting-started), les [plateformes](Documentation/Documentation.html#/fr/platforms) et l'[intégration des appels](Documentation/Documentation.html#/fr/sessions). Après téléchargement du dépôt, ouvrez directement `Documentation/Documentation.html` pour lire le manuel hors ligne complet. GitHub affiche les sources HTML sans exécuter le lecteur.

Pour un premier appel fonctionnel, suivez le [tutoriel audio synthétique](Documentation/Documentation.html#/fr/quickstart/goal), puis les guides d'intégration audio/vidéo. Le [guide de dépannage](Documentation/Documentation.html#/fr/troubleshooting/first-checks) associe à chaque symptôme des vérifications, une correction et un résultat attendu. Le manuel propose des parcours guidés, une recherche par section, des schémas d'architecture et un graphe explorable du cycle de vie d'un appel.

---

## Licence

Le code original de CyRTC utilise la [licence MIT](LICENSE). Les dépendances conservent leurs conditions. Gardez les notices complètes lors de la distribution de code lié.

| Bibliothèque · source | Licence · conditions | Utilisation / périmètre |
| --- | --- | --- |
| [CyTransport](https://github.com/MrMybal/CyTransport) | [MIT](https://github.com/MrMybal/CyTransport/blob/main/LICENSE) | Contrat de transport et moteur Loopback réservé aux tests |
| [CyDSP](https://github.com/MrMybal/CyDSP) | [MIT](https://github.com/MrMybal/CyDSP/blob/main/LICENSE) | Blocs audio, files SPSC et mixage |
| [CyAudioCore](https://github.com/MrMybal/CyAudioCore) | [MIT](https://github.com/MrMybal/CyAudioCore/blob/main/LICENSE) | Pont Core/Devices optionnel ; conserver les notices de ses dépendances privées |
| [Opus](https://opus-codec.org/) | [BSD-3-Clause](third_party/licenses/opus.txt) | Codec audio optionnel ; notice de brevets incluse |
| [SpeexDSP](https://github.com/xiph/speexdsp) | [BSD-3-Clause](third_party/licenses/speexdsp.txt) | Annulation d'écho optionnelle |
| [libyuv](https://chromium.googlesource.com/libyuv/libyuv/) | [BSD-3-Clause](third_party/licenses/libyuv.txt) | Conversion/redimensionnement optionnels ; concession de brevets incluse |
| [OpenH264](https://github.com/cisco/openh264) | [BSD-2-Clause](third_party/licenses/openh264.txt) | Codec vidéo optionnel ; droit d’auteur et couverture des brevets H.264 sont distincts |
| [PipeWire](https://pipewire.org/) | [MIT](https://gitlab.freedesktop.org/pipewire/pipewire/-/blob/master/LICENSE) | Capture Linux optionnelle ; conserver les notices du paquet installé |
| [CyDoc 0.2.0](https://github.com/MrMybal/CyDoc) | [MIT](Documentation/DocData/CyDoc.LICENSE.txt) | Lecteur de documentation hors ligne, module de graphe inclus ; notices intégrées dans `Documentation/DocData/` |

Consultez la [provenance des dépendances et les notices complètes](third_party/README.md). Les SDK des systèmes sont des prérequis externes. Ce tableau indexe les licences sans remplacer les notices de distribution.

## Références et liens

- [Manuel hors ligne](Documentation/Documentation.html#/fr/overview)
- [Premier appel audio](Documentation/Documentation.html#/fr/quickstart/goal)
- [Dépannage](Documentation/Documentation.html#/fr/troubleshooting/first-checks)
- [Notes de version](VERSION.fr.md)
- [Exemple audio sans interface](examples/loopback_audio.cpp)
- [Suivi des problèmes](https://github.com/MrMybal/CyRTC/issues)
