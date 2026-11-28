---
id: licenses
title: Licences et distribution
description: Comprendre la licence de la bibliothèque et les notices des dépendances optionnelles.
section: Manuel
parent: overview
order: 7
previous: reference#api
next:
kind: guide
sourceRevision: 2
---

## Composants et conditions {#components}

Le code original de CyRTC est sous licence MIT. Conservez sa mention de droit d'auteur et d'autorisation. Les bibliothèques optionnelles gardent leurs propres conditions ; la licence d'une dépendance ne remplace pas celle de l'application.

| Composant | Licence | Périmètre |
| --- | --- | --- |
| CyTransport, CyDSP, CyAudioCore | MIT | Contrat de transport, primitives audio et pont Core/Devices optionnel ; conserver les notices transitives de chaque paquet |
| Opus | BSD-3-Clause et notice de brevets | Codec audio optionnel |
| SpeexDSP | BSD-3-Clause | Annulation d'écho optionnelle |
| libyuv | BSD-3-Clause et concession de brevets | Conversion/redimensionnement optionnels |
| OpenH264 | BSD-2-Clause | Codec vidéo optionnel ; conditions de droit d'auteur et couverture des brevets H.264 sont distinctes |
| PipeWire | MIT | Capture Linux optionnelle ; utiliser les notices du paquet exact installé |
| CyDoc 0.2.0 | MIT, avec les notices des dépendances intégrées | Lecteur de documentation hors ligne et module de graphe uniquement |

Le dépôt source contient les textes complets des codecs dans `third_party/licenses/` et un index de provenance dans `third_party/README.md`. Les notices du lecteur généré sont dans `Documentation/DocData/`. CyAudioCore Core/Devices peut contenir des dépendances privées permissives ; conservez les notices distribuées avec ce paquet. Les SDK des systèmes sont des prérequis externes.

## Redistribuer une compilation {#distribute}

Distribuez les textes de licence adaptés avec les binaires tiers liés, y compris en liaison statique. CyRTC ne fusionne pas les implémentations externes dans ses archives et ne télécharge pas de codecs binaires. Vérifiez les conditions des éléments exacts distribués. La distribution OpenH264 précompilée de Cisco et un codec compilé depuis les sources n'ont pas automatiquement la même couverture de brevets ; consultez les [informations amont](https://www.openh264.org/).

Distribuez tout le répertoire `Documentation/` si vous incluez ce manuel hors ligne. Node.js et le générateur de documentation ne sont pas nécessaires à sa lecture.
