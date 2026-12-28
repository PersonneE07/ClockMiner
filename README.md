# ClockMiner

Mineur de Bitcoin de bureau sur une petite boule à écran rond (ESP32-S3). Il mine en solo sur
public-pool.io et sert aussi d'horloge, de météo et de réveil.

*A desk Bitcoin lottery miner on a round-screen ESP32-S3 ball, that is also a clock, a weather
display and an alarm clock. English below.*

![Écrans](ecrans.png)

## Ce qu'il fait

- **Minage** à environ **360 kH/s** : le circuit SHA-256 de l'ESP32-S3 piloté en pipeline (boucle en
  assembleur, `firmware/main/sha_hw_s3.S`), plus un calcul logiciel sur le second cœur. Au démarrage,
  chaque méthode est vérifiée contre un calcul logiciel puis mesurée, et la plus rapide est gardée. Au
  moindre résultat faux, la boule revient d'elle-même à la méthode précédente.
- **Écran** : chaque carré qui tombe est un calcul, les meilleurs clignotent en orange. En bas, une pile
  se remplit au rythme du bloc Bitcoin en cours et s'effondre à chaque nouveau bloc trouvé dans le monde.
  En haut, le numéro du dernier bloc.
- **Horloge, météo** (Open-Meteo) et **réveil** à molettes, avec lever de soleil progressif.
- **Lumière et son** réglables du doigt, mode nuit, français et anglais.
- **Réglages** par une page web : un QR code sur la boule l'ouvre sur le téléphone (code à 4 chiffres).
  Écran en direct dans la page.
- **Mise à jour par Wi-Fi**, avec retour automatique à l'ancienne version si la nouvelle ne retrouve pas
  le Wi-Fi.

C'est une loterie : en solo, la boule ne gagne que si elle trouve un bloc entier, environ une chance sur
60 milliards par an. Les partages envoyés au pool ne rapportent rien.

## Matériel

| Élément | Détail |
|---|---|
| Boule | **SpotPear ESP32-S3 1,28" ronde**, version *With-Touch-With-BAT* (écran tactile et batterie) |
| Puce | ESP32-S3 **N16R8** : 16 Mo de flash, 8 Mo de PSRAM octale |
| Écran | GC9A01 240 × 240, tactile CST816 |
| Son | codec ES8311 et haut-parleur intégrés |
| Câble | USB-C avec données, pour le premier flash |
| Réseau | Wi-Fi 2,4 GHz |

Rien à souder : tout est déjà sur la boule. Brochage utilisé : `firmware/main/board.c`.

## Installer

### Le plus simple : le fichier tout prêt

1. Télécharge **clockminer-complet.bin** dans la dernière
   [version publiée](../../releases/latest).
2. Ouvre [esptool-js](https://espressif.github.io/esptool-js/) dans Chrome ou Edge, branche la boule en
   USB, et clique sur « Connect ». Si elle n'apparaît pas, rebranche-la en maintenant le bouton BOOT.
3. Une seule ligne : le fichier à l'adresse **0x0**. Lance « Program », puis débranche et rebranche la boule.

### Premier démarrage

1. La boule crée un Wi-Fi `MiniMineur-XXXX` et affiche un QR code : scanne-le pour le rejoindre.
2. Ouvre **192.168.4.1** et remplis le Wi-Fi de la maison, **ton adresse Bitcoin**, le pool
   (public-pool.io:3333 par défaut) et la ville pour la météo.
3. La boule redémarre et se met à miner.

### Mises à jour suivantes

Sur la page de réglages, partie « Mise à jour » : choisis **clockminer-mise-a-jour.bin**. La boule
l'installe et redémarre seule, réglages gardés. Le mode d'emploi complet est dans
[mode-emploi.md](mode-emploi.md).

## Compiler soi-même

- **ESP-IDF v5.5** (testé avec la 5.5.2), cible `esp32s3`.
- Python 3 pour les scripts de tests ; Playwright en option, pour tester la page dans un navigateur.

```
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

La table de partitions (`firmware/partitions.csv`) a deux emplacements de 4 Mo pour la mise à jour par
Wi-Fi. Le retour à l'ancienne version est activé dans `sdkconfig.defaults`.

## Tester

```
firmware/test/run_tests.sh             # tout : tests sur ordinateur, compilation, émulateur QEMU
firmware/test/run_tests.sh --host-only # seulement les tests sur ordinateur
```

Le script lance les tests sur ordinateur (SHA-256, travaux stratum, pile, gestes, blocs, réveil), compile
les deux versions, puis fait tourner le firmware dans l'émulateur QEMU d'Espressif contre un faux pool
(`firmware/test/fake_pool.py`) qui vérifie chaque partage. Il contrôle aussi la page de réglages, l'écran
en direct et la mise à jour par Wi-Fi.

## English

**What it is:** firmware that turns the SpotPear ESP32-S3 1.28" round ball (touch and battery version,
ESP32-S3 N16R8) into a solo Bitcoin miner at about 360 kH/s, with a clock, weather, an alarm with
sunrise light, a web settings page opened by a QR code, a live screen view and over-the-air updates
with automatic rollback. French and English user interface.

**Install:** download `clockminer-complet.bin` from the latest release, flash it at address `0x0` with
[esptool-js](https://espressif.github.io/esptool-js/), then join the `MiniMineur-XXXX` Wi-Fi the ball
creates, open 192.168.4.1 and enter your home Wi-Fi, your Bitcoin address and the pool
(public-pool.io:3333 by default). Choose English in the language menu of the settings page.

**Build:** ESP-IDF v5.5, `cd firmware && idf.py set-target esp32s3 build`.
**Test:** `firmware/test/run_tests.sh` (host tests, both builds, QEMU run against a share-checking fake pool).

## Licences des parties reprises / third-party code

- `firmware/main/qrcodegen.*` : QR Code generator, Project Nayuki (MIT).
- `firmware/components/esp_lcd_gc9a01` : pilote d'écran Espressif (Apache 2.0).
- Police Rubik (SIL Open Font License), convertie par `firmware/tools/mkfont.py`.
- Boucle en assembleur inspirée du fork AxeHub de NerdMiner (MIT).

Le reste du code est publié sous licence MIT (fichier `LICENSE`).
