---
id: overview
title: CyRTC
description: Ajouter des appels audio et vidéo en temps réel à une application C++20.
section: Manuel
order: 0
previous:
next: getting-started#requirements
sourceRevision: 2
---

## Choisir son intégration {#integration}

CyRTC 0.1.0 est une bibliothèque C++20 en développement pour les applications utilisant CyTransport. Elle ajoute la négociation des appels, la mise en paquets des médias, la restitution adaptative et des pipelines audio/vidéo optionnels. Fournissez un pair de transport connecté et authentifié, puis conservez la session et les pipelines pendant toute la durée de l'appel.

| Cible | Utilisation |
| --- | --- |
| `CyRTC::Core` | Sessions, négociation, horloges, tampons de gigue, fragmentation et gestionnaires de médias personnalisés ; dépend de CyTransport |
| `CyRTC::Audio` | Audio de l'hôte ou de CyAudioCore, files/mixage CyDSP, Opus et annulation d'écho ; dépend de Core et CyDSP |
| `CyRTC::Video` | Conversion/redimensionnement, OpenH264, capture native et rappels d'images décodées ; dépend de Core |
| `CyRTC::CyRTC` | Regroupement des cibles activées |

Utilisez Core si l'application possède déjà sa pile multimédia. Ajoutez Audio et Video pour employer les threads de traitement fournis. Les dépendances optionnelles déterminent les codecs et les moteurs de capture disponibles ; une compilation minimale réussie ne fournit pas automatiquement H.264.

```diagram
{"type":"flow","title":"La place de CyRTC","description":"L'hôte fournit les périphériques ou les images. Les pipelines traitent les médias ; Core les négocie et les met en paquets ; CyTransport les transmet à l'autre point. La réception suit le chemin inverse.","nodes":[{"id":"host","label":"Audio / vidéo de l'hôte","x":20,"y":20,"link":"doc:audio#callback"},{"id":"pipelines","label":"Threads Audio / Video","x":400,"y":20,"link":"doc:video#configure"},{"id":"core","label":"CyRTC Core","x":400,"y":155,"link":"doc:sessions#negotiate"},{"id":"transport","label":"Pair CyTransport","x":20,"y":155,"link":"doc:reference#wire"}],"edges":[{"from":"host","to":"pipelines","label":"Trames"},{"from":"pipelines","to":"core","label":"Médias encodés"},{"from":"core","to":"transport","label":"Datagrammes"}]}
```

## Démarrer un appel {#start}

Commencez par le [tutoriel du premier appel audio](doc:quickstart#goal) pour compiler et exécuter un appel utilisant un audio synthétique. Il ne nécessite ni microphone, ni caméra, ni service distant.

| Votre tâche | Point de départ |
| --- | --- |
| Choisir les dépendances ou installer la bibliothèque | [Compiler et intégrer](doc:getting-started#requirements) |
| Ajouter un appel à un pair de transport existant | [Cycle de vie des sessions](doc:sessions#negotiate) |
| Alimenter un moteur audio existant | [Rappel audio de l'hôte](doc:audio#callback) |
| Capturer ou afficher la vidéo | [Intégration vidéo](doc:video#configure), puis [autorisations des plateformes](doc:platforms#capture) |
| Résoudre une erreur ou une absence de média | [Dépannage](doc:troubleshooting#first-checks) |

Les liens précédent/suivant suivent ce parcours : compilation, premier appel, sessions, audio, vidéo, plateformes, dépannage et référence. L'arbre regroupe les sujets indépendamment. Utilisez Ctrl+K pour chercher ; un résultat peut ouvrir directement la section correspondante.

L'exemple source `examples/loopback_audio.cpp` connecte deux points audio synthétiques sans ouvrir de périphérique. Pour la capture, consultez les [prérequis des plateformes](doc:platforms#capture) avant de demander les autorisations.

## Limites de l'intégration {#limits}

CyRTC utilise sa propre signalisation `cyrtc/1.0` et son propre format de datagrammes. Il n'est pas interopérable avec WebRTC/RTP. La sécurité du transport, la connectivité et les dialogues d'autorisation relèvent de l'application et du moteur de transport choisi.

Le chemin audio intégré est mono à 48 kHz, avec des trames réseau de 20 ms. La synchronisation audio/vidéo estime la latence de restitution ; elle ne mesure pas l'instant exact de présentation au convertisseur audio et ne rééchantillonne pas pour corriger la dérive des périphériques à long terme. La stabilité API/ABI n'est pas garantie entre les versions mineures 0.x. Recompilez les consommateurs avec les bibliothèques statiques.

Consultez le [dépannage](doc:troubleshooting#first-checks), les [points d'entrée de l'API publique](doc:reference#api) et les [licences](doc:licenses#components).
