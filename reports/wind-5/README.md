# WIND-5 — Weg und Holzsteg

## In einer Minute ausprobieren

Nach dem [Release-Build](../../README.md#run-the-foundation-on-linux) startet
[examples/bridge/start.sh](../../examples/bridge/start.sh) den Editor in 1280 × 720.
Der Starter legt beim ersten Aufruf eine Arbeitskopie mit Kameras unter
`runs/spieltest-wind5/` an. **Sichern** ändert diese Kopie. Bestehende
Entwürfe bleiben auch beim nächsten Start erhalten.

1. **Play** oder die Leertaste drücken. Die Kugel rollt links an, die
   orangefarbene Bohle mit der Kerbe biegt sich und fällt nach gut drei
   Sekunden ins Wasser. Die fünf helleren Bohlen bleiben auf dem Steg.
2. **Stopp** drücken. Kugel und Steg stehen wieder am Start. **Strg+Z**
   entfernt den Steg, **Strg+Y** setzt ihn wieder ein.
3. Für einen eigenen Weg `examples/bridge/start.sh --draw` öffnen. **Weg**
   (W) auswählen. In Kamera 1 knapp rechts der Kugel und auf dem rechten
   Ufer klicken. Bei 720p liegen die beiden Klicks im Clip bei etwa
   (448, 347) und (1208, 347). Die Pfeile markieren die Wasserquerung.
   Einen runden Kontrollpunkt ziehen und loslassen. **Strg+Z** nimmt den
   ganzen Zug zurück. Weitere Klicks verlängern den Weg.
4. **Platzieren** (E) zeigt die Objekte. Den Fels über Wasser, auf den
   steilen Hang oder auf die Kugel führen. Die jeweilige Warnung erklärt
   das rote Kreuz. Ein Klick dort ändert die Revision nicht. Auf freiem
   Boden kann man den Fels setzen oder die Kugel versetzen.
5. **Holzsteg (6 Bohlen)** auswählen und auf die Pfeile zeigen. Bei
   „Beide Ufer tragen“ klicken. **Play** startet die neue Bahn. Wer die
   Kugel oder den Weg verschiebt, kann die Sollbruchbohle auch verfehlen.
   Ein Fels im Anlauf lenkt die Kugel ab. **F9** sichert den Physik-Repro
   für die Wiedergabe ohne GPU.

## Fester Vergleich

Die Ausgangsszene ist [banks.json](../../examples/bridge/banks.json). Alle drei
[Kameras](../../examples/bridge/views.json) sehen den Anlauf, beide Ufer und
die vordere Sollbruchstelle. Das Licht kommt bei 25° Sonnenhöhe aus Südwesten,
wie beim Gelände. Vorher und Nachher bleiben bei Tick 0. Die erste Ansicht ist
die Spielperspektive, die zweite zeigt die Auflager schräg von oben, die dritte
öffnet den Blick längs der Bruchkante.

Erwartet werden eine durchgehende, bodenbündige Kiesfläche an Land, eine
kontrastreiche Markierung über dem Wasser und sechs einzeln erkennbare Bohlen.
Die vordere, gekennzeichnete Bohle muss unter der rollenden Kugel nachgeben
und als einzelner freier Körper ins Wasser fallen. Die anderen fünf bleiben
liegen. Stopp stellt den Entwurf vor Play einschließlich der Historie wieder her.

Für das Fenster gelten 250 ms, für das bestätigte PNG und den P95 von
30 Kaltstarts jeweils unter 2 s. Die Spielmessung verlangt bei 1920 × 1080
mit GTAO mindestens 100 FPS und höchstens 8 ms GPU-P95, maximal 4 GiB lokale
Belegung und mindestens 1 GiB Reserve. Validierung läuft separat.

## Kontakt und Bruch

[Layout](../../engine/placement_core/README.md#editing-a-layout) prüft
Vorschau, Editor und CLI gegen dieselben Dreiecke und Grundflächen.
Neue Anker dürfen höchstens 1 mm von der Oberfläche abweichen. Ein
gesetzter Steg ist ein eigenes Objekt. Ein späterer Wegzug verschiebt
ihn nicht automatisch. Die Vorschau zeigt die projizierte Hülle.
Die platzierten Körper durchlaufen dieselben Material-, Schatten-,
Reflexions- und GTAO-Pässe wie das Gelände.

Der [Grenztest](../../tests/placement/bridge_physics.cpp) trifft die Mitte
einer 2 m frei gelagerten Bohle mit einer Kugel von 1 kg. Jolt liefert die
Geschwindigkeitsänderung und die beteiligten Kontaktflächen. Der Test
zieht die Schwerkraft über die vier Teilschritte eines 60-Hz-Ticks ab.
Bei 5 N·s in der Mitte erreicht die Biegespannung die Sollbruchgrenze.
Außermittige Treffer haben einen kürzeren Hebelarm.

| Größe | Soll | Gemessen | Absoluter relativer Fehler |
| --- | ---: | ---: | ---: |
| Schwache Bohle, intakt (N·s) | 4,9 | 4,90000022948 | 0,00000468 % |
| Schwache Bohle, Bruch in Tick 1 (N·s) | 5,1 | 5,10000003874 | 0,00000076 % |
| Verstärkte Bohle, intakt (N·s) | 5,1 | 5,10000003874 | 0,00000076 % |
| Spannung vor Bruch (Pa) | 325994,318182 | 325994,320658 | 0,00000076 % |
| Biegung bei 4,9 N·s (mm) | 2,269639328 | 2,269639434 | 0,00000468 % |
| Startgeschwindigkeit der Bohle (m/s) | −0,131714876 | −0,131714866 | 0,00000795 % |
| Fall in 20 Ticks abzüglich Anfangstempo (m) | 0,544813889 | 0,551624243 | 1,25003 % |
| Auftrieb, 400 kg, erster Tick (m/s) | 0,050521000 | 0,050521016 | 0,00003285 % |
| Auftrieb, 650 kg, erster Tick (m/s) | −0,031794770 | −0,031794757 | 0,00004048 % |

Der freie Fall wird gegen ½gt² mit g = 9,80665 m/s² geprüft. Der separate
Auftriebstest nutzt die Standardwelt mit 9,81 m/s², 0,5 m Kugelradius und
1000 kg/m³ Wasserdichte. Die Simulation läuft in Echtzeit. Es gibt keine
beschleunigte biologische Uhr.

Die Beispielsphäre wiegt am Steg 32 kg. In der [Szene mit vier Punkten](../../examples/bridge/scene.json)
beträgt die größte Durchbiegung 43,17 mm. Bei Tick 195 löst ein Impuls von
5,23021 N·s die vordere Bohle. Die zwei Klicks im Film ergeben eine etwas
andere Ausrichtung und Tick 193. Der anschließende Stoß von 27,61 N·s gegen
die Nachbarbohle ergibt 27,44 mm Biegung und keinen zweiten Bruch.

Bei mehreren gleichzeitigen oberen Kontakten wird die vertikale
Impulssumme gleichmäßig verteilt. Bis zum Bruch bleibt die Kollisionsbox
auf ihrer Ausgangshöhe. Der Shader zeigt die elastische Durchbiegung.
Beim Bruch wird dieselbe Box noch im Auslösetick dynamisch, erhält den
Gegenimpuls am Kontaktpunkt und unterliegt anschließend Jolt einschließlich
des Auftriebs. Die fünf verstärkten Bohlen sind gegen Bruch gesperrt.

Im Release-Lauf entstanden ab dem ersten Schritt bis einschließlich
Tick 1500 **0 Heap-Allokationen**. Der P95 der ersten und letzten 300
Schritte lag bei 0,052561 und 0,006182 ms. Zwei Prozesse lieferten
420480 identische Bytes für Kugel und sechs Bohlen. Die Kontrollmessung
mit geändertem Treffer wich ab.

## Bildbeleg und Eingaben

Die Vorprüfung dauerte 17,394 s. Die drei Ausgangsbilder sind bytegleich
mit der vor der Integration fixierten Referenz. Bei Tick 0 zeigen
`bridge/before`, `bridge/route` und `bridge/after` die Revisionen 5, 6 und 7.
Jeder Ordner enthält pro Ansicht RGB, HDR, Albedo, Rauheit, Normalen,
Beleuchtung, GTAO, Objekt-IDs und lineare Tiefe in Metern. Weg und
Wasserzeichen haben die IDs 3 und 4. Die sechs Bohlen behalten ihre
jeweilige ID, bei der gelösten Bohle kommt das Bewegungsbit hinzu.

| Merkmal in der ID-Fläche | Kamera 1 | Kamera 2 | Kamera 3 |
| --- | ---: | ---: | ---: |
| Weg vor dem Setzen | 29315 | 43729 | 48131 |
| Wasserzeichen vor dem Setzen | 2215 | 2334 | 3995 |
| Kleinste der sechs Bohlen nach dem Setzen | 2199 | 2509 | 3536 |
| Gelöste Bohle im Fall, Tick 219 | 2823 | 2471 | 5329 |
| Bohle im Wasser, Tick 280 | 2279 | 2344 | 4000 |

Die letzten beiden Zeilen sind Bewegungsdiagnosen unter `bridge/motion`.
Bei gleicher Kamera und identischem Tick zeigen getrennte Schalter den
Beitrag von Weg, Markierung, Steg und Biegung. Der Weg folgt dem Netz.
Nur im Tiefentest kommt ein Versatz hinzu, gemessen höchstens 1,49 mm.
Dieselbe Aufnahme auf beiden Seiten scheitert an fehlender lokaler Änderung.
Die Fensterproben decken 540p, 720p und 1080p ab, jeweils mit Steilhang,
Kollision und Wasser als abgewiesenen Klicks. Alle 18 Bearbeitungsschritte
wurden über die echte Oberfläche mit dem CLI-Zustand verglichen.

`bridge/window.mp4` zeigt das SDL-Fenster in Echtzeit, 10,00 s H.264,
1280 × 720, 30 Hz, 300 Bilder, 1061977 Bytes. Die Markierung erscheint bei
1,23 s, die Wasserwarnung bei 1,93 s, die Stegvorschau bei 2,71 s und das
gesetzte Holz bei 3,24 s. Ab 3,91 s rollt die Kugel. Bei 7,10 s löst sich
die markierte Bohle. Bei 7,49 s liegt ihr Mittelpunkt schon auf −0,708 m.
Bei 8,77 s ist der Entwurf wieder intakt. Bei 9,28 s entfernt Strg+Z den
Steg. Die dekodierten Bilder ergeben 434 Pixel Kugelweg und 37 Pixel Fall.
Geprüft wurden der ganze Ablauf als Zeitreihe und die Einzelbilder 211–228.

In zehn weiteren Durchläufen mit dem Weg aus vier Punkten lag der Bruch
immer bei Tick 195. Stopp erhielt Revision 9, Hash `fnv1a64:472caf96d6385116`,
Kamera, ungespeicherten Zustand und den offenen Wiederholen-Eintrag.
Die CPU-Wiedergabe der F9-Aufzeichnung dauerte 51,73 ms.

## Laufzeiten auf der GeForce RTX 4070 Ti

Die Zeitmessung beginnt unmittelbar vor dem Befehl und endet einmal bei
den ersten geänderten Fensterpixeln und einmal nach Speichern, GPU-Freigabe,
neuem Prozess und unabhängiger PNG-Dekodierung. Die Bildbereiche mussten
exakt übereinstimmen.

| Bearbeitung bei Tick 0 | Revision | Geänderte Pixel | Fenster in ms | PNG in ms |
| --- | ---: | ---: | ---: | ---: |
| Weg | 5 → 6 | 30749 | 73,51 | 485,30 |
| Steg | 6 → 7 | 43076 | 78,31 | 526,02 |
| Fels | 7 → 8 | 9827 | 73,01 | 491,10 |

Der P95 über 30 Änderungen im offenen Editor betrug 71,38 ms, die Streuung
der VRAM-Gruppenmediane 0 Bytes. 30 neue `rendercheck`-Prozesse mit aktiver
Bewegung brauchten am P95 420,01 ms für jeweils alle drei Ansichten.

| 1920 × 1080, 4× MSAA, GTAO an | FPS | GPU P95 ms | Frame P99 ms | Simulation P95 ms | Vorbereitung P95 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Lauf 1 | 442,90 | 2,400 | 2,854 | 0,076 | 0,056 |
| Lauf 2 | 426,54 | 2,502 | 3,121 | 0,081 | 0,064 |
| Lauf 3 | 416,23 | 2,485 | 2,918 | 0,082 | 0,076 |

Je 300 Aufwärmbilder und 1800 bewegte Bilder, abwechselnd mit einem
Kontrolllauf ohne GTAO. Kein Bild über 33,33 ms. Spitzenbelegung
487,5 MiB, mindestens 7,40 GiB Reserve. Höchste P95-Werte je Pass in
Millisekunden waren 0,006 für Culling, 0,103 für Schatten, 1,627 für die
Szene, 0,350 für Wasser mit Reflexion und 0,674 für die Nachbearbeitung.
Die getrennten Validierungsläufe meldeten 0 Fehler und 0 Warnungen.
Der absichtliche Synchronisationskonflikt im Gerätetest wurde erkannt.

Der native GTAO-Pass verteilt ab 1080p die äußeren Tiefenabfragen auf
gegenüberliegende Horizonte. Pro Pixel bleiben 16 Abfragen einschließlich
beider naher Abstände je Seite. Der Abgleich mit der dichteren Variante
mit fünf Richtungen und acht Abständen pro Seite ergab eine mittlere
absolute Abweichung von 0,01563 RGB8-Stufen. 540p und 720p behalten die
dichte Variante.

## Nachprüfen

Die folgenden Befehle wurden im Projektverzeichnis ausgeführt. Die
Ausgabeordner der Grafikprüfungen müssen beim Start jeweils neu sein.
Der Starthelfer unter `runs/` ist eine ausführbare Kopie des Beispiels.
Für statische Bilder wird `--tick 0` gesetzt. Für den Film läuft die Uhr frei.

```sh
python3 scripts/setup_deps.py --verify-only
python3 scripts/setup_pbr.py --verify-only
cmake --preset release
cmake --build --preset release -j 12
python3 scripts/wind_doctor.py
cmake --build --preset release --target format-check
ctest --preset release -j 6 --output-on-failure
ctest --preset release -R 'placement\.(layout|bridge_run|bridge_replay|contact_impulse)' -V
runs/spieltest-wind5/start.sh --frames 12
runs/spieltest-wind5/start.sh --draw --frames 12
python3 -B scripts/verify_bridge.py --out runs/wind5/bridge --clip --bench
python3 -B scripts/check_bridge_evidence.py runs/wind5/bridge
python3 -B scripts/render_reference.py --out runs/wind5-reference --samples 512
python3 -B scripts/verify_pbr.py --out runs/wind5/pbr --reference runs/wind5-reference --clip --benchmark
python3 -B scripts/verify_editor.py --out runs/wind5/editor --clip --bench
python3 -B scripts/check_editor_evidence.py --out runs/wind5/editor
python3 -B scripts/verify_cpu.py -j 10 --out runs/wind5/checks/cpu.json
python3 -B scripts/tidy.py clang-tidy build/release -j 8 --report runs/wind5/checks/tidy.json
python3 scripts/verify_cpu.py --privacy-only
```

Der [WIND-5-Lauf](../../scripts/verify_bridge.py) beginnt mit den
Messungen an den drei Kameras und drei Fenstergrößen. Für diese kurze
Prüfung allein `--preflight` verwenden. Die vollständige
[Offline-Prüfung](../../scripts/check_bridge_evidence.py) kontrolliert
auch den Inhalt des dekodierten Videos und die einzelnen GPU-Läufe.
Die Einzelbefehle einschließlich `rendercheck`, Eingabedateien, erwarteter
Negativtests und Exitcodes stehen in `bridge/commands.json`.
Fehlerhafte Anker und Kollisionen liefern im CLI 2. Die absichtlich
veränderten Belege für fehlenden Clip, falsche Pixelzahl, Stopp-Drift,
falsche Fallhöhe und falsche FPS werden jeweils mit 3 abgewiesen.

Der Release-Test umfasste 51 CTests. Der Vergleich mit der WIND-2-Referenz
(512 Samples) und die 30 Kaltstarts erreichten einen Kaltstart-P95 von
533,75 ms. WIND-4 erreichte 472,2–506,6 FPS und höchstens 2,191 ms GPU-P95
mit GTAO. Beide Regressionstests bestanden einschließlich der
Bewegungsprüfungen. Der Geländetest für WIND-3 und die 30 inkrementellen
Builds laufen beim Erstellen des Abnahmebündels mit `--terrain`.
Das Bündel bleibt lokal. Darin liegen die vollständigen Ausgaben unter
`evidence/`, der Geländetest unter `proof/` und die Messwerte für
den Neuaufbau in `rebuild.json`.
