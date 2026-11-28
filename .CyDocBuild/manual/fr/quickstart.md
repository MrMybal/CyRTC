---
id: quickstart
title: Exécuter son premier appel audio
description: Compiler et lancer deux points audio synthétiques avant d'ajouter des périphériques ou la vidéo.
section: Manuel
parent: getting-started
order: 1.5
previous: getting-started#build
next: sessions#negotiate
sourceRevision: 1
---

## Objectif et prérequis {#goal}

Exécutez l'exemple existant `cyrtc_loopback_audio`. Il connecte deux points dans un seul processus, transmet un son généré et mesure l'audio reçu. La réussite correspond à des trames décodées et à une énergie de sortie positive ; il ne joue aucun son et ne teste aucun périphérique physique.

Prévoyez un compilateur C++20, CMake 3.24+, Ninja et des dépendances CyTransport/CyDSP détectables. CyTransport doit fournir sa cible Loopback. Sous Windows, utilisez un terminal développeur configuré. Consultez la [préparation des dépendances](doc:getting-started#requirements).

## Compiler l'exemple {#build}

```sh
cmake --preset portable -G Ninja
cmake --build --preset portable --target cyrtc_loopback_audio
```

Le préréglage portable fournit le codec mu-law intégré et désactive les périphériques, la capture et les codecs externes. Il suffit pour ce premier appel. L'exécutable est placé dans `build/portable/bin/` (`cyrtc_loopback_audio.exe` sous Windows).

**Résultat attendu :** le résumé de configuration active Core et Audio, la cible Loopback est disponible et l'exemple se lie correctement. Si la cible manque, activez Loopback dans CyTransport et `CYRTC_BUILD_EXAMPLES` avec Audio activé ; consultez les [échecs de compilation et de liaison](doc:troubleshooting#build-link).

## Exécuter et comprendre l'appel {#run}

Depuis la racine du dépôt :

```sh
./build/portable/bin/cyrtc_loopback_audio
```

Sous Windows, exécutez `build/portable/bin/cyrtc_loopback_audio.exe`. Après environ deux secondes, le programme affiche `Decoded … audio frames, output energy …` et se termine avec le code 0. Les nombres varient selon l'ordonnancement ; une énergie positive constitue le critère de réussite. S'il renvoie le code 1, commencez par la [négociation](doc:troubleshooting#negotiation) et l'[audio silencieux](doc:troubleshooting#silent-audio).

```steps
{"items":[{"title":"Créer le point qui répond","body":"L'exemple enregistre `kProtocolId` avant l'écoute. Le gestionnaire appelle `RtcSession::answer`, attache son pipeline audio conservé et lance la négociation.","result":"L'appelant dispose d'un pair acceptant le flux de signalisation RTC.","troubleshooting":"Vérifiez le résultat de l'enregistrement du protocole et de la mise en écoute avant de connecter."},{"title":"Démarrer l'appelant et les deux threads","body":"L'exemple connecte le pair Loopback, appelle `RtcSession::offer`, attache le pipeline de l'appelant puis démarre les deux threads audio et la session appelante.","result":"Les deux points choisissent un codec audio commun et la session de réponse est conservée.","troubleshooting":"Vérifiez chaque Result/Status et conservez les deux sessions et pipelines. Consultez la [configuration de session](doc:sessions#negotiate)."},{"title":"Fournir des blocs de 10 ms","body":"L'exemple fournit à `processAudio` de chaque pipeline des blocs planaires de 480 échantillons à 48 kHz. Il efface la sortie avant chaque appel et cumule l'énergie audio décodée.","result":"Le nombre de trames reçues et l'énergie de sortie augmentent ; aucun microphone n'est ouvert.","troubleshooting":"N'attendez aucun son dans les haut-parleurs. Vérifiez le démarrage des threads, le mode muet et le [contrat du rappel hôte](doc:audio#callback)."},{"title":"Fermer et arrêter","body":"Après avoir fourni les blocs, l'exemple ferme l'appel RTC, arrête les deux pipelines et termine les moteurs Loopback.","result":"L'exécutable affiche ses compteurs puis se termine.","troubleshooting":"Dans une application, effectuez la fermeture sur un thread de contrôle externe après l'arrêt du rappel hôte ; consultez les [règles de durée de vie](doc:sessions#lifetime)."}]}
```

## Continuer dans son application {#next-steps}

Gardez le même ordre en remplaçant Loopback par un pair CyTransport connecté et authentifié. Lisez la [configuration de session](doc:sessions#negotiate), puis choisissez l'[audio géré par l'hôte](doc:audio#callback) ou le [pont de périphériques](doc:audio#configure). Ajoutez la [vidéo](doc:video#configure) lorsque l'appel audio fonctionne, avec une horloge partagée et un codec vidéo commun.
