---
id: overview
title: CyRTC
description: Ajouter des appels audio et vidéo en temps réel à une application C++20.
section: Manuel
order: 0
sourceRevision: 1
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

## Démarrer un appel {#start}

1. [Compiler les cibles nécessaires](doc:getting-started#build).
2. [Enregistrer le gestionnaire du protocole de réponse et créer une session](doc:sessions#negotiate).
3. Attacher l'[audio](doc:audio#configure) et/ou la [vidéo](doc:video#configure) avant de lancer la négociation.
4. Suivre les rappels d'état et de médias, puis [arrêter l'appel depuis un thread de contrôle](doc:sessions#lifetime).

L'exemple source `examples/loopback_audio.cpp` connecte deux points audio synthétiques sans ouvrir de périphérique. Pour la capture, consultez les [prérequis des plateformes](doc:platforms#capture) avant de demander les autorisations.

## Limites de l'intégration {#limits}

CyRTC utilise sa propre signalisation `cyrtc/1.0` et son propre format de datagrammes. Il n'est pas interopérable avec WebRTC/RTP. La sécurité du transport, la connectivité et les dialogues d'autorisation relèvent de l'application et du moteur de transport choisi.

Le chemin audio intégré est mono à 48 kHz, avec des trames réseau de 20 ms. La synchronisation audio/vidéo estime la latence de restitution ; elle ne mesure pas l'instant exact de présentation au convertisseur audio et ne rééchantillonne pas pour corriger la dérive des périphériques à long terme. La stabilité API/ABI n'est pas garantie entre les versions mineures 0.x. Recompilez les consommateurs avec les bibliothèques statiques.

Consultez le [dépannage et les points d'entrée de l'API publique](doc:reference#diagnose) ainsi que les [licences](doc:licenses#components).
