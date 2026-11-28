---
id: reference
title: API publique et contrats réseau
description: Retrouver les points d'entrée publics, les contrats de temps et l'aide par symptôme.
section: Manuel
parent: overview
order: 6
previous: troubleshooting#first-checks
next: licenses#components
kind: api
sourceRevision: 2
---

## Points d'entrée de l'API publique {#api}

Tous les types de la bibliothèque sont dans l'espace de noms `cyrtc` ; les en-têtes publics n'exposent pas ceux des SDK natifs ou des codecs. Incluez `CyRTC/CyRTC.hpp` pour l'en-tête général de Core, puis les en-têtes des pipelines choisis.

| En-tête | Interfaces principales |
| --- | --- |
| `CyRTC/Core/RtcSession.hpp` | `RtcSession::offer`, `answer`, `start`, `close`, `setCallbacks`, `stats` ; gestionnaires de médias et état d'appel |
| `CyRTC/Core/Result.hpp` | `Result<T>`, `Status`, `RtcError` ; vérifier l'échec avant de déréférencer |
| `CyRTC/Core/IAudioCodec.hpp`, `IVideoCodec.hpp`, `IEchoCanceller.hpp` | Contrats des codecs et de l'annulation d'écho personnalisés |
| `CyRTC/Core/VideoFrame.hpp`, `MediaClock.hpp` | Disposition des images empruntées et temps des médias |
| `CyRTC/Audio/AudioPipeline.hpp` | `AudioPipeline::create`, `attach`, `start`, `processAudio`, `setMuted`, `stop`, `stats` |
| `CyRTC/Video/VideoPipeline.hpp` | `VideoPipeline::create`, `attach`, `setCaptureSource`, `submitFrame`, `setCallbacks`, `start`, `stop`, `stats` |
| `CyRTC/Video/Capture.hpp` | `isCaptureSupported`, `enumerateCaptureDevices`, `createScreenCaptureSource`, `createCameraCaptureSource`, `androidCaptureSurface` |

La création renvoie `Result<std::shared_ptr<...>>` ; les méthodes de cycle de vie et de soumission renvoyant `Status` signalent les erreurs sans imposer d'exceptions. Consultez les en-têtes installés pour les signatures complètes, valeurs par défaut, propriétés des tampons et contrats de threads. Les gestionnaires de médias personnalisés ne doivent pas bloquer leurs rappels de transport.

## Diagnostiquer un appel {#diagnose}

Le [guide de dépannage](doc:troubleshooting#first-checks) fournit vérifications, corrections et résultats attendus. Cet index garde les symptômes courants à proximité de la référence API.

| Symptôme | Vérification |
| --- | --- |
| [Échec de négociation](doc:troubleshooting#negotiation) | Gestionnaire de protocole enregistré, pair connecté, gestionnaires attachés avant le démarrage, au moins un codec commun |
| [Audio silencieux](doc:troubleshooting#silent-audio) | Rappel hôte à 48 kHz, pipeline démarré, état muet, compteurs de décodage, tampon de sortie et manques de restitution |
| [Écho persistant](doc:troubleshooting#echo-dropouts) | Référence réelle de sortie sommée, réglages de délai/longueur, disponibilité SpeexDSP, chemin acoustique |
| [Aucun codec vidéo](doc:troubleshooting#video) | OpenH264 lié ou codec personnalisé compatible configuré aux deux points |
| [Vidéo figée après perte](doc:troubleshooting#video) | Compteurs d'images abandonnées/clés, signalisation fiable, débit cible et capacité des datagrammes |
| [Capture indisponible ou refusée](doc:troubleshooting#capture) | Capture native activée, disponibilité à l'exécution, autorisations/descripteur de portail, erreur de source |
| [Pixels du rappel invalides](doc:troubleshooting#video) | Image empruntée copiée/transférée avant le retour ; aucune vue conservée au-delà du rappel |
| [Arrêt bloqué](doc:troubleshooting#shutdown) | Arrêt/destruction depuis un thread de contrôle externe, rappel audio de l'hôte déjà arrêté |
| [Échec de liaison de la cible installée](doc:troubleshooting#build-link) | ABI et environnement d'exécution compatibles, préfixes et notices de toutes les dépendances disponibles |

## Contrats de temps et de paquets {#wire}

La base de temps des médias est de 48 000 ticks par seconde. Les datagrammes utilisent un en-tête de 10 octets, ou 14 avec fragmentation, dont les champs de séquence, d'horodatage et de trame sont en ordre réseau. La fragmentation interroge la capacité MTU actuelle du pair. Le réassemblage borne la mémoire en attente et expire les trames incomplètes. Les compteurs locaux déroulent les débordements de séquence et d'horodatage du format réseau.

Les rapports du récepteur et les métriques du transport pilotent l'adaptation du débit vidéo, y compris les plafonds des liens relayés. Ce format privé vise des versions CyRTC concordantes. Il ne fournit ni compatibilité RTP/WebRTC ni couche d'authentification/chiffrement indépendante.

Pour un exemple d'intégration reproductible, compilez `examples/loopback_audio.cpp`. Signalez les problèmes avec les options de compilation, la plateforme cible et un exemple minimal via le [suivi du projet](https://github.com/MrMybal/CyRTC/issues) ; évitez d'inclure des identifiants ou des captures personnelles.
