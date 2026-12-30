# ClockMiner

A desk Bitcoin lottery miner on a small round-screen ESP32-S3 ball. It mines solo on public-pool.io and
is also a clock, a weather display and an alarm clock.

*Mineur de Bitcoin de bureau sur une boule ESP32-S3 à écran rond, qui sert aussi d'horloge, de météo et
de réveil. Version française plus bas.*

![Screens](ecrans.png)

## What it does

- **Mining** at about **360 kH/s**: the ESP32-S3 SHA-256 engine driven as a pipeline (assembly loop,
  `firmware/main/sha_hw_s3.S`), plus software hashing on the second core. At start-up each method is
  checked against a software reference and timed, and the fastest one is kept. At the first wrong
  result, the ball falls back to the previous method by itself.
- **Screen**: each falling square is a hash, the best ones blink orange. At the bottom, a pile fills up
  at the pace of the current Bitcoin block and collapses at every new block found in the world. The
  latest block number is shown at the top.
- **Clock, weather** (Open-Meteo) and **alarm** set with iPhone-style wheels, with a sunrise light.
- **Light and sound** set with a finger, night mode. English by default, French as an option.
- **Settings** in a web page: a QR code on the ball opens it on your phone (4-digit code). Live view of
  the screen in the page.
- **Over-the-air updates**, with automatic rollback if the new version cannot reach the Wi-Fi.
- **Backup pool** (solo.ckpool.org by default): if the main pool stops answering, the ball switches to it,
  then goes back to the main pool as soon as it answers again.

It is a lottery: solo, the ball only wins if it finds a whole block, about one chance in 60 billion per
year. Shares sent to the pool earn nothing.

## Hardware

| Part | Detail |
|---|---|
| Ball | **SpotPear ESP32-S3 1.28" round**, *With-Touch-With-BAT* version (touch screen and battery) |
| Chip | ESP32-S3 **N16R8**: 16 MB flash, 8 MB octal PSRAM |
| Screen | GC9A01 240 × 240, CST816 touch |
| Sound | built-in ES8311 codec and speaker |
| Cable | USB-C with data, for the first flash |
| Network | 2.4 GHz Wi-Fi |

No soldering: everything is on the ball. Pins used: `firmware/main/board.c`.

## Install

### Easiest: the ready-made file

1. Download **clockminer-complet.bin** from the [latest release](../../releases/latest).
2. Open [esptool-js](https://espressif.github.io/esptool-js/) in Chrome or Edge, plug the ball in over
   USB and click "Connect". If it does not show up, plug it in again while holding the BOOT button.
3. One single row: the file at address **0x0**. Click "Program", then unplug and plug the ball back in.

### First start

1. The ball creates a `MiniMineur-XXXX` Wi-Fi and shows a QR code: scan it to join.
2. Open **192.168.4.1** and enter your home Wi-Fi, **your Bitcoin address**, the pool
   (public-pool.io:3333 by default) and the city for the weather. The ball speaks English by default;
   French is in the language menu.
3. The ball restarts and starts mining.

### Later updates

In the settings page, "Update" section: choose **clockminer-mise-a-jour.bin**. The ball installs it and
restarts by itself, settings kept. The full user guide (in French) is in [mode-emploi.md](mode-emploi.md).

## Build it yourself

- **ESP-IDF v5.5** (tested with 5.5.2), target `esp32s3`.
- Python 3 for the test scripts; Playwright optional, to test the settings page in a browser.

```
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

The partition table (`firmware/partitions.csv`) has two 4 MB slots for over-the-air updates. Rollback is
enabled in `sdkconfig.defaults`.

## Test

```
firmware/test/run_tests.sh             # everything: host tests, builds, QEMU emulator
firmware/test/run_tests.sh --host-only # host tests only
```

The script runs the host tests (SHA-256, stratum jobs, pile, gestures, blocks, alarm), builds both
versions, then runs the firmware in Espressif's QEMU emulator against a fake pool
(`firmware/test/fake_pool.py`) that checks every share. It also checks the settings page, the live
screen, the over-the-air update and the switch to the backup pool and back.

## Third-party code

- `firmware/main/qrcodegen.*`: QR Code generator, Project Nayuki (MIT).
- `firmware/components/esp_lcd_gc9a01`: Espressif display driver (Apache 2.0).
- Rubik font (SIL Open Font License), converted by `firmware/tools/mkfont.py`.
- Assembly loop inspired by the AxeHub fork of NerdMiner (MIT).

The rest of the code is released under the MIT licence (`LICENSE` file).

---

# Version française

### Ce qu'il fait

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
- **Pool de secours** (solo.ckpool.org par défaut) : si le pool principal ne répond plus, la boule bascule
  dessus, puis revient au principal dès qu'il répond.

C'est une loterie : en solo, la boule ne gagne que si elle trouve un bloc entier, environ une chance sur
60 milliards par an. Les partages envoyés au pool ne rapportent rien.

### Matériel

| Élément | Détail |
|---|---|
| Boule | **SpotPear ESP32-S3 1,28" ronde**, version *With-Touch-With-BAT* (écran tactile et batterie) |
| Puce | ESP32-S3 **N16R8** : 16 Mo de flash, 8 Mo de PSRAM octale |
| Écran | GC9A01 240 × 240, tactile CST816 |
| Son | codec ES8311 et haut-parleur intégrés |
| Câble | USB-C avec données, pour le premier flash |
| Réseau | Wi-Fi 2,4 GHz |

Rien à souder : tout est déjà sur la boule. Brochage utilisé : `firmware/main/board.c`.

### Installer

#### Le plus simple : le fichier tout prêt

1. Télécharge **clockminer-complet.bin** dans la dernière
   [version publiée](../../releases/latest).
2. Ouvre [esptool-js](https://espressif.github.io/esptool-js/) dans Chrome ou Edge, branche la boule en
   USB, et clique sur « Connect ». Si elle n'apparaît pas, rebranche-la en maintenant le bouton BOOT.
3. Une seule ligne : le fichier à l'adresse **0x0**. Lance « Program », puis débranche et rebranche la boule.

#### Premier démarrage

1. La boule crée un Wi-Fi `MiniMineur-XXXX` et affiche un QR code : scanne-le pour le rejoindre.
2. Ouvre **192.168.4.1** et remplis le Wi-Fi de la maison, **ton adresse Bitcoin**, le pool
   (public-pool.io:3333 par défaut) et la ville pour la météo. La boule est en anglais par défaut :
   choisis Français dans le menu de la langue.
3. La boule redémarre et se met à miner.

#### Mises à jour suivantes

Sur la page de réglages, partie « Mise à jour » : choisis **clockminer-mise-a-jour.bin**. La boule
l'installe et redémarre seule, réglages gardés. Le mode d'emploi complet est dans
[mode-emploi.md](mode-emploi.md).

### Compiler soi-même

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

### Tester

```
firmware/test/run_tests.sh             # tout : tests sur ordinateur, compilation, émulateur QEMU
firmware/test/run_tests.sh --host-only # seulement les tests sur ordinateur
```

Le script lance les tests sur ordinateur (SHA-256, travaux stratum, pile, gestes, blocs, réveil), compile
les deux versions, puis fait tourner le firmware dans l'émulateur QEMU d'Espressif contre un faux pool
(`firmware/test/fake_pool.py`) qui vérifie chaque partage. Il contrôle aussi la page de réglages, l'écran
en direct et la mise à jour par Wi-Fi.
