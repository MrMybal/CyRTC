---
id: audio
title: Intégrer l'audio
description: Fournir l'audio de l'hôte, choisir les codecs et régler l'annulation d'écho.
section: Manuel
parent: sessions
order: 3
previous: sessions#negotiate
next: video#configure
kind: guide
sourceRevision: 2
---

## Configurer le pipeline {#configure}

Incluez `CyRTC/Audio/AudioPipeline.hpp` et liez `CyRTC::Audio`. `AudioPipeline::create(config)` renvoie un résultat contenant un pipeline partagé. Vérifiez-le, attachez chaque session avec `attach`, puis démarrez le thread de traitement. Une configuration de codecs vide sélectionne les codecs intégrés disponibles ; fournissez des implémentations d'`IAudioCodec` pour remplacer cette liste.

Définissez `AudioPipelineConfig::useDevices=false` lorsque l'hôte gère l'audio. Avec le pont CyAudioCore activé, le mode périphériques ouvre les identifiants d'entrée/sortie configurés via Core/Devices. L'accès aux périphériques et les autorisations doivent être disponibles sur la cible. Le mode géré par l'hôte fonctionne aussi lorsque le pont n'est pas compilé.

## Alimenter un rappel audio existant {#callback}

Travaillez à 48 kHz et appelez `processAudio(capture, render)` depuis un seul thread de rappel audio, avec des vues planaires `cydsp::AudioBlock`. Des tailles de rappel quelconques sont acceptées. Le pipeline moyenne les canaux de capture en mono et ajoute l'audio mono reçu à chaque canal de sortie de l'hôte. Effacez ou remplissez le tampon de restitution de l'hôte avant l'appel : la référence d'écho inclut cette sortie réellement sommée.

Le rappel utilise des blocs préalloués et des files SPSC. Il n'appelle ni codec, ni réseau, ni rappel applicatif. Le thread de traitement applique l'annulation d'écho sur des blocs de 480 échantillons/10 ms et encode deux blocs par trame réseau mono de 20 ms. N'appelez pas `processAudio` simultanément depuis plusieurs producteurs. En surcharge, des blocs de capture sont abandonnés ; en manque de restitution, la contribution distante est silencieuse. Surveillez `captureBlocksDropped` et `renderUnderruns` dans `stats()`.

```diagram
{"type":"flow","title":"Garder les traitements hors du rappel audio","description":"La ligne supérieure transmet les blocs du microphone au thread de traitement. La ligne inférieure ramène l'audio distant décodé à la sortie de l'hôte. Les files SPSC séparent le rappel des codecs et du réseau.","nodes":[{"id":"capture","label":"Rappel hôte : capture + référence de restitution","x":20,"y":20},{"id":"capture-queue","label":"File SPSC de capture","x":340,"y":20},{"id":"send","label":"Thread : annulation d'écho + encodage + envoi","x":660,"y":20},{"id":"decode","label":"Thread : réception + décodage + mixage","x":660,"y":180},{"id":"render-queue","label":"File SPSC de restitution","x":340,"y":180},{"id":"render","label":"Rappel hôte : ajout de l'audio distant","x":20,"y":180}],"edges":[{"from":"capture","to":"capture-queue","label":"10 ms"},{"from":"capture-queue","to":"send"},{"from":"decode","to":"render-queue"},{"from":"render-queue","to":"render"}]}
```

## Annulation d'écho et codecs {#echo}

Activez `echoCancellation` et réglez `EchoCancellerConfig::tailMs` et `referenceDelayMs` selon le chemin réel de capture/restitution. SpeexDSP est sélectionné lorsqu'il est disponible ; NLMS portable sert de solution de repli. NLMS consomme davantage de CPU et gère moins bien les échos complexes et les conversations simultanées. Un `IEchoCanceller` personnalisé doit appartenir exclusivement à un seul thread de pipeline.

Opus utilise le mono à 48 kHz, des trames de 20 ms, la compensation des pertes et la FEC intégrée. Le codec mu-law intégré permet l'audio sans bibliothèque de codec externe. Une session nécessite un codec commun aux deux points. La négociation stéréo réseau et le rééchantillonnage des périphériques ne sont pas fournis.

Chaque participant possède son état de codec et son tampon de gigue. Le thread mélange les participants reçus avec les opérations vectorielles CyDSP et limite la somme à [-1, 1]. `setMuted(true)` contrôle la transmission du microphone local. Utilisez séparément la signalisation d'état des médias si l'interface distante doit afficher cet état.

## Synchroniser audio et vidéo {#clock}

Utilisez le même `MediaClock` pour les pipelines audio et vidéo d'un point ; l'horloge de processus est celle par défaut. Le comptage des échantillons capturés ancre le temps d'envoi. L'audio décodé et la latence estimée de la file de restitution ancrent la lecture distante. Cette synchronisation est estimée, sans horodatage précis du convertisseur audio ni rééchantillonnage de dérive à long terme. Arrêtez le rappel de l'hôte avant d'arrêter ou de détruire son pipeline.
