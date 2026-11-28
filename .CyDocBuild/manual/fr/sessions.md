---
id: sessions
title: Connecter et gérer un appel
description: Négocier les médias, conserver les objets et gérer les états sans risque.
section: Manuel
parent: overview
order: 2
previous: quickstart#run
next: audio#configure
kind: guide
sourceRevision: 2
---

## Négocier les médias {#negotiate}

Enregistrez un gestionnaire de protocole pour `cyrtc::kProtocolId` (`cyrtc/1.0`) sur le moteur CyTransport qui répond, avant sa mise en écoute. Dans ce gestionnaire, appelez `RtcSession::answer(peer, stream)`, attachez les pipelines, installez les rappels et démarrez la session. Conservez la session acceptée après le retour du gestionnaire.

L'appelant reçoit un `cytransport::IPeerSession` connecté, appelle `RtcSession::offer(peer)`, attache les pipelines, installe les rappels et démarre l'appel. Vérifiez chaque `Result<T>` et `Status` avant d'accéder au résultat. Cet extrait suppose que `peer` est connecté et que `audio` est un AudioPipeline conservé :

```cpp
auto result = cyrtc::RtcSession::offer(peer);
if (!result) return;
auto call = *result;
if (!audio->attach(call)) return;
if (!audio->start()) return;
if (!call->start()) {
    audio->stop();
    return;
}
// Conserver call et audio dans le contrôleur d'appel de l'application.
```

Les états passent de `New` à `Negotiating`, puis `Connected` et enfin `Closed`. `RtcSessionCallbacks::onNegotiated` expose les paramètres retenus ; `onStateChanged` fournit l'état et l'erreur. Chaque type de média sélectionne un codec commun et des limites compatibles. Au moins un type commun est nécessaire. Aucun média ne peut être envoyé avant la connexion de la session.

## Durée de vie et threads {#lifetime}

Les sessions référencent faiblement les gestionnaires de médias. Conservez les pipelines et les sessions jusqu'à la fin de l'appel. Une session conserve son pair de transport ; fermer l'appel RTC laisse ce pair disponible. Affectez un `RtcSessionConfig::datagramChannel` distinct et convenu à chaque appel RTC simultané sur un même pair, car son gestionnaire de datagrammes est exclusif par canal.

Les rappels doivent se terminer rapidement et ne devraient pas lever d'exception. Les événements de session s'exécutent normalement sur le thread du moteur de transport ; un changement d'état local peut s'exécuter sur le thread appelant. Les changements de débit vidéo s'exécutent sur le thread d'envoi. Transférez les actions d'interface au thread graphique de l'application.

Sérialisez démarrage, arrêt, destruction et remplacement de capture sur un thread de contrôle externe. Arrêtez le rappel audio de l'hôte avant son pipeline. N'arrêtez et ne détruisez pas un pipeline ou une source de capture depuis son propre rappel : l'arrêt attend la fin des threads de traitement. Fermez l'appel, arrêtez les pipelines, libérez les ressources de capture puis les objets conservés selon le cycle de vie de l'hôte.

## État des médias et diagnostic {#state}

`AudioPipeline::setMuted` contrôle la transmission du microphone local. `RtcSession::setLocalMediaState` informe l'application distante de l'état du microphone et de la caméra ; cette information n'arrête pas elle-même la capture. Écoutez `onRemoteMediaState` pour actualiser l'interface distante.

Utilisez `RtcSession::stats()` pour les pertes, paquets malformés, images abandonnées, débit vidéo cible et métriques du lien. Les médias ne sont pas retransmis. L'audio utilise un tampon de gigue et la compensation des pertes/PLC ou FEC selon le codec ; la vidéo demande des images clés après rupture de sa chaîne de références. La fragmentation suit la capacité actuelle des datagrammes du pair. Consultez le [diagnostic](doc:reference#diagnose).

## Explorer le parcours normal d'un appel {#lifecycle-map}

Sélectionnez un nœud pour voir son rôle et ouvrir le guide correspondant. Le graphe démarre en mode lecture afin que le défilement continue de déplacer la page. Utilisez **Explorer le graphe** pour déplacer/zoomer, ou **Vue textuelle : nœuds et connexions** pour lire et filtrer les mêmes relations. Il s'agit du parcours normal ; une erreur peut fermer une session avant l'état `Connected`.

```graph
{"id":"call-lifecycle","title":"Du pair connecté à l'appel fermé","nodes":[{"id":"peer","title":"Pair connecté","description":"Fournir un pair CyTransport authentifié. Le répondant a enregistré kProtocolId avant l'écoute.","x":0,"y":0,"outputs":[{"id":"next","label":"Suite","type":"exec"}],"link":"doc:sessions#negotiate"},{"id":"session","title":"Créer l'offre / réponse","description":"Vérifier le résultat de création et conserver la session RTC.","x":290,"y":0,"inputs":[{"id":"in","label":"Entrée","type":"exec"}],"outputs":[{"id":"next","label":"Suite","type":"exec"}],"link":"doc:sessions#negotiate"},{"id":"attach","title":"Attacher les gestionnaires","description":"Conserver les pipelines audio/vidéo et les attacher avant de lancer la négociation.","x":580,"y":0,"inputs":[{"id":"in","label":"Entrée","type":"exec"}],"outputs":[{"id":"next","label":"Suite","type":"exec"}],"link":"doc:audio#configure"},{"id":"start","title":"Démarrer threads et session","description":"Vérifier les démarrages. La session passe de New à Negotiating.","x":580,"y":210,"inputs":[{"id":"in","label":"Entrée","type":"exec"}],"outputs":[{"id":"next","label":"Suite","type":"exec"}],"link":"doc:sessions#negotiate"},{"id":"connected","title":"Connected","description":"Des médias compatibles ont été négociés. Fournir l'audio/les images de l'hôte et suivre les compteurs.","x":290,"y":210,"inputs":[{"id":"in","label":"Entrée","type":"exec"}],"outputs":[{"id":"next","label":"Suite","type":"exec"}],"link":"doc:audio#callback"},{"id":"closed","title":"Fermer, puis arrêter","description":"Arrêter les rappels hôtes et libérer la capture dans l'ordre de la plateforme ; fermer et arrêter sur un thread de contrôle.","x":0,"y":210,"inputs":[{"id":"in","label":"Entrée","type":"exec"}],"link":"doc:sessions#lifetime"}],"links":[{"from":["peer","next"],"to":["session","in"]},{"from":["session","next"],"to":["attach","in"]},{"from":["attach","next"],"to":["start","in"]},{"from":["start","next"],"to":["connected","in"]},{"from":["connected","next"],"to":["closed","in"]}]}
```
