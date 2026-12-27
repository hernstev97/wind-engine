# WIND-4 · Bauen und ausprobieren

Nach dem [Release-Build](../../README.md#run-the-foundation-on-linux) startet
`build/release/bin/wind_editor` die 64 × 64 m große
[Beispielszene](../../examples/editor/scene.json) in 1280 × 720. **Speichern
schreibt in die geöffnete Szene.** Für einen eigenen Entwurf mit lokalem
Agentenzugang im Projektverzeichnis ausführen.

```sh
mkdir -p runs
work=$(mktemp -d runs/editor-XXXXXXXX)
cp examples/editor/scene.json "$work/scene.json"
printf 'Entwurf in %s\n' "$work"
build/release/bin/wind_editor "$work/scene.json" --height 720 --ipc "$work/editor.sock"
```

Der Editor nutzt SDL3, Dear ImGui und Vulkan unter Linux mit X11 oder XWayland.
Der Fenstertitel ist **Wind Engine**. Die Höhe kann 540, 720 oder 1080 betragen.
Für normale Wiedergabe das Argument `--tick` weglassen. Es fixiert die Zeit
für Bildvergleiche.

## Zwei Bahnen in einer Minute

1. **Gelände → Heben** wählen. Mit 4,50 m Radius und 1,15 m Stärke einen
   kurzen Strich etwas rechts unterhalb der Kugel ziehen, etwa von der
   Bildmitte bei 57 % Höhe nach rechts oben. Der Ring folgt der sichtbaren
   Oberfläche. Beim Loslassen wird der gesamte Strich zu einem Befehl.
2. **Play** drücken und die Kugel fünf Sekunden bis Tick 300 verfolgen.
   **Stopp** bringt die gespeicherte Ansicht und den Entwurf zurück.
3. **See → Mulde** wählen. Mit 3,60 m Tiefe knapp rechts unterhalb des
   Strichendes klicken, etwa bei 55 % Breite und 56 % Höhe. In der
   Startansicht mit 1280 × 720 entspricht das etwa (707, 407). Wieder
   **Play** drücken. Die Kugel nimmt einen anderen Weg.
4. **Stopp**, dann **Strg+Z**. Die erste Bahn ist wieder da. **Strg+Y**
   bringt die Mulde zurück. **See → Pegel** ändert den Wasserstand des
   angeklickten Beckens, ohne seinen Boden weiter abzusenken.

Die persönliche Entscheidung nach dem Ausprobieren bleibt offen. Der
automatisierte Test protokolliert Eingaben, die beiden Startzustände und
die exakten Endpositionen. Er trifft keine Entscheidung über das Spielgefühl.

| Bedienung | Wirkung |
| --- | --- |
| Linke Maustaste, Esc während des Ziehens | Formen, begonnenen Strich abbrechen |
| Strg + Rad, Umschalt + Rad | Radius, Stärke bzw. Wasserstand ändern |
| Rechts ziehen, Mitte ziehen oder Umschalt + rechts ziehen, Rad | Drehen, schwenken, zoomen |
| Kamera, C | Eine von drei Ansichten wählen. „Ansicht speichern“ schreibt die Kamera in `<Szene>.views.json`. |
| B, Licht, G | Pinsel einblenden, Schatten und GTAO einstellen, GTAO wechseln |
| Leertaste, F9 | Play/Stopp, lokale Reproduktion samt Kameras, Befehlen, Posen und Kontaktmessung für bis zu 30 Ticks vor und nach dem angezeigten Tick |
| Strg+S, Esc | Entwurf speichern, schließen. Ungespeicherte Eingaben können gespeichert, verworfen oder weiterbearbeitet werden. |
| GPU pausieren, P | Das aufgenommene Standbild mit weiterhin bedienbarer Oberfläche anzeigen und die exklusive GPU-Sperre freigeben. |

Beim Pausieren wartet der Editor auf die letzte Vulkan-Arbeit und baut
die Geräteressourcen ab. Die CPU zeichnet das Standbild und die Oberfläche.
Undo und Redo bleiben aktiv. Änderungen am Entwurf erscheinen beim Fortsetzen.
Ist die GPU belegt, bleibt das Standbild mit `GPU_BUSY` stehen. Nach Ende
des anderen Prozesses erneut **GPU fortsetzen** wählen.

**Bekannter Diagnosebefund unter Linux.** Mit LeakSanitizer meldeten die
grafischen Programme beim Beenden auf dem Testsystem Speicher aus X11,
NVIDIA und D-Bus. Das tritt auch beim Ausgangsstand auf. Jedes erneute
Initialisieren von Vulkan kann weitere Host-Allokationen hinterlassen.
Der Editor zerstört beim Pausieren die gesamte Vulkan-Instanz, damit
auch die Gerätedateien des Treibers geschlossen werden. Der Befund bleibt
offen und wird getrennt von VRAM, CPU-Tests und Vulkan-Validierung erfasst.

## Agenten und externe Änderungen

Das zweite Terminal verwendet denselben relativen Pfad in `work` wie
der oben gestartete Editor. Ein frischer Entwurf hat Revision 6.

```sh
build/release/bin/worldctl --ipc "$work/editor.sock" status
build/release/bin/worldctl --ipc "$work/editor.sock" apply examples/editor/island.json --if-revision 6
```

| Vorher · Revision 6 | Nachher · Revision 7 |
| --- | --- |
| ![Entwurf vor dem IPC-Befehl](window-before.png) | ![Insel nach genau einem IPC-Befehl](window-after.png) |
| `fnv1a64:d618d0ba47db8bb4` | `fnv1a64:8f5efebb84bdf724` |

Beide Bilder stammen bei Tick 0 aus demselben Fenster mit
[Ansicht 1](../../examples/editor/views.json) und 25° Sonnenhöhe.
Strg+Z entfernt die Insel, Strg+Y stellt sie wieder her. Jede dieser
Aktionen erhöht die Revision. Der Hash folgt dem aktiven Zustand.

- Nur ein explizit geöffneter lokaler Unix-Socket nimmt Befehle an.
  Er ist auf den eigenen Benutzer beschränkt. Status und ein einzelner
  JSON-Befehl laufen jeweils über ein Paket unter 64 KiB.
- `--if-revision` erwartet die aktuelle Befehlsanzahl. Ersetzt ein
  Dateineuladen die Historie mit gleicher oder kleinerer Revision, steigt
  `generation`. Dann zusätzlich `--if-generation N` aus dem aktuellen
  Status mitsenden. Bei `REVISION_CONFLICT` erst den Stand neu lesen.
  Während einer Pinselvorschau, einer Schließabfrage oder der Wiedergabe
  werden konkurrierende Entwurfsänderungen abgelehnt.
- Der Entwurf verwendet die gleiche JSON-Validierung wie `worldctl apply`.
  `terrain.stroke` kann bis zu 127 weitere XY-Punkte in `trail_mm` enthalten.
  Die stärkste lokale Gewichtung gilt einmal je Strich.
  `lake.level` referenziert ein aktives Becken mit `lake_id`.
  `worldctl schema --json` beschreibt die Felder und Grenzen.
- Die Szenendatei und der Slang-Quellordner werden per inotify beobachtet.
  Eine ungültige Datei lässt das letzte gültige Bild stehen. Eigene,
  ungespeicherte Entwürfe haben Vorrang. Speichern prüft unter der
  Verzeichnissperre auch den bisherigen Dateiinhalt. Der Editor meldet
  Konflikte, anstatt eine zwischenzeitliche Änderung zu überschreiben.
- Bei `--watch-shader ORDNER` entstehen alle neun SPIR-V-Module aus
  einem gemeinsamen Quellstand. Vor dem Austausch werden SPIR-V und die
  reflektierte Schnittstelle jedes Einstiegspunkts geprüft.
  `--watch-shader DATEI` ist die Einzeldatei-Variante für `composeMain`.

## Live-Modell ausprobieren

Für den folgenden Versuch den Editor schließen. Ein neuer Ordner enthält
alle Eingaben, einschließlich Herkunft, Lizenz und SHA-256 im Manifest.

```sh
work=$(mktemp -d runs/model-XXXXXXXX)
python3 scripts/editor_asset.py --out "$work/asset"
build/release/bin/worldctl apply examples/editor/scene.json examples/editor/model.json --out "$work/scene.json"
build/release/bin/wind_editor "$work/scene.json" --height 720 --live-asset "$work/asset"
```

Im zweiten Terminal denselben Pfad für `work` setzen. Der erste Aufruf
wechselt die Geometrie, der zweite die Textur.

```sh
python3 scripts/editor_asset.py --out "$work/asset" --tall
python3 scripts/editor_asset.py --out "$work/asset" --tall --blue
```

Der Import unterstützt ein statisches, indiziertes glTF-2.0-Dreiecksnetz
mit Identitätstransformation, Normalen, UVs und einem deckenden Material.
`model.gltf`, `model.bin` und `color.png` werden als eine Generation geladen.
Im Editor gilt Z nach oben, ein Meter pro Einheit. Das Schild ist ein
sichtbares Modell ohne eigenen Physikkörper. Die einzelne Kugel mit 0,50 m
Radius kollidiert mit den unveränderten Dreiecken der vier Boden-Chunks.
Wasser ist eine Oberfläche ohne Auftriebssimulation.

## Nachweise reproduzieren

Die Vollprüfung braucht eine sichtbare X11-Sitzung, die Werkzeuge aus
[rendercheck](../../docs/agents/rendercheck.md#verification), libxcb, FFmpeg und
ffprobe. Die erzeugten Fenster müssen sichtbar bleiben. Alle Eingaben
gehen direkt an das eigene Fenster. Neue Verzeichnisse verwenden.

```sh
python3 scripts/wind_doctor.py
python3 -B scripts/verify_editor.py --out runs/wind4/editor --clip --bench
python3 -B scripts/check_editor_evidence.py --out runs/wind4/editor --bin build/release/bin
build/release/bin/ball_tests --repro runs/wind4/editor/design/repro.json
```

| Im Ergebnisordner | Nachweis |
| --- | --- |
| `commands.json`, `editor.json` | Binärdatei-Hashes, Programme, Exitcodes, echte Eingaben und Ergebnisse |
| `window.mp4`, `basin.mp4` | Zwei Echtzeitläufe mit identischem Pinselstrich, gleicher Kamera und Play bei 1,54 s. Der erste zeigt auch IPC, Undo und GPU-Pause. Der zweite ergänzt die Mulde, Undo und Redo. |
| `reload.mp4` | Zehn Sekunden Live-Änderungen und Fehlerfälle. Für alle drei Clips liegen Zeitstempel und FFprobe-Daten in `*-recording/receipt.json`. |
| `design/endpoints.json` | Drei feste Kameras je Bahn und nach Undo bei Tick 300. Die Prüfung liest die sichtbaren Kugelpixel und Tiefen zurück und vergleicht nach Undo alle Bilddateien bytegenau. Die Kontaktprüfung der Mausbefehle liegt in `design/contacts/result.json`. |
| `design/` | Pinseltransaktionen und unabhängige CLI-Wiederholung, zehn Play/Stopp-Wechsel, F9, Kameras, Licht und neue Fensterinstanz |
| `ipc/`, `replacement/`, `close/` | Monotone Uhr, unabhängige PNG-Dekodierung, GPU-Sperre, zwei gleichzeitige Clients, ersetzte Historie und Schutz ungespeicherter Änderungen |
| `reload/`, `differences/` | Gültige und defekte Szenen, Shader und Modelle sowie Pixel-, Tiefen- und ID-Vergleiche |
| `warm/`, `cold/` | 30 Live-Aktionen und 30 neue Prozesse bei bewegter Kugel. Jeder Prozess liefert drei Ansichten mit eigenen Farb-, Tiefen- und ID-Daten. |
| `gameplay/`, `horizons/` | Separater Sync-Test und drei abwechselnde A/B-Starts mit und ohne GTAO, je 300 Aufwärm- und 1.800 Messframes. Native 1920 × 1080 mit 4× MSAA ohne Präsentationslimit. Vergleich mit dichterer GTAO-Abtastung. |

Die Spielmessung simuliert pro Frame einen echten 60-Hz-Schritt über sechs
vorbereitete Läufe. Der Editor bindet die Simulation an die monotone Uhr.
Die sieben GPU-Abschnitte stehen für jedes Messbild unter `passes_ms`.
Die Prüfung summiert diese Zeiten und vergleicht sie mit dem direkt
gemessenen Gesamtwert. Das Wasserbudget umfasst Spiegelung und Wasserfläche,
die Nachbearbeitung GTAO und Bildausgabe. `gameplay/summary.json` nennt die
Überschreitungen je Abschnitt unter `over_pass_budget_ms`.

Für den [gemeinsamen Review-Stand](../../README.md#acceptance-and-review)
`git write-tree` vor dem Lauf als `runs/wind4/git-tree` sichern und
`scripts/acceptance_bundle.py` mit `--terrain --evidence runs/wind4`
und einem frischen Label starten. Die obigen Belege liegen darin unter
`evidence/editor/`. Der separate Ordner `proof/` enthält die Gelände-Regression.
