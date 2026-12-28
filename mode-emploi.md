# Mini-mineur — mode d'emploi

Firmware pour la deuxième boule SpotPear ESP32-S3 1,28" (tactile + batterie) : minage Bitcoin « loterie », horloge, météo, mode nuit et réveil.

## Installer

1. Branche la boule à l'ordinateur en gardant le bouton BOOT appuyé.
2. Dans Chrome, ouvre `https://espressif.github.io/esptool-js/`, clique sur Connect et choisis le port de la boule.
3. Adresse **0x0**, fichier **mini-mineur-complet.bin**, puis Program. Le firmware d'origine de cette boule est remplacé.
4. Débranche et rebranche la boule.

## Mettre à jour par le Wi-Fi (version 1.4.0 et suivantes)

1. Ouvre la page de réglages (QR code de la boule).
2. Tout en bas, partie **Mise à jour** : choisis **mini-mineur-mise-a-jour.bin**, puis « Installer la mise à jour ».
3. L'écran de la boule affiche « Mise à jour … % », puis elle redémarre seule sur la nouvelle version. Les réglages sont gardés, et la page reste ouverte avec le même code.

La boule refuse un fichier qui n'est pas un firmware du mini-mineur, ou qui est incomplet. Si la nouvelle version ne retrouve pas le Wi-Fi dans les 5 minutes, la boule revient d'elle-même à l'ancienne. La version installée est affichée dans la page et dans `/status` (`version`, `slot`).

## Passer à la version 1.4.0 par USB (une seule fois, réglages gardés)

Deux envois séparés, **une seule ligne à la fois** dans esptool-js :
1. **1-adresse-0x0-demarrage.bin** à l'adresse **0x0** (programme de démarrage et nouvelle table, qui prépare la mise à jour par Wi-Fi).
2. **2-adresse-0x10000-mineur.bin** à l'adresse **0x10000**.
Puis Disconnect, débranche et rebranche. Ne flashe plus l'ancien fichier de table à 0x8000.

## Secours par USB

Si la boule ne démarre plus : **mini-mineur-complet.bin** à l'adresse **0x0**. Il remet tout à neuf, efface les réglages, et la boule repart sur l'assistant de premier démarrage (adresse Bitcoin, Wi-Fi et ville à remplir à nouveau). Après une mise à jour par Wi-Fi, n'envoie plus le fichier de mise à jour par USB à 0x10000 : la boule peut tourner sur son autre emplacement, et l'envoi n'aurait aucun effet.

## Premier démarrage

La boule affiche « Réglages » avec un nom de Wi-Fi (`MiniMineur-XXXX`) et un mot de passe.

1. Avec ton téléphone, rejoins ce Wi-Fi. La page de réglages s'ouvre seule, sinon va sur `192.168.4.1`.
2. Remplis le Wi-Fi de la maison, **ton adresse Bitcoin**, la ville pour la météo et le réveil. Dans « Écran et son », les curseurs règlent la luminosité de jour, de nuit et le volume du réveil : la boule change de luminosité en direct, et « Écouter le réveil » le fait sonner quelques secondes.
3. Touche Enregistrer : la boule redémarre et commence à miner. Plus tard, elle ne redémarre que si tu changes le Wi-Fi ou le minage ; le reste s'applique tout de suite.

## Au quotidien

- **Balayer vers la gauche** : fait défiler les pages en boucle — vitesse, heure, réveil, lumière et son, réglages. Vers la droite : retour en arrière. La page suivante glisse depuis le côté, et cinq petits points en bas montrent où tu es pendant 2 secondes.
- **Page Lumière et son** : deux barres. Fais glisser le doigt vers le haut ou le bas sur la barre de gauche pour la lumière (celle du jour le jour, celle de la nuit la nuit), sur celle de droite pour le volume du réveil ; une touche sur une barre met directement le niveau à cet endroit. La lumière change en direct, le réveil joue un court extrait au volume choisi. C'est enregistré dès que tu lèves le doigt. Tout en bas de la barre du son, « Muet » veut dire volume zéro.
- **Une touche** : passe de la vitesse à l'heure, et inversement (après une demi-seconde d'attente, au cas où deux autres touches suivraient).
- **Page Réglages** : un QR code. Scanne-le avec l'appareil photo du téléphone : la page de réglages s'ouvre directement, sans taper de code. Si la boule n'a pas le Wi-Fi de la maison, le QR code fait rejoindre son propre Wi-Fi ; ouvre ensuite 192.168.4.1. La boule revient à la vitesse au bout d'une minute.
- **Trois touches rapides**, ou la page Réveil du carrousel : réglage du réveil. Fais glisser les heures (à gauche) ou les minutes (à droite) vers le haut ou le bas, comme sur l'iPhone. Le bouton du bas l'active ou le désactive. L'heure est enregistrée quand tu quittes la page par un balayage, avec trois nouvelles touches, ou seule après 6 secondes sans toucher, et la boule la confirme. La nuit, cet écran passe en noir et cuivre.
- **Appui long (2 s)** : la boule affiche son adresse sur le réseau de la maison et un code à 4 chiffres. Tu modifies les réglages depuis le téléphone, sur le Wi-Fi de la maison, avec ce code. Cinq codes faux bloquent la page une minute.
- **Horloge** : la ville et sa météo, l'heure, la date, et une petite cloche avec l'heure du réveil quand il est activé.
- **Écran de minage** : en haut, le numéro du dernier bloc Bitcoin connu, puis l'heure ; au centre, la vitesse en kH/s. Chaque carré qui tombe est un calcul qui passe le premier filtre. Quand un calcul est particulièrement bon (difficulté 0,0003 ou plus, quelques-uns par minute), son carré clignote en haut puis tombe en orange. Le pool, lui, ne compte que les partages de difficulté 1 ou plus (public-pool.io impose ce minimum) : environ un toutes les 4 heures à 300 kH/s. La boule les envoie automatiquement. La pile du bas mesure le temps depuis le dernier bloc du réseau Bitcoin : vide juste après un bloc, pleine au bout de 10 minutes (la durée moyenne d'un bloc), et elle se vide au bloc suivant. Les carrés orange sont ces bons calculs, les carrés clairs complètent pour suivre le temps. Elle monte doucement : un carré toutes les 7 secondes environ. Si le bloc tarde, la pile reste pleine. À chaque nouveau bloc, toute la pile clignote trois fois en blanc puis tombe hors de l'écran, et elle repart de zéro. La boule repère les blocs grâce au numéro de bloc que le pool envoie avec chaque travail, même si la connexion vient de se couper. Toutes les 3 minutes, elle vérifie aussi le dernier bloc sur mempool.space, pour rattraper un bloc manqué. Au démarrage, mempool.space lui donne l'heure du bloc en cours, pour être tout de suite à la bonne hauteur. Pour vérifier : `/status` donne `block_height` (dernier bloc connu), `block_age_s` (secondes depuis ce bloc), `blocks_seen` (blocs vus depuis l'allumage) et `pile` / `pile_target` (carrés affichés / carrés attendus).
- **Nuit** (22 h 30 – 6 h 30 par défaut) : fond noir, seulement l'heure en cuivre, lumière basse. Un toucher affiche l'horloge 10 secondes, plus lumineuse. Après un démarrage, l'écran de jour reste 20 secondes avant de passer en mode nuit.
- **Réveil** (désactivé par défaut) : la lumière monte doucement pendant les minutes choisies avant l'heure, les carrés remplissent la boule, puis une mélodie douce dont le volume monte. Le premier toucher l'arrête ; sinon elle s'arrête seule après 30 minutes. Toucher pendant le lever de jour annule le réveil du jour. Les jours (semaine, week-end, tous les jours) se choisissent sur la page de réglages.
- **Si le Wi-Fi de la maison disparaît** plus d'une minute et demie d'affilée, la boule ouvre son propre Wi-Fi de réglages, puis le referme une minute après le retour du Wi-Fi de la maison. La nuit, elle garde l'écran de nuit pendant ce temps.
- **Si les molettes tournent à l'envers** ou si les heures et les minutes sont échangées, change le sens du tactile dans la partie « Avancé » de la page de réglages.

## Le pool

Par défaut : `public-pool.io`, port 3333, un pool « solo ». Si la boule trouvait un bloc entier, la récompense irait à ton adresse. Les chances sont infimes : c'est une loterie pour le plaisir.

La connexion au pool est en Stratum V1, non chiffré, comme tous les petits mineurs de ce type. Le seul risque est qu'on détourne la puissance de calcul de la boule, ce qui n'a aucune valeur à cette échelle.

## Home Assistant

La boule publie son état en JSON sur `http://ADRESSE-DE-LA-BOULE/status` (vitesse, partages, meilleur partage, pool connecté). Exemple de capteur :

```yaml
rest:
  - resource: http://192.168.1.57/status
    scan_interval: 60
    sensor:
      - name: Mini-mineur vitesse
        value_template: "{{ value_json.hashrate_khs }}"
        unit_of_measurement: "kH/s"
      - name: Mini-mineur partages
        value_template: "{{ value_json.accepted }}"
```

Donne une adresse IP fixe à la boule dans la Freebox pour que l'adresse ne change pas.

## L'optimisation du calcul

Le cœur reprend la méthode de NerdMiner 1.8 : la puce SHA de l'ESP32-S3 fait le travail sur un cœur, et le calcul logiciel tourne en plus sur l'autre cœur.

Ajout dans ce firmware : les 6 mots toujours nuls de chaque bloc ne sont écrits qu'une fois par lot, au lieu de deux fois par essai. Cela fait 28 écritures de registres par essai au lieu de 40. Au démarrage, un auto-test compare la puce au calcul logiciel. Ensuite, chaque résultat de la puce est revérifié par le logiciel avant d'être envoyé. Au moindre désaccord, la boule repasse seule en écriture complète. Le gain réel n'est pas encore mesuré sur la boule ; l'état est visible dans `/status` (`fast_registers`).

## Ce qui est vérifié, et ce qui ne l'est pas encore

Vérifié sur ordinateur et dans un émulateur ESP32-S3 :

- le calcul, comparé aux blocs Bitcoin 0 et 1 et à 3 millions d'essais ;
- la construction des blocs, comparée à 40 cas générés indépendamment ;
- le minage de bout en bout face à un faux pool : 442 partages envoyés, 442 valides ;
- les gestes : touche simple, double et triple, appui long, glisser lent et geste rapide ;
- la pile : elle suit le temps du bloc à 2 carrés près, avec beaucoup ou très peu de partages ;
- la mise à jour par Wi-Fi, dans l'émulateur : mauvais code refusé, fichier quelconque refusé, fichier tronqué refusé sans toucher à la version en place, vrai fichier installé en 4 à 8 secondes, redémarrage sur l'autre emplacement, nouvelle version gardée, même code de réglages après le redémarrage ;
- les blocs : 7 blocs sur 7 repérés dans l'émulateur, dont 3 arrivés pendant une coupure avec le pool ; le numéro de bloc est lu sur un vrai travail de public-pool.io ;
- une relecture complète du code par une autre session de Claude, dont les remarques sont corrigées ;
- la page de réglages : code, blocage, enregistrement après redémarrage, texte piégé neutralisé ;
- le dessin des écrans.

À vérifier sur la vraie boule : l'orientation et les couleurs de l'écran, le sens du tactile, le son, la luminosité et la batterie, la vitesse réelle et le mode optimisé.

## Sources

Le dossier `sources` se compile avec ESP-IDF 5.5 (`idf.py build`). Les tests sur ordinateur sont dans `sources/test`.

Crédits : méthode de calcul inspirée de NerdMiner v2 (GPL-3.0), générateur de QR code de Project Nayuki (MIT), pilote d'écran GC9A01 et séquence du codec ES8311 d'Espressif (Apache-2.0), police Rubik (SIL Open Font License).
