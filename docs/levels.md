# levels.json – Spielinhalte zuordnen

`ux0:data/DeepSpaceWaifu/levels.json` legt fest, welche extrahierten Bilder und Sounds
die Vita-Engine wofür nutzt. Der Extraktor schreibt beim ersten Lauf einen **Entwurf**.
Der Entwurf beruht auf Dateinamen und Bildgrößen und ist deshalb eine Schätzung.
Prüfe ihn mit `assets.txt` (Liste aller Assets mit Größe und Unity-Pfad) und
passe ihn an. Die Datei wird später nicht überschrieben, außer du startest den
Extraktor mit `--regen-levels`.

Alle Namen beziehen sich auf die Schlüssel in `manifest.json`, also auf die
Dateinamen in `gfx/`, `sfx/` und `music/` ohne Endung. Ein leerer Name `""` bedeutet:
Die Engine zeichnet einen eigenen Platzhalter oder spielt keinen Sound.
`//`-Kommentare und Kommas am Zeilenende sind erlaubt.

```jsonc
{
  "ui": {
    "title_background": "bg_space",   // Hintergrund der Menüs
    "title_logo": "logo",             // optional
    "menu_music": "theme",
    "crosshair": ""                   // leer = eingebautes Fadenkreuz
  },
  "sounds": {
    "shot": "shoot", "hit": "hit", "break": "armor_break", "explode": "explosion",
    "hurt": "hurt", "clear": "win", "menu": "click"
  },
  "player": { "hp": 5 },
  "enemies": [
    // Index 0, 1, ... – wird in levels[].enemies benutzt
    { "sprite": "enemy_ship", "shot_sprite": "laser", "hp": 3, "speed": 120,
      "fire_every": 2.5, "score": 100, "size": 96 }
  ],
  "levels": [
    {
      "name": "Stage 1",
      "background": "bg_space",
      "music": "stage1",
      "waifu": "girl1_body",          // Grundbild der Figur
      "reveal": "",                   // optional: Bild nach dem Sieg / in der Galerie
      "waifu_scale": 1.0,             // 1.0 = volle Bildschirmhöhe
      "waifu_x": 0.62,                // horizontale Mitte, 0..1
      "layers": [                     // werden der Reihe nach darüber gezeichnet
        { "sprite": "girl1_armor_1", "x": 0, "y": 0, "hp": 25 }
      ],
      "enemies": [0],                 // leer = alle Gegnertypen
      "spawn_every": 2.0,
      "max_enemies": 4,
      "kill_goal": 0                  // zusätzlich nötige Abschüsse
    }
  ]
}
```

## Koordinaten der Ebenen

`x`/`y` geben die linke obere Ecke einer Ebene an, gemessen in **Original-Pixeln
des Spiels**, relativ zum Grundbild (`waifu`). Bei gleich großen Ebenen ist das
immer `0, 0`. Das ist bei geschichteter Figurenkunst der Normalfall, und so
schreibt es auch der Entwurf. Hat der Extraktor ein Bild verkleinert
(`--max-size`), rechnet die Engine das über die Tabelle `scale` in
`manifest.json` selbst um.

## Siegbedingung

Ein Level ist geschafft, wenn alle `layers` zerstört sind **und** `kill_goal`
Drohnen abgeschossen wurden. Hat ein Level keine Ebenen, gilt ein `kill_goal` von
mindestens 15.

## Fehlersuche

Die Engine schreibt `ux0:data/DeepSpaceWaifu/vita-log.txt`. Dort steht zum
Beispiel, welcher Name nicht in `manifest.json` vorkommt oder welches Bild nicht
geladen werden konnte (meist: zu groß für den Speicher, dann mit kleinerem
`--max-size` neu extrahieren).
