# Deep Space Waifu – PS Vita Port

Inoffizieller PS-Vita-Port von *Deep Space Waifu*. Die Spieldaten kommen aus deiner eigenen,
legal gekauften PC-Version. Das Prinzip ist dasselbe wie beim
[Stardew Valley Enhanced Vita Port](https://github.com/rikujoukoro/stardew-valley-enhanced-vita):

- Die **VPK** von GitHub (Releases bzw. Actions) enthält nur die Vita-Engine,
  **keine** Inhalte des Spiels.
- Der **Extraktor** liest auf deinem PC deine Spielkopie und schreibt Grafik, Sound und Musik
  in einen Ordner, den du nach `ux0:data/DeepSpaceWaifu/` auf die Vita kopierst.
- In diesem Repository, in der VPK und in den Releases liegen nie Dateien des Spiels.

> **Unterschied zu Stardew:** Stardew Valley ist ein .NET/XNA-Spiel. Darum kann der
> Stardew-Port die Spiel-DLLs mit Mono auf der Vita ausführen. Deep Space Waifu ist ein
> **Unity**-Spiel, und für Homebrew gibt es keinen Unity-Player auf der Vita. Dieser Port
> nutzt deshalb eine eigene, native Engine (C++/vita2d). Sie baut das Gameplay nach und
> verwendet die extrahierten Original-Assets. Zusatz-Plugins wie kubridge oder
> libshacccg sind daher **nicht** nötig.

## Was du brauchst

- PS Vita oder PS TV mit HENkaku/Ensō und VitaShell
- Deep Space Waifu für PC, **Windows-Version** (Steam oder anderer Shop)
- PC mit Windows, Linux oder macOS und [Python 3.10+](https://www.python.org/downloads/)
  (unter Windows beim Setup „Add python.exe to PATH“ anhaken)

## Installation

1. **Downloads** aus den [Releases](../../releases) (oder aus dem letzten Lauf unter *Actions*):
   - `DeepSpaceWaifu-Vita.vpk`
   - `DSW-Vita-Extractor.zip`
2. **Extrahieren** (am PC):
   - Windows: ZIP entpacken und `Extract.bat` doppelklicken. Steam-Ordner werden automatisch
     durchsucht. Liegt das Spiel woanders, zieh den Spielordner auf `Extract.bat`.
   - Linux/macOS: `./extract.sh "/pfad/zu/Deep Space Waifu"`
   - Ergebnis: `out/ux0/data/DeepSpaceWaifu/` mit `manifest.json`, `levels.json`,
     `assets.txt`, `sprites.json`, `gfx/`, `sfx/`, `music/`, `fonts/` und `text/`.
     Zusätzlich landet `out/meta/` auf dem PC: Szenen- und Skriptdaten des Spiels für die
     Engine-Entwicklung. Dieser Ordner gehört **nicht** auf die Vita.
   - Ein kaputtes Asset bricht den Extraktor nicht ab: Es wird übersprungen und in
     `out/extract-log.txt` protokolliert. `manifest.json` wird während des Laufs laufend
     aktualisiert. Am Ende zeigt eine Zusammenfassung, wie viele Bilder, Sounds usw.
     gefunden und exportiert wurden.
   - Stürzt Python in einem Decoder ab, startet `Extract.bat` den Extraktor neu und
     überspringt das Objekt, das den Absturz ausgelöst hat (gespeichert in `out/skip-objects.txt`).
   - Das Spiel hat über 500.000 Unity-Objekte, ein Lauf dauert deshalb eine Weile.
3. **Auf die Vita kopieren** (USB oder FTP mit VitaShell): den Inhalt von `out/ux0` nach `ux0:`.
   Der Ordner `data` wird dabei mit dem vorhandenen zusammengeführt. Danach gibt es
   `ux0:data/DeepSpaceWaifu/manifest.json`.
4. **VPK installieren**: `DeepSpaceWaifu-Vita.vpk` nach `ux0:` kopieren, in VitaShell öffnen,
   installieren und die .vpk danach löschen.

Fehlen die Daten, zeigt das Spiel beim Start den Hinweis „Game data not found“.

### Probleme mit dem Extraktor

- **`Permission denied` mit einem Pfad in `...\pip\cache\...`**: Die aktuelle Version nutzt
  in `Extract.bat` den pip-Cache nicht mehr. Lade die neue `DSW-Vita-Extractor.zip` und entpacke
  sie in einen eigenen Ordner, z. B. `C:\DSW-Extractor`, nicht nach `Programme`.
  Bleibt der Fehler, lösch den Ordner `%LOCALAPPDATA%\pip\cache` und starte `Extract.bat` neu.
  Manchmal sperrt ein Virenscanner die Datei; dann hilft ein zweiter Versuch.
- **Fehler bei `.venv`**: Lösch den Ordner `.venv` neben `Extract.bat` und starte das Skript neu.
- **Python-Version**: `Extract.bat` nimmt bevorzugt Python 3.13, 3.12, 3.11 oder 3.10. Bei sehr
  neuen Versionen (3.14+) fehlen teils fertige Pakete für die Decoder. Ist nur eine solche
  Version installiert, zusätzlich Python 3.13 installieren.
- **Es fehlen Bilder oder Sounds**: Schick `out/extract-log.txt` und
  `out/ux0/data/DeepSpaceWaifu/assets.txt`. Beide enthalten nur Namen und Fehlermeldungen,
  keine Spieldateien.

### „Game data not found“ / „manifest.json is missing“ auf der Vita

Am Ende muss genau diese Datei existieren: `ux0:data/DeepSpaceWaifu/manifest.json`.
Häufigster Fehler: Der Ordner landet eine Ebene zu tief. Die VPK legt
`ux0:data/DeepSpaceWaifu` beim ersten Start leer an. Kopiert man in VitaShell
*in* diesen Ordner hinein, entsteht `ux0:data/DeepSpaceWaifu/DeepSpaceWaifu/manifest.json`.

So ist es richtig: In VitaShell nach `ux0:data/` gehen und den Ordner `DeepSpaceWaifu` aus
`out/ux0/data/` **dort** einfügen. Oder per USB den ganzen Ordner `out/ux0/data` auf `ux0:data`
ziehen. Ab dieser Version findet das Spiel die üblichen falschen Verschachtelungen auch
selbst. Klappt es trotzdem nicht, zeigt der Fehlerbildschirm, was tatsächlich in
`ux0:data/DeepSpaceWaifu/` liegt. Alle durchsuchten Pfade stehen in
`ux0:data/DeepSpaceWaifu/vita-log.txt`.

## Original-Stages (empfohlen)

Mit den Stage-Daten spielt sich der Port wie das Original: ein vertikaler Rail-Shooter.
Die Kamera fliegt auf den Wegpunkten des PC-Spiels über das Mädchen, Gegner, Boss,
Kleidungsteile mit Trefferpunkten und Abhängigkeiten (z. B. erst die Schleife, dann das Shirt,
die Unterwäsche erst im Bosskampf) stammen aus den Szenen des Spiels.

Die Stage-Daten liest `dsw_stages.py` aus einem **AssetRipper-Export** des Spiels
(Ordner `ExportedProject`). Sie enthalten nur Namen und Zahlen, keine Grafik und keinen Ton.

1. Das Spiel mit [AssetRipper](https://github.com/AssetRipper/AssetRipper) als Unity-Projekt
   exportieren.
2. Den Ordner `ExportedProject` auf `Stages.bat` ziehen (liegt in `DSW-Vita-Extractor.zip`).
   Oder: `python dsw_stages.py --export "…/ExportedProject" --out out/ux0/data/DeepSpaceWaifu/stages`
   `Stages.bat` erzeugt dabei auch Grafiken, Sounds und `manifest.json` direkt aus dem Export
   (`dsw_ripper_assets.py`). Der UnityPy-Extraktor ist damit nicht mehr nötig.
   Außerdem übernimmt `dsw_menu.py` den Aufbau der Original-Menüs (`stages/menu.json`),
   den ersten Bildschirm mit der Sprachauswahl (`stages/start.json`), das HUD und das
   Pause-Menü im Spiel (`stages/hud.json`) und kopiert die
   Schriften des Spiels nach `fonts/`. Dabei tauscht es wie das Spiel die Grafiken anderer
   Skins gegen die des Hauptspiels und übernimmt die Zeichen-Ebenen (Canvas-Sortierung).
3. `out/ux0` wie beim Extraktor nach `ux0:` kopieren. Danach gibt es
   `ux0:data/DeepSpaceWaifu/stages/game.json`, `anims.json` und `stage_0.json` … `stage_19.json`.

Liegt `stages/` auf der
Vita, nutzt die VPK automatisch die Original-Stages, sonst das alte Zielschießen mit `levels.json`.
Mit `stages/menu.json` sehen Hauptmenü, Optionen, Credits, die Weltkarte und die Handy-Auswahl
der Mädchen, die Info-Seite und die Wahl des Spielmodus aus wie im Original, mit den Animationen
des Spiels (Animator-Clips, Bildfolgen, Farbverläufe, Auswahlbilder der Buttons). Neue Mädchen
werden wie dort über die Summe der Sterne freigeschaltet.

Mit `stages/start.json` beginnt das Spiel wie das Original: erst das Logo und „Loading“ auf dem
verschwommenen Zimmer, dann die Sprachauswahl (sechs Flaggen, 18+-Hinweis unten) und das kurze
Intro. Die Wahl wird gespeichert; die Texte sind vorerst englisch. Kreuz oder Antippen wählt, eine
Taste überspringt Logo und Intro. Liegt `gfx/extra/intro_room.png` (das vorgerenderte
Neko-Climax-Zimmer, 960×544) auf der Vita, steht das Schild wie im Original im Fernseher.
Bilder in `gfx/extra/` brauchen keinen Eintrag in `manifest.json`.

Nach der Info-Seite folgen wie im Original: „Girl Complete“ mit One-Hand-Modus (nur wenn das
Mädchen zu 100 % ausgezogen war), die Bike-Auswahl (focus, spread, magnetic shot) und die
Special-Auswahl (Bomb, Slow Motion, Speed Glitch, Bouncing Balls, Love Letter; in der
Bonus-Stage Money), dann der Spielmodus. Kreis geht jeweils eine Seite zurück. Bike und Special
werden gespeichert.

Im Menü: Steuerkreuz/Stick wählen, Kreuz bestätigt, Kreis geht zurück. Die Stage-Auswahl startet
auf der Weltkarte: der Bär fährt zum gewählten Mädchen, Kreuz bestätigt, sobald er dort steht.
Der Pfeil neben Arouse-chan führt zur Academy-Karte. R (oder Dreieck) wechselt zwischen Karte und
Handy, die Wahl wird gespeichert. Auf dem Handy wischt links (oder L) zum nächsten Mädchen,
rechts oder Kreuz wählt es. Oben/unten blättert ohne Animation.

### Steuerung (Original-Stages)

| Taste | Funktion |
| --- | --- |
| Linker Stick / Steuerkreuz | Schiff bewegen |
| □ / ✕ / R halten | schießen (im One-Hand-Modus schießt das Schiff von selbst) |
| △ / ○ / L | Special: Bombe und Love Letter kosten eine Ladung, Slow Motion und Speed Glitch schalten an und aus und leeren die Leiste, Bouncing Balls kosten 0,4 Leiste |
| START / R | Intro überspringen (START auch Pause) |
| Pause-Menü | ↑/↓ wählen, ←/→ SPEED (5–15) und DEADZONE (0–9), ✕ bestätigen, ○ / START weiter |
| L / R im Stage-Menü | Schwierigkeit (Mouse, Easy, Medium, Hard, Gentleman) |
| Fotomodus | Stick: umsehen, ✕: Foto, ○: weiter |

Schieß die markierten Kleidungsteile ab. Ein Kleidungsstück fällt, wenn erst seine Teile und
dann es selbst zerstört sind. Münzen von Gegnern bringen Punkte und laden die Spezialleiste.
Nach dem Boss gibt es Punkte, Sterne und den Fotomodus. In der Galerie (wie im Original 7 × 2
Kacheln, R/L oder die ACADEMY-Kachel wechseln zur Academy-Seite) öffnen Mädchen mit 100 %
Kleidung (ab 97 %) den Fotomodus.

## Steuerung (levels.json)

| Taste | Funktion |
| --- | --- |
| Linker Stick / Steuerkreuz | Fadenkreuz bewegen (rechter Stick: fein) |
| L halten | präzises, langsames Zielen |
| ✕ / R / □ halten | schießen |
| Touchscreen | dorthin zielen und schießen |
| START | Pause |
| ○ | zurück im Menü |

Gameplay: Schieß die Panzerungs-Ebenen der Figur ab, hol die Drohnen vom Himmel und
zerstöre deren Geschosse, bevor sich der rote Ring schließt. Abgeschlossene Stages
erscheinen in der Galerie.

## Levels anpassen

Der Extraktor rät anhand von Dateinamen und Bildgrößen, welche Bilder Hintergründe,
Figuren, Ebenen und Gegner sind. Das Ergebnis steht in `levels.json` und lässt sich mit
einem Texteditor anpassen. Die Anleitung steht in [docs/levels.md](docs/levels.md).
Erneutes Extrahieren überschreibt deine `levels.json` nicht (außer mit `--regen-levels`).

## Ohne Spiel testen

`DSW-Vita-DemoData.zip` aus dem Release (oder `python3 tools/make_demo_data.py`) enthält
selbst erzeugte Platzhalter-Grafiken und Töne. Damit lässt sich die VPK auf der Vita testen,
bevor du extrahierst.

## Selbst bauen

Die VPK baut GitHub Actions automatisch bei jedem Push
(`.github/workflows/vita.yml`, Docker-Image `vitasdk/vitasdk`). Ein Tag `v*` (z. B. `v0.1.0`)
erzeugt ein Release mit VPK, Extraktor und Demo-Daten.

Lokal mit Docker:

```bash
docker run --rm -v "$PWD":/src -w /src vitasdk/vitasdk:2026.08 sh -c 'cmake -S . -B build && cmake --build build'
```

oder mit installiertem VitaSDK:

```bash
cmake -S . -B build && cmake --build build
```

## Aufbau

```
source/            Vita-Engine (C++17, vita2d, libvorbis, sceAudioOut)
  main.cpp         Menüs, Speicherstand, Hauptschleife
  game.cpp         Gameplay (Zielen, Ebenen, Drohnen, Geschosse)
  assets.cpp       lädt PNGs laut manifest.json aus ux0:data/DeepSpaceWaifu/
  audio.cpp        Mixer: gestreamte Ogg-Musik + Soundeffekte
  config.cpp       liest levels.json
  stage.cpp        liest die Original-Stages (stages/*.json)
  rail.cpp         Gameplay der Original-Stages (Rail-Shooter)
tools/stages/      dsw_stages.py + Stages.bat: Stage-Daten aus einem AssetRipper-Export
tools/extractor/   PC-Extraktor (Python, UnityPy) + Extract.bat / extract.sh
tools/make_demo_data.py   Platzhalter-Daten zum Testen
tools/make_livearea.py    erzeugt die LiveArea-Grafiken in sce_sys/
docs/levels.md     Format von levels.json
```

## Dateien auf der Vita

| Pfad | Inhalt |
| --- | --- |
| `ux0:data/DeepSpaceWaifu/manifest.json` | vom Extraktor, Liste aller Assets |
| `ux0:data/DeepSpaceWaifu/levels.json` | Zuordnung Assets → Gameplay (editierbar) |
| `ux0:data/DeepSpaceWaifu/stages/` | Stage-Daten der Original-Stages (von `dsw_stages.py`), `menu.json` (von `dsw_menu.py`) |
| `ux0:data/DeepSpaceWaifu/fonts/` | Schriften des Spiels (von `dsw_menu.py`) |
| `ux0:data/DeepSpaceWaifu/save.json` | Spielstand und Lautstärke |
| `ux0:data/DeepSpaceWaifu/vita-log.txt` | Log für die Fehlersuche |

## Rechtliches

Inoffizielles Fanprojekt, nicht verbunden mit den Rechteinhabern von Deep Space Waifu.
Spieldaten werden weder hier noch in Releases verteilt. Du brauchst eine eigene,
legal erworbene Kopie. Teile deinen extrahierten `out`-Ordner nicht.
