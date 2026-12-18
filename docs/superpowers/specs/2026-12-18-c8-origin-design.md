# C8-Origin Firmware — Design Spec

**Date :** 2026-12-18  
**Basé sur :** C8-Alpha v0.3.2  
**Version cible :** v0.1.0

---

## 1. Vue d'ensemble

Le C8-Origin est un nouveau produit de la gamme CommUnic8. Il reprend intégralement le firmware C8-Alpha et y ajoute un module de télécommande infrarouge (NEC) permettant de contrôler la lampe sans l'application mobile, en complément de celle-ci.

Différences matérielles par rapport au C8-Alpha :

| | C8-Alpha | C8-Origin |
|---|---|---|
| GPIO LEDs (DIN) | 16 | 5 |
| GPIO IR | — | 4 |
| Télécommande | — | 24 boutons NEC |

---

## 2. Fichiers à créer / modifier

| Fichier | Action |
|---------|--------|
| `src/c8_origin/main.cpp` | Créer — copie de `c8_alpha/main.cpp` avec modifications |
| `platformio.ini` | Ajouter `[env:c8_origin]` |

Aucune modification à `lib/aube-core/` — tout passe par la même interface `LampState` et `MqttManager`.

---

## 3. Constantes hardware

```cpp
#define HARDWARE_MODEL   "c8-origin"
#define FIRMWARE_VERSION "v0.1.0"
#define PIN              5      // DIN LEDs
#define IR_RECV_PIN      4      // Récepteur IR
#define LEDS_PER_WRAP    4
```

---

## 4. Bibliothèque IR

**`crankyoldgit/IRremoteESP8266`** — bibliothèque de référence pour ESP32, support NEC natif, lecture non-bloquante via `IRrecv::decode()`.

Ajout dans `platformio.ini` :
```ini
lib_deps =
    adafruit/Adafruit NeoPixel
    arduino-libraries/NTPClient
    knolleary/PubSubClient
    bblanchon/ArduinoJson
    crankyoldgit/IRremoteESP8266
```

---

## 5. Layout télécommande 24 boutons

| Col 1 | Col 2 | Col 3 | Col 4 |
|-------|-------|-------|-------|
| ON | OFF | Luminosité + | Luminosité − |
| Teinte + | Teinte − | Blanc chaud | Blanc froid |
| Préset 1 (orange) | Préset 2 (violet) | Préset 3 (cyan) | Préset 4 (vert) |
| Effet ← | Effet → | Vitesse + | Vitesse − |
| PAIR | CONFIRM | LEAVE | _(libre)_ |
| _(libre)_ | _(libre)_ | _(libre)_ | _(libre)_ |

**19 boutons assignés, 5 libres** pour fonctionnalités futures.

Les codes NEC de chaque bouton sont définis en `#define` dans `main.cpp`. Pour les obtenir sur un nouveau remote, utiliser le sketch `IRrecvDumpV3` de la bibliothèque et flasher temporairement, noter les 19 codes, puis les inscrire dans le firmware.

---

## 6. Comportement de chaque bouton

### On / Off
- `state.isLampOn = true/false`
- `state.isLiveMode = true`
- `state.userHasManualControl = true`
- Publie l'état via `MqttManager::publishState()`

### Luminosité + / −
- `state.globalBrightness += 25` / `-= 25`, clampé [10, 255]
- Publie l'état

### Teinte + / −
- Convertit `(currentR, currentG, currentB)` en HSV
- Incrémente / décrémente la teinte de 15°
- Reconvertit en RGB et applique à `targetR/G/B`
- Publie l'état

### Blanc chaud / froid
- Blanc chaud : RGB(255, 147, 41) — équivalent 2700K
- Blanc froid : RGB(255, 255, 251) — équivalent 6500K
- Applique à `targetR/G/B`, publie l'état

### Présets couleur
- Préset 1 : RGB(255, 100, 0) — orange
- Préset 2 : RGB(128, 0, 255) — violet
- Préset 3 : RGB(0, 200, 255) — cyan
- Préset 4 : RGB(0, 200, 50)  — vert

### Effet ← / →
- Cycle sur le tableau `SUPPORTED_EFFECTS[]` existant (22 effets)
- ← : index − 1 (wraps), → : index + 1 (wraps)
- Met `state.currentEffect` à jour, publie l'état

### Vitesse + / −
- `state.effectSpeed += 10` / `-= 10`, clampé [1, 255]
- Publie l'état

---

## 7. Module Pairing IR

### États de la lampe
- `PAIRING_IDLE` — mode normal
- `PAIRING_SEARCHING` — en attente d'autres lampes (clignote bleu)
- `PAIRING_CONFIRMED` — groupe formé, synchronisation active

### Flux

**PAIR (bouton sur une lampe) :**
1. La lampe passe en `PAIRING_SEARCHING`
2. Elle publie sur `comm-unic8/pairing/announce` : `{ "chipId": "<id>", "action": "search" }`
3. Elle s'abonne à `comm-unic8/pairing/announce`
4. Elle clignote en bleu jusqu'à CONFIRM ou LEAVE
5. Sans limite de temps — reste en mode appairage jusqu'à action explicite

**Réception d'une annonce :**
- Si la lampe est en `PAIRING_SEARCHING`, elle répond sur le même topic : `{ "chipId": "<id>", "action": "search" }`
- Elle mémorise les chipIds des lampes en mode appairage

**CONFIRM (bouton sur n'importe quelle lampe en mode appairage) :**
1. Génère un `groupId` = `"ir-pair-" + chipId` (initiateur)
2. Publie sur `comm-unic8/pairing/announce` : `{ "groupId": "<id>", "action": "confirm", "members": [...] }`
3. Toutes les lampes qui reçoivent ce message avec leur `chipId` dans `members` rejoignent le groupe via `MqttManager::updateGroupSubscriptions()`
4. Les lampes arrêtent de clignoter, synchronisation active

**LEAVE (bouton) :**
1. La lampe quitte tous les groupes IR (`groupConfig` vidé des groupes `ir-pair-*`)
2. Publie `{ "chipId": "<id>", "action": "leave" }` pour informer les autres
3. Retour en `PAIRING_IDLE`

---

## 8. Intégration dans le loop()

```
loop() {
  // ... code C8-Alpha existant ...

  // IR — non bloquant, ~1 µs si rien à lire
  if (irRecv.decode(&irResults)) {
    if (irResults.decode_type == NEC) {
      handleIrCommand(irResults.value);
    }
    irRecv.resume();
  }

  // Pairing blink
  if (pairingState == PAIRING_SEARCHING) {
    // clignote bleu toutes les 500 ms, indépendant de l'effet actif
  }
}
```

Le code IR est traité **après** le rendering des LEDs pour ne pas perturber la fréquence d'affichage (20 ms loop).

---

## 9. PlatformIO

```ini
[env:c8_origin]
build_src_filter = +<c8_origin/> -<.git/> -<.svn/>
```

La lib `IRremoteESP8266` est ajoutée au `[env]` global — disponible pour tous les environnements (inoffensif pour c8_alpha et c8_strip qui ne l'importent pas).

---

## 10. OTA

Aucun changement côté firmware — `OtaManager::checkForUpdates()` est appelé avec `HARDWARE_MODEL = "c8-origin"`. Le serveur `iot.comm-unic8.fr` doit exposer un manifest OTA pour ce modèle pour que les mises à jour automatiques fonctionnent.

---

## 11. GitHub

- Commit sur `main` de `Gio-Dam/aube-firmware`
- Message : `feat: add c8-origin firmware with IR remote control`

---

## 12. Ce qui n'est PAS dans cette version

- Apprentissage des codes IR depuis la lampe (les codes sont hardcodés)
- Persistance du groupe de pairing en NVS (le groupe est perdu au reboot)
- Boutons IR libres (5 slots réservés pour fonctionnalités futures)
