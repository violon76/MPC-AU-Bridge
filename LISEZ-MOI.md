# AU Bridge (bêta)

Jouer des **instruments Audio Unit hébergés sur un Mac** depuis une **MPC Akai** (testé sur Live III). Une petite app Mac héberge l'AU ; un plugin MPC lui envoie le MIDI et les mouvements de potards par le réseau et rejoue l'audio renvoyé. Version 0.5.3 bêta (app Mac 0.5.4). **Nécessite l'app Mac, à télécharger sur la page Releases de ce dépôt** (le plugin MPC seul ne fait rien). Nouveau depuis 0.5.0 : Live III et XL, lien USB, changement de preset par MIDI CC pour les instruments qui ne publient pas leurs presets, défilement des Q-Links ralenti, liste qui suit l'instrument chargé depuis le Mac.

English version: [README.md](README.md)

Mode d'emploi complet : [docs/MODE-D-EMPLOI-AU-Bridge.pdf](docs/MODE-D-EMPLOI-AU-Bridge.pdf)

![AU Bridge sur la MPC : liste des instruments avec recherche, étoiles et presets (aperçu dessiné, noms d'instruments inventés)](docs/screenshot.png)

## Ce que ça fait

Sans passer par le mode Controller, les instruments de votre Mac apparaissent **dans la MPC** comme un plugin ordinaire sur une piste :

- **Paramètres :** les paramètres de l'Audio Unit sont sur les pages PARAMS (4 pages de 16 boutons, 4 Q-Links par colonne) et se modifient aux Q-Links ou sur l'écran tactile, comme en mode Controller. Les noms et valeurs viennent de l'Audio Unit.
- **Recherche et favoris des deux côtés :** la liste des instruments (recherche au clavier à l'écran, tri, étoiles, « favoris seulement ») existe sur l'écran de la MPC et dans l'app Mac, et les favoris sont partagés.
- **Presets :** vous pouvez **enregistrer vos propres presets** (l'état complet de l'instrument) depuis la MPC ou depuis l'app Mac ; ils apparaissent en tête de la liste des presets des deux côtés, repérés par « * ».
- **Les presets d'origine de l'Audio Unit** s'affichent dans la page PRESETS **seulement si le fabricant les expose au système** ; beaucoup ne le font pas. Dans ce cas, choisissez le preset sur le Mac, dans la fenêtre du plugin (« Show window » dans l'app Mac), puis enregistrez-le comme « vos propres presets » pour le rappeler ensuite depuis la MPC.
- Avec un **câble USB-C** (et l'add-in ci-dessous), la latence est de quelques ms ; en Wi-Fi elle dépend de la qualité du réseau : lors de nos essais, il a fallu 64 ms, ce qui est nettement audible en jouant (un meilleur réseau peut permettre moins ; non mesuré).

> **LOGICIEL BÊTA. À utiliser à vos risques.** Lisez « Risques » et « Limites » avant toute installation. Sauvegardez la MPC d'abord.
>
> **Avertissement.** Ce projet installe un plugin sur votre MPC, un add-in qui modifie la configuration USB de la MPC en cours de fonctionnement et exécute un script en root, et une app Mac non signée et non notarisée. Il est fourni « en l'état », sans garantie d'aucune sorte (voir la licence GPL-3.0-or-later, articles 15 et 16). **L'auteur ne peut être tenu responsable d'aucun dommage, perte de données, plantage, corruption d'un disque ou d'un projet, perte de garantie ou de support, ni d'aucune autre conséquence de son utilisation.** Vous êtes responsable de vos sauvegardes et de ce que vous installez. **En installant ou en utilisant une partie de ce projet, vous reconnaissez le faire en connaissance de cause, avoir lu ces avertissements et en accepter les risques ; l'auteur ne peut être tenu responsable.** C'est un projet personnel indépendant, sans lien avec Akai Professional, inMusic, Apple ou un éditeur d'Audio Units, qui ne le soutiennent pas ; leurs noms servent seulement à indiquer ce avec quoi le logiciel fonctionne. Ne demandez pas de support à Akai ou inMusic pour ce logiciel.

## Démarrage rapide : jouer un Audio Unit du Mac sur la MPC en USB

1. **Mac :** téléchargez l'app AU Bridge sur la [page Releases](https://github.com/violon76/MPC-AU-Bridge/releases) et ouvrez-la (voir « Installer l'app Mac » ; pas de compilation nécessaire). Laissez-la ouverte pendant que vous jouez.
2. **MPC :** copiez le dossier `Rafi - VST - AU Bridge` dans `VST2 Plugins` (voir « Installer le plugin sur la MPC »), et installez l'add-in USB `usbnet` (voir « Add-in réseau USB » ; il faut un chargeur d'add-ins). Redémarrez la MPC et attendez environ deux minutes que le réseau USB démarre.
3. **Câble :** reliez le port USB-C de la MPC au Mac. Le Mac affiche seul une nouvelle interface réseau, sans réglage.
4. **MPC :** ajoutez « AU Bridge » sur une piste d'instrument. La page SOUND affiche « USB LINK » quand l'app Mac est trouvée (sinon elle passe en Wi-Fi).
5. **Choisir l'instrument :** sélectionnez-le dans la liste (loupe = recherche, étoile = favori), puis **LOAD** (Q-Link 9). L'Audio Unit se charge sur le Mac, ses presets apparaissent sur la page PRESETS et ses paramètres sur les pages PARAMS.
6. **Jouez** depuis les pads ou le clavier de la MPC. Sur la page LINK, réglez **Buffer** : 6 à 32 ms suffisent en USB (pas de latence audible lors de nos essais) ; en Wi-Fi, 64 ms ou plus (lors de nos essais ; délai nettement audible en jouant ; un réseau plus calme ou plus proche peut permettre un buffer plus bas).
7. Enregistrez le projet MPC comme d'habitude : le plugin retient l'instrument et son état ; l'app Mac le recharge à l'ouverture du projet.

Sans câble USB, cela fonctionne en Wi-Fi (étapes 1, 2 sans l'add-in, 4 à 7), avec plus de latence.

## Principe

- Le plugin est l'horloge. Chaque bloc audio est découpé en tranches de 128 échantillons au plus ; chaque tranche est une requête UDP (MIDI, potards, tempo). Le Mac calcule et renvoie de l'audio stéréo.
- Le plugin rejoue ce qui est revenu il y a « Buffer » ms (6 à 192 ms). Le buffer est la latence acceptée : plus il est bas, plus le réseau doit être régulier.
- L'app Mac s'annonce par un message UDP (port 47601) ; contrôle et audio passent par le port 47600. Si la détection échoue, mettre l'adresse IP du Mac dans `Content/bridge-host.txt` (dossier du plugin).
- Presets, favoris (étoiles), recherche et tri sont disponibles sur l'écran de la MPC (la loupe ouvre un clavier à l'écran par-dessus la liste, DONE le referme) ; l'app Mac a la même liste et peut aussi charger un instrument sur la MPC.
- **Vos propres presets :** enregistrez le son actuel de n'importe quel instrument sous un nom, depuis l'app Mac (« Save preset... ») ou depuis la MPC (nom tapé au clavier à l'écran, puis SAVE PRESET). Ce sont des états complets de l'instrument, stockés sur le Mac dans `~/Library/Application Support/AU Bridge/Presets/`, et ils apparaissent dans la liste de presets de l'instrument des deux côtés, marqués « * ». Utile pour les Audio Units dont les presets propres ne sont pas accessibles. Non stockés dans le projet MPC : ils restent sur ce Mac.

## Prérequis

- MPC avec **External Plugin Support** activé (MPC OS 3.10.1 ou plus ; voir le [SDK Akai](https://github.com/inmusic-software/mpc-plugin-builder-sdk)). Testé sur **MPC Live III** (0.5.0) et **MPC XL** (0.5.1), toutes deux sous MPC OS 3.11. Non testé sur les autres modèles (One, Gen1...). Le zip contient une version 32 bits pour les modèles Gen1 (MPC X, Live, Live II, One, Key, Force) ; elle compile mais **n'a jamais tourné sur une vraie MPC Gen1**, et l'add-in USB ci-dessous n'est pas porté pour elles (utiliser le Wi-Fi avec un buffer de 64 ms ou plus). Les retours de propriétaires Gen1 sont bienvenus.
- Un Mac Apple silicon (testé uniquement en arm64). Instruments **Audio Unit** seulement (pas d'effets, pas de VST3).
- Un réseau entre les deux. **Le Wi-Fi fonctionne mais demande un grand buffer (64 ms ou plus dans nos essais, craquements à 32-48 ms).** Un **câble USB-C** donne une liaison réseau de quelques ms (buffer de 6 ms OK dans nos essais), mais il faut l'add-in ci-dessous.

**MPC XL :** fonctionne comme sur la Live III, add-in USB compris (les 16 Q-Links de l'XL sont alignés ; les quatre premiers potards forment la première colonne de Q-Links : SELECT = potard 1, LOAD = potard 2). En USB, le réseau de l'XL utilise des adresses 192.168.155.x (l'app Mac et le plugin les reconnaissent comme un lien filaire). Testé par un seul utilisateur sur une seule XL.

## Add-in réseau USB (nécessaire pour la faible latence)

La MPC n'expose pas d'interface réseau sur son USB-C par défaut. `usbnet/` contient un petit add-in qui en crée une (fonction NCM sur le gadget USB de la MPC, adresse 169.254.7.100/16 sur `usb0`).

- C'est une bibliothèque `LD_PRELOAD` (`usbnet.so`) chargée par l'application MPC ; elle n'agit que dans `/usr/bin/MPC` et lance `usbnet.sh` 25 s après le démarrage.
- Il faut un **chargeur d'add-ins qui précharge les `*.so` de `/data/mpc-addins/<nom>/`** (nous avons utilisé l'outil « Addin Restore », qui le fait à chaque démarrage et redémarre la MPC une fois). Sans chargeur, l'add-in ne fait rien.
- Installation (en SSH, root) : copier `usbnet.so` et `usbnet.sh` dans `/data/mpc-addins/usbnet/`. Désactiver : créer le fichier `/data/mpc-addins/usbnet/DISABLE`. Supprimer : effacer le dossier. Journal : `/tmp/usbnet.log`.
- Compilation (sans libc) : `clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -fuse-ld=lld -shared -fPIC -o usbnet.so usbnet.c`.
- Le Mac voit alors une interface réseau « MPC » en 169.254.x.x, sans réglage. Le plugin passe seul du Wi-Fi à l'USB quand il voit le Mac par le câble.
- Testé sur Live III et XL (mêmes noms sur les deux). Le nom du contrôleur USB (`fc000000.usb`) et du gadget (`standalone`) dépendent du matériel ; sur un autre modèle le script peut échouer.

## Installer le plugin sur la MPC

1. Décompresser `releases/0.5.0-beta/AU-Bridge-0.5.0-beta-mpc.zip`.
2. Copier le dossier `Rafi - VST - AU Bridge` dans `VST2 Plugins` du stockage de la MPC, **plugin déchargé** (ne jamais remplacer les fichiers d'un plugin chargé).
3. Redémarrer la MPC ou actualiser la liste, ajouter « AU Bridge » sur une piste instrument.
4. Pour recompiler, voir « Compilation ».

## Installer l'app Mac

**Téléchargez `AU-Bridge-Mac-<version>.zip` sur la [page Releases](https://github.com/violon76/MPC-AU-Bridge/releases)**, décompressez, ouvrez `AU Bridge.app` (Mac Apple silicon ; pas de version Intel). Elle doit tourner sur le Mac pour que le plugin MPC fonctionne.

L'app n'est **pas notarisée, seulement signée « ad hoc »** : Gatekeeper bloque une copie téléchargée.

- Le plus simple : la compiler soi-même (ci-dessous) ; une app compilée localement s'ouvre normalement.
- Pour une copie téléchargée : `xattr -dr com.apple.quarantine "AU Bridge.app"`, puis clic droit, Ouvrir. Autoriser les connexions entrantes et l'accès au réseau local quand macOS le demande.
- Elle analyse les Audio Units du Mac au lancement. Son état est dans `~/Library/Application Support/AU Bridge/`.

Compilation (outils en ligne de commande Xcode) : `cd mac && ./build.sh` puis `open "AU Bridge.app"`.

## Compiler le plugin

Il faut le [SDK de plugins MPC](https://github.com/inmusic-software/mpc-plugin-builder-sdk) et Python 3.

1. Créer un projet « AU Bridge » dans `plugins/` du SDK ; y copier `plugin/src/*`, `plugin/plugin.json`, `plugin/Content/`.
2. Appliquer `patches/sdk-dynamic-param-names.patch` au SDK (`git apply`) : il ajoute une méthode virtuelle optionnelle `dynamicName()`. **Le plugin ne compile pas sans ce correctif.**
3. Compiler une fois avec la variable d'environnement `AUBRIDGE_STATIC_NAMES=1`, cible `native`, pour produire `params.json` ; lancer `plugin/tools/make_skin.py <dossier skins> <params.json>` ; compiler ensuite avec `--target all` **sans** cette variable et empaqueter avec les outils du SDK. Ne jamais définir `AUBRIDGE_STATIC_NAMES` sur la MPC.
4. `tests/bench.py` fait tourner le plugin sur PC contre `aubridge-cli` (compilé depuis `mac/main_cli.cpp`, avec un synthé de test).

## Risques

- **Bêta, peu de tests.** Testé sur une Live III, une XL et deux Mac, quelques heures en tout. Attendez-vous à des bogues.
- **L'add-in modifie la configuration USB de la MPC en cours de fonctionnement** et exécute un script en root. Ne l'installez pas si vous n'êtes pas à l'aise avec SSH et la suppression à la main. Le fichier `DISABLE` le neutralise si la MPC se comporte mal au démarrage.
- Un plugin dans l'application MPC peut la faire planter et faire perdre un travail non sauvegardé. Sauvegardez le projet.
- Remplacer les fichiers d'un plugin chargé peut faire planter la MPC. Déchargez d'abord. Sauvegardez la MPC avant toute manipulation (une corruption exFAT, sans lien établi, est survenue sur notre unité de test ; sa cause n'est pas établie).
- Certains Audio Units ont fait planter l'app Mac pendant le développement (Kontakt, GForce Matrix12, unités JUCE au changement d'instrument) ; des correctifs existent et aucun plantage n'a été vu depuis, sans garantie.
- L'app Mac accepte des connexions du réseau local sur les ports 47600 et 47601 (TCP et UDP), sans authentification. **À utiliser uniquement sur un réseau de confiance.**
- Chaque Audio Unit a sa propre licence ; certains demandent leur propre autorisation sur le Mac.

## Limites et problèmes connus

- **La molette ne modifie les listes qu'après un toucher sur la case SELECT.** Nos essais pour lui donner le focus automatiquement (comme d'autres plugins) ont échoué ; la cause est inconnue.
- La latence est le réglage Buffer (6 à 192 ms) plus le réseau : ce n'est pas un remplaçant d'un instrument local pour jouer en direct.
- Le plugin ne déclare pas sa latence à la MPC : les enregistrements ne sont pas compensés.
- Pas d'effets, pas de VST3, un instrument par instance.
- Audio stéréo, 44,1 ou 48 kHz selon la MPC.
- Les textes à l'écran sont en anglais.

## Licence

GPL-3.0-or-later (voir `LICENSE`). Fourni sans garantie.
