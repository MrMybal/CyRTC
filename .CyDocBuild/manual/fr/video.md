---
id: video
title: Capturer et afficher la vidéo
description: Fournir des images, choisir les sources de capture et utiliser les images décodées empruntées.
section: Manuel
parent: sessions
order: 4
previous: audio#clock
next: platforms#capture
kind: guide
sourceRevision: 2
---

## Configurer le pipeline {#configure}

Incluez `CyRTC/Video/VideoPipeline.hpp` et liez `CyRTC::Video`. Créez un pipeline, vérifiez son résultat, attachez les sessions et installez `VideoPipelineCallbacks` avant le démarrage. Fournissez des implémentations d'`IVideoCodec` ou compilez avec OpenH264. Un convertisseur portable seul ne fournit pas de codec vidéo.

Pour la capture native, incluez `CyRTC/Video/Capture.hpp`. Interrogez `isCaptureSupported`, énumérez les périphériques lorsque cela s'applique, créez une source d'écran ou de caméra avec les options adaptées puis passez-la à `setCaptureSource`. L'énumération et la disponibilité n'impliquent pas que l'autorisation soit accordée. Le [guide des plateformes](doc:platforms#capture) détaille les responsabilités de l'hôte.

## Fournir les images de l'application {#submit}

Appelez `submitFrame(VideoFrameView)` si l'hôte gère déjà la capture. Les vues décrivent le format, les dimensions, les pas mémoire et les plans empruntés ; conservez l'entrée valide pendant l'appel. Les images capturées ou soumises sont copiées dans un emplacement borné conservant la plus récente. En surcharge, une nouvelle image remplace l'ancienne en attente afin d'éviter une latence sans limite.

Le thread convertit/redimensionne pour chaque flux négocié, applique les changements de débit et d'image clé, encode puis envoie l'unité d'accès complète via la fragmentation de session. libyuv fournit la conversion et le redimensionnement bilinéaire lorsqu'il est disponible. Le redimensionneur portable utilise le plus proche voisin. Consultez les types publics d'images pour les dispositions et pas mémoire pris en charge.

## Afficher les images décodées {#render}

`VideoPipelineCallbacks::onRemoteVideoFrame` reçoit un identifiant de pair et un `VideoFrameView` emprunté sur le thread vidéo. Copiez les pixels ou terminez leur transfert avant de revenir : les plans expirent au retour du rappel. Définissez `VideoPipelineConfig::outputFormat` à `PixelFormat::RGBA` pour recevoir une représentation RGBA ; la valeur par défaut est I420.

Le récepteur absorbe un bref réordonnancement, abandonne les images delta inutilisables après une perte et demande une IDR à une fréquence bornée. La lecture suit l'ancrage audio de la session tant qu'il est récent, puis sa propre cadence vidéo. `stats()` expose les images soumises, abandonnées, encodées et décodées ainsi que les erreurs de codec.

## Changer ou arrêter la capture {#stop}

Sérialisez le remplacement de source et les appels de cycle de vie sur un thread de contrôle. N'arrêtez et ne détruisez pas le pipeline ou la source depuis son thread de rappel. Arrêtez et libérez les ressources de capture de l'hôte dans l'ordre requis ; Android doit libérer son VirtualDisplay avant l'arrêt de la source. `requestKeyFrame()` demande une image clé à l'encodeur local, tandis que `RtcSession::requestKeyFrame()` en demande une à l'émetteur distant.
