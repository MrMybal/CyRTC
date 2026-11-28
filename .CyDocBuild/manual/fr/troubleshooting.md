---
id: troubleshooting
title: Dépanner un appel
description: Vérifier un symptôme, appliquer une correction et reconnaître le résultat attendu.
section: Manuel
parent: overview
order: 5.5
previous: platforms#capture
next: reference#api
sourceRevision: 1
---

## Commencer par une vérification simple {#first-checks}

Relevez le `Result<T>` ou le `Status` en échec avant de modifier la configuration. Vérifiez `RtcSession::state()` et `stats()`, puis les compteurs du pipeline. Comparez les codecs activés et les paramètres négociés des deux points. Gardez les mises à jour d'interface hors des rappels multimédias.

Exécutez d'abord le [tutoriel audio synthétique](doc:quickstart#run) pour séparer les problèmes de l'application ou des périphériques de ceux de la session. Il ne nécessite ni capture physique ni service distant. Suivez le symptôme ci-dessous ; modifiez une cause à la fois et répétez la même vérification.

## Configuration, exemple absent ou échec de liaison {#build-link}

**Vérification :** lisez la première erreur CMake ou de liaison. CyTransport/CyDSP sont-ils détectables ? Le consommateur utilise-t-il la bonne ABI et le bon environnement d'exécution ? La bibliothèque manquante est-elle imposée à `ON`, ou un composant Audio/Video est-il désactivé ? La cible du tutoriel nécessite aussi `CyTransport::Loopback` et les exemples activés.

**Correction :** fournissez les cibles existantes, chemins sources ou préfixes des dépendances installées selon le guide [compiler et intégrer](doc:getting-started#requirements). Utilisez `portable` pour le premier tutoriel audio ; utilisez `production` uniquement avec les codecs qu'il exige. Installez des dépendances équivalentes pour un consommateur statique installé. Si la structure des dépendances a changé, configurez un nouveau répertoire de compilation au lieu de réutiliser des objets incompatibles.

**Résultat attendu :** CMake indique les modules et codecs voulus, puis l'exécutable choisi se lie sans symbole non résolu.

## La négociation échoue ou ne se connecte jamais {#negotiation}

**Vérification :** confirmez que le pair de transport est connecté, que le répondant a enregistré `kProtocolId` avant l'écoute et que les deux pipelines conservés ont été attachés avant le démarrage de la session. Examinez `onStateChanged` et `onNegotiated`. Au moins un type de média doit posséder un codec commun.

**Correction :** suivez l'[ordre offre/réponse](doc:sessions#negotiate), vérifiez chaque valeur renvoyée, conservez la session acceptée et convenez du même canal de datagrammes aux deux points. Affectez des canaux distincts aux appels simultanés sur un pair partagé.

**Résultat attendu :** chaque côté atteint `Connected` et expose des paramètres négociés compatibles. En cas d'échec, il atteint `Closed` avec une erreur à traiter.

## L'audio reste silencieux {#silent-audio}

**Vérification :** le thread de traitement et la session sont-ils démarrés ? La transmission locale est-elle muette ? Pour l'audio de l'hôte, un seul rappel fournit-il des blocs planaires à 48 kHz ? `framesDecoded` augmente-t-il, ou `renderUnderruns` augmente-t-il lorsque les données manquent ?

**Correction :** définissez `useDevices=false` pour un moteur existant, effacez ou remplissez sa sortie avant `processAudio` et continuez à fournir les blocs de capture/restitution depuis un seul thread de rappel. Respectez le [contrat du rappel](doc:audio#callback). En mode périphériques, vérifiez séparément les identifiants choisis et l'autorisation de l'hôte.

**Résultat attendu :** les trames décodées augmentent et la sortie de l'hôte contient la contribution distante. Le tutoriel synthétique indique une énergie positive mais ne joue volontairement aucun son.

## L'écho persiste ou l'audio se coupe {#echo-dropouts}

**Vérification :** la référence d'annulation d'écho correspond-elle à la sortie réellement sommée entendue par le microphone ? `tailMs`/`referenceDelayMs` sont-ils adaptés ? Examinez `captureBlocksDropped` et `renderUnderruns` ; distinguez une surcharge de capture de l'absence de données reçues.

**Correction :** activez l'annulation d'écho, fournissez la référence réelle de restitution et adaptez les [réglages d'écho](doc:audio#echo) au chemin matériel. Préférez SpeexDSP pour les échos et conversations simultanées difficiles. Gardez les opérations codec/réseau et les traitements bloquants hors du rappel audio de l'hôte.

**Résultat attendu :** l'écho diminue dans le même environnement acoustique et les compteurs de surcharge cessent d'augmenter sous la charge prévue. Le repli portable ne garantit pas l'annulation pour chaque pièce ou périphérique.

## Aucune vidéo ou image figée {#video}

**Vérification :** OpenH264 ou des codecs personnalisés concordants sont-ils disponibles aux deux points ? Une source est-elle démarrée, ou l'hôte soumet-il des images ? Comparez `framesSubmitted`, `framesEncoded`, `framesDecoded`, les pertes de session et les compteurs d'images clés.

**Correction :** confirmez d'abord la négociation du codec, puis fournissez des dispositions et pas mémoire valides au [pipeline vidéo](doc:video#submit). Après une perte réseau, gardez la signalisation fiable disponible pour que le récepteur demande une IDR. Vérifiez le débit et la capacité des datagrammes du pair. Copiez ou transférez les plans décodés empruntés avant le retour du rappel.

**Résultat attendu :** les compteurs d'encodage/décodage progressent et l'image reprend après une image clé utilisable. Ne conservez pas de vue d'image après son rappel.

## Capture indisponible ou autorisation refusée {#capture}

**Vérification :** la capture native a-t-elle été compilée, et `isCaptureSupported` indique-t-il le type demandé ? Un résultat positif ou une énumération n'accorde aucune autorisation système. Sous Linux, l'énumération des écrans/fenêtres peut être vide car le portail choisit la cible.

**Correction :** suivez la [préparation de la capture par plateforme](doc:platforms#capture). L'hôte obtient le consentement, transmet à PipeWire le descripteur dont la source prend possession et l'identifiant de nœud, ou connecte la surface Android empruntée à un VirtualDisplay. Gérez les révocations dans le cycle de vie de l'application.

**Résultat attendu :** la source démarre et les compteurs de soumission progressent. Un moteur absent nécessite une source de capture compatible fournie par l'hôte ou une compilation adaptée ; répéter les demandes d'autorisation n'ajoute pas de moteur manquant.

## L'arrêt se bloque ou la destruction est risquée {#shutdown}

**Vérification :** l'arrêt ou la destruction est-il appelé depuis un rappel de pipeline ou de capture ? L'hôte appelle-t-il encore `processAudio` pendant l'arrêt de son pipeline ?

**Correction :** transmettez une demande d'arrêt à un thread de contrôle externe, arrêtez le rappel hôte, puis fermez la session et arrêtez les threads de traitement depuis ce thread. Sous Android, libérez le VirtualDisplay avant d'arrêter sa source de capture. Consultez la [durée de vie et les threads](doc:sessions#lifetime).

**Résultat attendu :** les threads se terminent et les objets peuvent être libérés après la fin des rappels, sans attendre leur propre thread de rappel.

## Manuel hors ligne vide ou graphe absent {#manual}

**Vérification :** le répertoire `Documentation/` complet accompagne-t-il `Documentation.html`, avec `DocData/data.js`, `viewer.js`, `viewer.css`, les ressources et `media-graph.js` ? L'environnement autorise-t-il le JavaScript local ? Le lecteur ne peut pas s'exécuter dans l'affichage des sources HTML de GitHub.

**Correction :** restaurez tout le dossier exporté et ouvrez directement `Documentation.html` dans un environnement prenant en charge les fichiers locaux. Ne déplacez pas les scripts individuellement et n'ajoutez pas de serveur pour réparer des fichiers manquants. Utilisez la vue textuelle du graphe pour lire ses nœuds et connexions, et les filtres de recherche pour distinguer guides et références API.

**Résultat attendu :** l'arbre, le sélecteur anglais/français, la recherche par section et le graphe de cycle de vie de l'appel sont disponibles sans connexion réseau.

## Signaler un problème reproductible {#report}

Indiquez la plateforme cible, les modules/codecs choisis, le statut en échec, les compteurs utiles et un exemple minimal dans le [suivi du projet](https://github.com/MrMybal/CyRTC/issues). Distinguez un résultat synthétique du comportement matériel. Retirez les identifiants et captures personnelles avant de partager un rapport.
