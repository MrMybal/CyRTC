# CyRTC 0.1.0

**EN DÉVELOPPEMENT · distribution des sources**

## Comportements disponibles

- Les sessions Core négocient l'audio/vidéo sur CyTransport et mettent les médias en paquets selon la capacité MTU du pair.
- L'audio fournit tampon de gigue, PLC/FEC, mixage mono à 48 kHz, annulation d'écho sur 10 ms et trames de codec de 20 ms.
- La vidéo fournit conversion/redimensionnement, OpenH264, restitution temporisée, récupération par images clés et interfaces de capture native.
- CMake exporte des cibles statiques Core, Audio et Video, des dépendances optionnelles et un exemple d'intégration sans interface.

## Limites connues

- La stabilité API/ABI n'est pas garantie entre les versions mineures 0.x.
- Le pipeline audio ne fournit ni négociation stéréo réseau, ni rééchantillonnage des périphériques, ni compensation de dérive par rééchantillonnage. La synchronisation audio/vidéo estime la latence de restitution sans horodatage exact du convertisseur audio.
- Les dépendances optionnelles peuvent manquer en mode AUTO. La vidéo nécessite OpenH264 ou un codec fourni par l'application. Le redimensionnement portable utilise le plus proche voisin ; NLMS consomme davantage de CPU et gère moins bien l'écho et les conversations simultanées que SpeexDSP.
- L'hôte gère la sécurité du transport, la connectivité et le consentement de capture. Chaque appel simultané sur un même pair nécessite son propre canal de datagrammes convenu. CyRTC n'est pas interopérable avec WebRTC/RTP et ne retransmet pas les médias.
- Windows et Linux disposent d'une couverture de compilation native ; Android dispose d'une couverture croisée. macOS nécessite une validation de compilation native. Le comportement des périphériques/captures physiques et les autorisations nécessitent une validation sur chaque cible.
- La licence de droit d'auteur OpenH264 et la couverture des brevets H.264 sont distinctes ; appliquez les conditions de l'élément exact distribué.

Aucune liste détaillée de bogues ni version binaire n'est publiée pour cette version source. Signalez les problèmes reproductibles dans le [suivi des problèmes](https://github.com/MrMybal/CyRTC/issues). Consultez le [manuel](Documentation/Documentation.html#/fr/overview) pour les contrats d'intégration et les prérequis des plateformes.
