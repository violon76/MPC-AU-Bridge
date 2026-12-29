---
title: "AU Bridge, mode d'emploi"
subtitle: "Version 0.5.0 bêta, pour MPC Live III (seul modèle testé)"
---

# 1. À quoi sert AU Bridge

AU Bridge joue des instruments **Audio Unit hébergés sur un Mac** depuis une **MPC**. Une app Mac charge l'instrument ; un plugin MPC, ajouté sur une piste, lui envoie le MIDI et les mouvements de potards par le réseau, et rejoue l'audio qui revient. Le son de l'instrument peut ensuite être enregistré sur la MPC.

Trois éléments :

- **Le plugin MPC** (`Rafi - VST - AU Bridge`), à copier dans `VST2 Plugins`.
- **L'app Mac** « AU Bridge », qui analyse les Audio Units du Mac et les héberge.
- **L'add-in USB** (facultatif, `usbnet`), qui permet une liaison réseau par câble USB-C, donc une latence faible.

# 2. Avertissement

Logiciel **bêta**, testé sur une MPC Live III (MPC OS 3.11) et un Mac Apple silicon, quelques heures en tout. Il est fourni sans garantie. **L'auteur ne peut être tenu responsable d'aucun dommage, perte de données, plantage ou autre conséquence.** En l'installant, vous le faites en connaissance de cause. Sauvegardez la MPC et vos projets avant toute installation. Le texte complet est dans le fichier `README` du dépôt GitHub.

Points à connaître :

- L'add-in USB modifie la configuration USB de la MPC en cours de fonctionnement et exécute un script en administrateur (root).
- L'app Mac n'est pas notarisée par Apple.
- L'app Mac accepte des connexions du réseau local, sans mot de passe : à utiliser sur un réseau de confiance.
- Chaque Audio Unit a sa propre licence.

# 3. Prérequis

- MPC avec **External Plugin Support** activé : Preferences, Enhancements (Beta), Enable Enhancements et External Plugin Support (MPC OS 3.10.1 ou plus).
- Mac Apple silicon, Audio Units **instruments** (pas d'effets, pas de VST3).
- Un réseau entre le Mac et la MPC : Wi-Fi, ou câble USB-C avec l'add-in.

# 4. Installation

## 4.1 L'app Mac

1. Compilez-la (outils en ligne de commande Xcode installés) : ouvrez le Terminal dans le dossier `mac` du dépôt et tapez `./build.sh`, puis `open "AU Bridge.app"`. Une app compilée sur votre Mac s'ouvre normalement.
2. Pour une copie téléchargée, macOS la bloque (app non notarisée). Tapez dans le Terminal : `xattr -dr com.apple.quarantine "AU Bridge.app"` puis, dans le Finder, clic droit sur l'app, **Ouvrir**.
3. Au premier lancement, autorisez les connexions entrantes et l'accès au réseau local.

## 4.2 Le plugin sur la MPC

1. Décompressez le zip du plugin.
2. **Déchargez le plugin** s'il est chargé dans un projet : ne remplacez jamais les fichiers d'un plugin chargé.
3. Copiez le dossier `Rafi - VST - AU Bridge` dans `VST2 Plugins` sur le disque de la MPC.
4. Redémarrez la MPC ou actualisez la liste des plugins.

## 4.3 L'add-in USB (facultatif)

Sans lui, la liaison se fait en Wi-Fi (voir §9 pour les limites). L'add-in crée une interface réseau sur le port USB-C de la MPC.

1. Il faut un **chargeur d'add-ins** qui précharge les fichiers `.so` de `/data/mpc-addins/<nom>/` (nous avons utilisé « Addin Restore »). Sans chargeur, l'add-in ne fait rien.
2. Par SSH (utilisateur root), copiez `usbnet.so` et `usbnet.sh` dans `/data/mpc-addins/usbnet/`.
3. Redémarrez la MPC. Environ 2 minutes après le démarrage, la MPC reçoit l'adresse `169.254.7.100` et le Mac voit une interface réseau supplémentaire.
4. **Désactiver** : créez le fichier `/data/mpc-addins/usbnet/DISABLE`. **Supprimer** : effacez le dossier `/data/mpc-addins/usbnet`. Le journal est dans `/tmp/usbnet.log`.

# 5. Premier lancement

1. Lancez l'app Mac. La fenêtre indique « WAITING FOR AN MPC » tant qu'aucune MPC n'est connectée.
2. Sur la MPC, ajoutez le plugin **AU Bridge** sur une piste instrument. Il trouve le Mac tout seul (message de diffusion sur le réseau). Si ce n'est pas le cas, écrivez l'adresse IP du Mac dans le fichier `Content/bridge-host.txt` du dossier du plugin.
3. Sur la page **SOUND**, une bannière indique l'état de la liaison :
    - **USB LINK**, faible latence : un buffer de 6 à 16 ms convient.
    - **WI-FI : PLUG THE USB-C CABLE** : liaison Wi-Fi ; si le câble USB-C est branché et l'add-in installé, le plugin bascule seul en USB.
    - **NO MAC APP FOUND** : l'app Mac n'est pas lancée ou n'est pas atteignable.
4. Choisissez un instrument (§6), il se charge sur le Mac et sa fenêtre s'y ouvre.

# 6. Le plugin sur la MPC

Les pages sont sur les touches de fonction : **SOUND**, **PRESETS**, **PARAMS 1 à 4**, **LINK**.

## 6.1 SOUND : choisir l'instrument

- La liste affiche 8 instruments par page, avec leur marque. Touchez une ligne pour la sélectionner. **LOAD** (ou la **Q-Link 14**) charge l'instrument sélectionné.
- L'**étoile** à gauche d'une ligne la met en favori. **FAVS ONLY** n'affiche que les favoris.
- **RESCAN** relit la liste des Audio Units du Mac. **UNLOAD** décharge l'instrument.
- Les flèches en bas à droite changent de page.
- La **Q-Link 13** (et la molette, voir §9) fait défiler la sélection.
- **OPEN ON MAC** ouvre la fenêtre de l'instrument sur le Mac.
- La **loupe** ouvre le clavier de recherche (§7).

## 6.2 PRESETS

- Liste des presets de l'instrument chargé, 8 par page. Toucher une ligne charge le preset. Étoiles et FAVS ONLY comme sur SOUND.
- Vos propres presets (§8) sont en tête de liste, marqués d'une étoile « \* » devant le nom.
- La loupe ouvre la recherche, la **disquette** ouvre la saisie du nom d'un nouveau preset.
- **SYNC KNOBS FROM MAC** relit les valeurs des potards depuis l'instrument.

## 6.3 PARAMS 1 à 4

64 paramètres de l'instrument, par pages de 16 (4 x 4). Les 16 Q-Links suivent la page affichée. Les noms et valeurs viennent de l'Audio Unit et sont tronqués à 31 caractères. Certains instruments exposent peu ou pas de paramètres.

## 6.4 LINK

Réglage du **Buffer** (6 à 192 ms), sortie audio, diagnostics (paquets, retards, pertes, charge de rendu).

- Le buffer est la latence que vous acceptez. Plus il est bas, plus le réseau doit être régulier. En USB, 6 ms a fonctionné lors de nos essais. En Wi-Fi, il a fallu 64 ms ou plus.

# 7. Recherche et tri

1. Touchez la **loupe** sur SOUND (recherche d'instruments) ou sur PRESETS (recherche de presets). Un clavier à l'écran remplace la liste.
2. Tapez les mots : lettres, chiffres, ESPACE, DELETE (une lettre), CLEAR (tout). Tous les mots doivent figurer dans le nom (et dans la marque pour les instruments). Le nombre de résultats s'affiche en haut.
3. En bas du clavier, choisissez le **tri** : instruments par nom, marque ou favoris d'abord ; presets dans l'ordre d'origine, par nom ou favoris d'abord.
4. **DONE** referme le clavier et affiche la liste filtrée. L'en-tête de SOUND et de PRESETS rappelle la recherche active.

# 8. Vos propres presets

Un preset utilisateur est l'état complet de l'instrument à un instant donné.

- **Depuis la MPC** : sur PRESETS, touchez la **disquette**, tapez le nom, touchez **SAVE PRESET**.
- **Depuis le Mac** : dans l'app, bouton **Save preset...**, saisissez le nom.
- Ils sont enregistrés sur le Mac, dans `~/Library/Application Support/AU Bridge/Presets/<instrument>/`, et apparaissent dans la liste de l'instrument des deux côtés, en tête, marqués « \* ».
- Ils ne sont **pas** dans le projet MPC : un autre Mac ne les retrouverait pas. Le bouton **Presets folder** de l'app ouvre le dossier ; supprimer un fichier supprime le preset.
- Certains Audio Units rechargent mal leur état. Testez avec chaque instrument.

# 9. L'app Mac

- **Liste des instruments** avec recherche, tri (nom, marque, favoris d'abord), **Favourites only**, étoiles cliquables (les mêmes favoris que sur la MPC), bouton **Rescan**.
- **Charger depuis le Mac** : sélectionnez un instrument, choisissez la MPC dans la liste déroulante, double-clic sur la ligne ou **Load on this MPC**. Le plugin MPC reçoit l'instrument, ses presets et ses paramètres.
- **Show window** ouvre la fenêtre de l'instrument. Options : ouverture automatique de cette fenêtre, et taille de la fenêtre (adaptée à l'écran, 150 % à 50 %).
- La pastille en haut indique le type de liaison (USB ou Wi-Fi). Le journal en bas affiche les chargements et les erreurs.
- Fermer la fenêtre ne quitte pas l'app ; quittez avec la commande **Quitter** (Cmd+Q).

# 10. Enregistrer le son

Sur la MPC, enregistrez comme n'importe quelle piste instrument (bounce ou nouvelle piste audio avec la piste instrument en entrée, en temps réel). **Le plugin ne déclare pas sa latence à la MPC** : l'enregistrement n'est pas compensé du retard dû au réseau et au buffer. Il peut être décalé d'une valeur proche du buffer réglé.

# 11. Limites connues

- **Molette :** elle ne modifie les listes **qu'après un toucher** sur la case de sélection (SELECT) ; le focus automatique n'a pas pu être reproduit. Les Q-Links fonctionnent sans toucher.
- Latence = buffer + réseau : ce n'est pas un remplaçant d'un instrument local pour jouer en direct.
- Wi-Fi : craquements possibles sous 64 ms de buffer.
- Instruments Audio Unit uniquement ; un instrument par instance du plugin ; pas d'effets, pas de VST3.
- Testé uniquement sur Live III. Les versions 32 bits (Gen1) sont dans le zip mais jamais essayées ; l'add-in USB n'est pas porté pour elles.
- Textes de l'écran en anglais.

# 12. Dépannage

| Symptôme | Piste |
|---|---|
| « NO MAC APP FOUND » | App Mac non lancée, réseau différent, pare-feu. Écrire l'IP du Mac dans `Content/bridge-host.txt`. |
| Bannière « WI-FI » alors que le câble est branché | Add-in non installé, chargeur d'add-ins absent, ou MPC démarrée depuis moins de 2 minutes. Voir `/tmp/usbnet.log`. |
| Craquements, coupures | Augmenter le Buffer (page LINK). Préférer l'USB. |
| L'instrument ne se charge pas | Voir le journal de l'app Mac. Certains instruments demandent une autorisation propre sur le Mac. |
| Le plugin ne se met pas à jour | Il était chargé : déchargez-le, remplacez le dossier, rechargez. |
| App Mac refusée par macOS | `xattr -dr com.apple.quarantine "AU Bridge.app"`, puis clic droit, Ouvrir. |
| Plantage de l'app Mac | Notez l'instrument concerné et signalez-le (rapports dans `~/Library/Logs/DiagnosticReports`). |
