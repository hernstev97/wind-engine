# Unabhängiges Gutachten – Prüfer B (WIND-1, Runde 1)

**Urteil: `PASS WITH NOTES`**

**Prüfgegenstand & Stand**
- Geprüfter Git-Baum (Index): `8b83ae28d2a3504e155a9883cf308409e3e8b9bc` (ohne ungestagte Änderungen gegenüber Index), Basis-Commit (`HEAD`): `e918654fa1c832492bd9fe83bceb53743f26b845`.
- Laufbezogene Binär-Hashes laut `runs/wind-1/checks.json:2-6` und `runs/wind-1/capture.json:12-16`:
  - `rendercheck`: `06094fb71b15251a9996c74379141620afae00ea277e60d8463adc290f20de1e` (`fnv1a64:533ed98a07cf530a` in `runs/wind-1/before/report.json:27`, `runs/wind-1/after/report.json:27`)
  - `wind_editor`: `e0aff96883f718ba22b3e4bf0c8705e4748ceadac407a4e17cb1b8a817dca2f4` (`fnv1a64:be8338fbde5a9ecc` in `runs/wind-1/editor/report.json:27`)
  - `worldctl`: `a15c499f155f004ff961ffd516066ada41175b5de8f2e38f85c3d5c1da78508a`
- Prüfmodus: Nur lesend, 0 % GPU, keine Builds, keine Änderungen, keine Ausführung von Engine oder Tests; eigene direkte Bildbetrachtung aller relevanten PNGs und Video-Frames plus Nachprüfung der `.bin`-Puffer, Hashes, Rohprotokolle und Messskripte.

---

## 1. Blocker

**Keine Blocker festgestellt.** Alle für die Grundlagen-Testszene WIND-1 geforderten visuellen, geometrischen, messtechnischen und Negativtest-Nachweise sind durch echte Bilddaten, Rohpuffer, Hash-Ketten und Rohprotokolle belegt.

---

## 2. Geprüfte Nachweise (Bestanden)

### 2.1 Eigenständige Bildprüfung: 3D-Geometrie, Projektion, Bildqualität & sichtbare Veränderung

Alle PNGs wurden direkt im Bildbetrachter geöffnet und visuell sowie gegen die Referenz (`docs/reference/calibration.md:1-26`, `docs/reference/calibration.svg:1-37`, `examples/calibration/views.json:1-8`, `examples/calibration/scene.json:1-9`) und `.bin`-Puffer geprüft:

- **Eigenständig identifizierte sichtbare Veränderung (`before` → `after`):**
  - In `runs/wind-1/before/view-0/rgb.png` steht der kürzere **türkis/cyan-beringte Vermessungsmarker** (`east`, Objekt-ID `1079210556`, Position `[2280, 350, 0]` mm) im rechten Vordergrund rechts neben dem Turbinensockel.
  - In `runs/wind-1/after/view-0/rgb.png` ist genau dieser türkis-beringte Marker in den linken Hintergrund versetzt worden (`[-2550, 1900, 0]` mm laut `runs/wind-1/scene.json:27-36`), hinter dem größeren orange-beringten Marker (`west`, ID `1793673646`) und links hinter dem Turm.
  - **Visuelle und metrische Folgewirkungen sind in allen drei Ansichten konsistent:**
    - `view-0` (`before/view-0/rgb.png` vs. `after/view-0/rgb.png`): Der Marker schrumpft perspektivisch korrekt (4359 → 2355 ID-Pixel; 427 → 261 Cyan-Pixel), weil seine lineare Kameraraumtiefe von `[10.352..11.005] m` (Mittel `10.499 m`) auf `[13.810..14.396] m` (Mittel `13.951 m`) steigt. Sein alter Bodenschatten rechts verschwindet und gibt den vollständigen Rotor-Bodenschatten frei; am neuen Standort entsteht ein passender Schatten nach rechts hinten.
    - `view-1` (Gegenansicht, `before/view-1/rgb.png` vs. `after/view-1/rgb.png`): Der türkise Marker wandert von rechts hinter dem Turm (`[11.282..11.916] m`, 2102 px) nach links mittel-nah neben/hinter dem nahen orange-beringten Marker (`[9.280..9.920] m`, 3367 px); der Fuß des nahen Markers (`west`) ist dank 38°-FOV (`examples/calibration/views.json:5`, `docs/reference/calibration.md:17-18`) vollständig unbeschnitten sichtbar.
    - `view-2` (erhöhte Aufsicht, `before/view-2/rgb.png` vs. `after/view-2/rgb.png`): Der Marker wandert von rechts (`cx=646.4, cy=340.5`, 2786 px, Mittel `10.652 m`) nach links oben (`cx=344.0, cy=227.7`, 1995 px, Mittel `12.386 m`).
- **3D-Geometrie, Z-up-Projektion und Bildqualität:**
  - Die 3-Blatt-Turbine (`tower`, ID `1422345314`; beweglicher Rotor, ID `3569828962 = 1422345314 | 0x80000000`) entspricht `docs/reference/calibration.md:8-15`: gestufter runder Sockel mit 12 Bolzen und orangefarbenem Ring, konischer elfenbeinfarbener Turm, Gondel, Nabe auf `2.22 m`, Blatt-Radius `1.65 m`, vermilionfarbene Blattspitzen, oberes Blatt bei Tick 0 im Rotor-XZ-Koordinatensystem um `+15°` im Uhrzeigersinn gedreht (`engine/render_vk/src/geometry.cpp:244`, `engine/render_vk/src/geometry.hpp:71`, `engine/render_vk/include/wind/render/renderer.hpp:61`).
  - Die analytische Nachprojektion der 3D-Weltkoordinaten (`east`, `west`, Nabe `[0, 0, 2.22]`) durch die drei Kameraposen aus `examples/calibration/views.json:3-7` deckt sich in allen sechs Ansichten (`before`/`after` × `view-0..2`) mit den gemessenen ID-Schwerpunkten und mittleren Tiefenwerten.
  - 4× MSAA (`samples: 4`), saubere Silhouetten ohne Z-Fighting, fehlende Flächen oder invertierte Normalen; dunkles triplanares Metrik-Bodenraster (`engine/render_vk/shaders/scene.slang:111-118`) mit sanftem Horizont-Nebel und Oberlicht von links oben (`scene.slang:61`).
  - Debug-Pässe (`runs/wind-1/after/view-0/albedo.png`, `normal.png`, `roughness.png`, `lighting.png`) sind aktiv und plausibel (`normal.png` bestätigt konsistente Z-up-Normalen auf der Bodenebene).
  - Schatten-Toggle (`runs/wind-1/shadows-off/view-0/rgb.png`, `runs/wind-1/shadows-off/report.json:66`, `runs/wind-1/checks.json:194-198`): Alle Bodenschatten entfallen sauber (`[22569, 12222, 18153]` geänderte RGB-Pixel über `view-0..2`), während `depth.f32.bin`, `id.u32.bin`, `albedo.png` und `normal.png` hash-identisch bleiben.
- **Verdeckung & Tiefenordnung:**
  - In `runs/wind-1/before/view-1/{rgb,depth,id}.png` verdeckt die Spitze des unteren rechten Rotorblatts sauber den oberen linken Rand des türkisen Markers (`before/view-1/{depth.f32,id.u32}.bin`: 8/8 angrenzende Rotor-/Marker-Randpixel haben den Rotor näher bei Mittel `10.141 m` vs. Marker `11.486 m`).
  - In `runs/wind-1/after/view-2/{rgb,depth,id}.png` verdeckt das linke Rotorblatt sauber die rechte untere Basis des verschobenen türkisen Markers (`after/view-2/{depth.f32,id.u32}.bin`: 24/24 angrenzende Randpixel haben den Rotor näher bei Mittel `9.680 m` vs. Marker `12.477 m`).
- **Linear-Tiefenplausibilität (`depth.png` und `depth.f32.bin`):**
  - Alle sechs `depth.f32.bin`-Puffer sind zu 100 % endlich (`finite=True`), exakt konsistent mit dem Himmel (`(z == 0) == (id == 0)`), decken realistische metrische Bereiche ab (`view-0`: `9.01..52.81 m`, `view-1`: `7.10..52.92 m`, `view-2`: `8.10..19.32 m`, kein Himmel in `view-2`) und liegen beim analytischen Bodenebenen-Abgleich (`Z=0`) bei P99-Fehlern von `0.0185 m` (`view-0`), `0.0269 m` (`view-1`) und `0.0092 m` (`view-2`) (`runs/wind-1/feedback.json:27,43,59,83,99,115`, `scripts/verify_gpu.py:69-85`).
  - Die Falschfarben-PNGs `depth.png` nutzen durchgängig dieselbe feste Metrik-Skala (`4.0..18.0 m`, Schwarz für Himmel, `tools/capture/output.cpp:113-125`), sodass nahe Objekte (`west` in `view-1`, obere Blattspitze in `view-2`) warm orange und entfernte Objekte (`east` nach Verschiebung in `view-0`) klar dunkler/blauer erscheinen.
- **Getrennte, stabile Objekt-IDs (`id.png` und `id.u32.bin`):**
  - Genau 5 Nicht-Null-IDs (`1` Boden, `1079210556` `east`, `1422345314` `tower`, `1793673646` `west`, `3569828962` beweglicher Rotor) plus `0` (Himmel).
  - Durch `VK_RESOLVE_MODE_SAMPLE_ZERO_BIT` (`engine/render_vk/src/scene_pass.cpp:181-185`) entstehen keinerlei gemischte MSAA-Rand-IDs. Jede ID besitzt in allen sechs `id.png`-Ansichten exakt eine unveränderliche, eindeutig getrennte RGB-Farbe (`0→(0,0,0)`, `1→(39,57,78)`, `1079210556→(55,240,240)`, `1422345314→(55,100,240)`, `1793673646→(142,55,240)`, `3569828962→(240,195,55)`), die vor und nach der Szenenänderung stabil bleibt.

### 2.2 Bewegungsnachweis (`motion/first.png`, `motion/middle.png`, `motion/window.mp4`, `motion/window.json`)

- `runs/wind-1/motion/window.mp4` (`960×540`, H.264, `24 fps`, `48` Frames, `2.0 s`) zeigt bei direkter Frame-Prüfung (`00:00.000`, `00:00.500`, `00:01.000`, `00:01.500`) sowie im Vergleich `motion/first.png` (Frame 0) vs. `motion/middle.png` (Frame 24, `19768` geänderte Pixel im Szenenbereich `y ∈ [70:460]`) eine kontinuierliche Rotation aller drei Rotorblätter inklusive mitwanderndem Bodenschatten im laufenden Editorfenster.
- `runs/wind-1/motion/window.json:1` belegt `presented_frames: 123`, `motion_tick: 121`, `validate_sync: true`, `validation_errors: 0`, `sync_errors: 0`; `runs/wind-1/motion/window.stderr` ist leer.
- In den Offscreen-Läufen (`runs/wind-1/before/report.json:18,41,62`, `runs/wind-1/after/report.json:18,41,62`) verschiebt der Rotor über `motion_sample_ticks: 3` (bei 60 Ticks/s) die Blattspitze um `tip_displacement_m: 0.1296 m` und ändert `changed_moving_pixels: 4866` sichtbare ID-+RGB-Pixel (`tools/capture/output.cpp:253-267`).

### 2.3 Nachweiskette für Revision, Fenster/PNG-Identität, Positionsprüfung und zwei Gesamtzeiten

- **Gleiche Szenenrevision in Fenster und frisch gerendertem, dekodiertem PNG:**
  - Vorher: `worldctl validate` (`runs/wind-1/checks.json:80-89`), `runs/wind-1/before/report.json:204` und das sichtbare HUD in `runs/wind-1/window-before.png` (`Szene fnv1a64:a210e44f47d93f62`) stimmen exakt überein.
  - Nachher: `worldctl validate` (`runs/wind-1/checks.json:151-161`), `runs/wind-1/editor/report.json:120`, `runs/wind-1/after/report.json:204` und das sichtbare HUD in `runs/wind-1/window-after.png` (`Szene fnv1a64:2e0a398705ede5d9`) stimmen exakt überein.
  - Pixelgenaue Übereinstimmung (eigenständig nachgeprüft):
    - `window-before.png[70:460] == before/view-0/rgb.png[70:460]` (`0` abweichende Pixel); alle `28409` Differenzen liegen ausschließlich in den beiden ImGui-Overlay-Boxen (`y=14..54, x=14..527` und `y=495..525, x=14..254`).
    - `window-after.png[70:460] == after/view-0/rgb.png[70:460]` (`0` abweichende Pixel); alle `32506` Differenzen liegen ausschließlich in den beiden ImGui-Overlay-Boxen (`y=14..54, x=14..527` und `y=478..525, x=14..254`).
    - `editor/view-0/window.png == editor/view-0/rgb.png == after/view-0/rgb.png` (`0` abweichende Pixel, `fnv1a64:1bf441ac364aaa22`), ebenso identische `depth.f32.bin` und `id.u32.bin` (`scripts/verify_gpu.py:258-262`).
  - Frisch gerendertes, dekodiertes PNG: `tools/capture/output.cpp:150-164` kodiert und dekodiert jedes geschriebene PNG unmittelbar per `lodepng::decode` gegen den Render-Puffer; `scripts/verify_gpu.py:39-43,249,258-259` dekodiert `after/view-0/rgb.png` und `editor/view-0/window.png` zusätzlich per Pillow (`RGB`, `960×540`, `PNG`) nach dem frischen `rendercheck`-Prozesslauf. Alle SHA-256-Hashes in `runs/wind-1/feedback.json` und alle FNV1a64-Hashes in `before`/`after`/`editor/report.json` wurden gegen die Dateien auf Platte verifiziert (`0` Abweichungen).
  - Hot-Reload-Schutz gegen fehlerhafte Revisionen: `scripts/verify_gpu.py:219-227` und `runs/wind-1/editor/report.json:63,66` belegen `rejected_reloads: 2` (ungültiges Schema `999` + unbekanntes Prefab `"missing"`, altes Bild bleibt pixelgenau erhalten) vor dem akzeptierten Reload (`scene_reloads: 1`).
- **Positionsprüfung per Pixel und ID (`runs/wind-1/feedback.json:5-22,74-80`, `scripts/verify_gpu.py:51-66,281-294`):**
  - RGB-Cyan-Maske (`view-0`, `y ∈ [70:460]`): Schwerpunkt `(687.41, 411.72)` → `(376.97, 319.07)`, Verschiebung **`323.97 px`** (`> 250 px`), `window_centroid` in `window-before.png` und `window-after.png` stimmt auf `0.0 px` exakt überein.
  - UInt32-ID-Puffer (`id == 1079210556`): Schwerpunkt `(686.98, 434.25)` → `(377.53, 336.74)`, Verschiebung **`324.46 px`** (`> 250 px`), `> 97 %` Überdeckung zwischen Cyan-RGB-Pixeln und ID-Maske, `0` Überlappung zwischen alter und neuer Marker-Maske (kein Ghosting), `west` (`1793673646`) und `tower` (`1422345314`) pixelgenau unverändert.
- **Zwei getrennte Gesamtzeiten (`runs/wind-1/feedback.json:2-3`, `scripts/verify_gpu.py:229-250`):**
  - `e2e_change_to_window_ms`: **`72.10 ms`** (atomarer Szenen-Write bis zum Sichtbarwerden der neuen Marker-Pixel im gemappten X11-Editorfenster via `XGetImage`, `scripts/window_probe.py:48-60`).
  - `e2e_change_to_png_ms`: **`1180.92 ms`** (vom selben Änderungszeitpunkt über Fenster-Sichtbarkeit, sauberes Editor-Beenden inkl. Editor-Readback/PNG-Write und Lock-Freigabe bis zum abgeschlossenen, validierten Cold-`rendercheck`-Lauf `after` und Pillow-PNG-Dekodierung).
  - Ergänzend belegen `runs/wind-1/reloads.json:380-417` (30 Live-Reloads: P95 `79.93 ms <= 250 ms`, `drift_bytes: 0`, VRAM konstant `117,964,800 B`) und `runs/wind-1/capture.json:712-716` (30 Cold-Starts, Warmup ausgeschlossen: P95 `621.42 ms < 2000 ms`, 30 eindeutige `world_hash`- und `rgb_sha256`-Werte, Peak `105,119,744 B`, min. Headroom `8,189,771,776 B`) die Zielwerte.

### 2.4 Rohprotokolle der Negativtests vs. reguläre Läufe

- **Prozesskonkurrenz (`GPU_BUSY`):**
  - `runs/wind-1/GPU_BUSY.json:19-55`, `runs/wind-1/GPU_BUSY.stderr.txt:1`, `runs/wind-1/checks.json:109-117`: Ausgelöst gegen einen tatsächlich laufenden `wind_editor` (`scripts/verify_gpu.py:214-217`, OS-`flock` in `engine/platform_pc/src/gpu_lock.cpp:12-28`). Bricht sofort vor jeder Vulkan-Initialisierung ab (`exit_code: 5`, `code: "GPU_BUSY"`, `device: ""`, `budget_checks: 0`, `allocation_bytes: 0`, `elapsed_ms: 0.099 ms`, Wall-Time `1.91 ms < 2000 ms`, `stderr`: `GPU_BUSY Cannot acquire GPU lock`, Zielordner `runs/wind-1/busy` nicht angelegt).
  - Vergleich zu regulären Läufen (`before`/`after/report.json`): Dort greift der Lock, `device: "NVIDIA GeForce RTX 4070 Ti"`, `budget_checks: 22`, `allocation_bytes: 84,606,976 B`, `exit_code: 0`. → **Echter Negativtest.**
- **Speichergrenze (`VRAM_CAP`):**
  - `runs/wind-1/VRAM_CAP.json:1-59`, `runs/wind-1/VRAM_CAP.stderr.txt:1`, `runs/wind-1/checks.json:37-47`: `rendercheck --validate --max-vram-mb 1` (`vram_cap_bytes: 1,048,576 B`) auf realer RTX 4070 Ti mit `budget_source: "VK_EXT_memory_budget"`, `budget_checks: 2`, `vram_used_bytes: 196,608 B`, `allocation_bytes: 0`, **`rejected_bytes: 2,457,600 B`** (`196,608 + 2,457,600 > 1,048,576`), abgelehnt im `vkAllocateMemory`-Interceptor (`engine/render_vk/src/budget.cpp:113-128`), `exit_code: 4`, `code: "VRAM_CAP"`, `validation_errors: 0`, `elapsed_ms: 145.41 ms` (`149.57 ms` Wall), `stderr`: `VRAM_CAP Local memory cap or 1 GiB headroom would be violated`.
  - Vergleich zu regulären Läufen: `vram_cap_bytes: 4,294,967,296 B`, `allocation_bytes: 84,606,976 B`, `vram_used_bytes: 105,119,744 B`, `rejected_bytes: 0`, `exit_code: 0`. → **Echter Negativtest der Budget-Durchsetzung.**
- **Fehlende Barriere mit Khronos-Synchronisationsvalidierung (`SYNC_HAZARD` + `VALIDATION_MISSING`):**
  - `runs/wind-1/SYNC_HAZARD.json:1-59`, `runs/wind-1/SYNC_HAZARD.stderr.txt:1-8`, `runs/wind-1/checks.json:27-35`: `rendercheck --test-sync-hazard` aktiviert `VK_LAYER_KHRONOS_validation` mit `validate_sync=true` (`engine/render_vk/src/device.cpp:101-125`), zeichnet zwei überlappende `vkCmdFillBuffer`-Aufrufe ohne Transfer-Write→Transfer-Write-Barriere auf (`device.cpp:277-293`) und fängt die echte Khronos-Diagnose in `SYNC_HAZARD.stderr.txt:1-8` ab (`WRITE_AFTER_WRITE hazard detected ... VK_ACCESS_2_TRANSFER_WRITE_BIT at VK_PIPELINE_STAGE_2_CLEAR_BIT ... offset = 0, size = 4096`), `exit_code: 3`, `code: "SYNC_HAZARD"`, `validate_sync: true`, `sync_errors: 1`, `validation_errors: 1`, `validation_message_id: "SYNC-HAZARD-WRITE-AFTER-WRITE"`.
  - Ergänzend schließt `runs/wind-1/VALIDATION_MISSING.json` + `VALIDATION_MISSING.stderr.txt` (`exit_code: 5`, `device: ""`, `validate_sync: false` bei leerem `VK_LAYER_PATH`) stillen Fallback ohne Validation-Layer aus.
  - Vergleich zu regulären validierten Läufen (`before`, `after`, `editor`, `shadows-off`, `motion/window.json`): alle `validate_sync: true`, `validation_errors: 0`, `validation_warnings: 0`, `sync_errors: 0`, `validation_message_id: ""`, `exit_code: 0`. → **Echter Negativtest der Synchronisationsvalidierung.**
- **Weitere geprüfte Negativtests:** `runs/wind-1/INACTIVE_MOTION.json` (`--no-motion`, exit `3`), `runs/wind-1/OCCLUDED.json` (Rotor unter Boden `[0, 0, -6000] mm` laut `runs/wind-1/hidden.json:10-14`, exit `3`, kein Output publiziert), `runs/wind-1/INVALID_INPUT.json` (`--max-vram-mb 4097`, exit `2`), `runs/wind-1/OUTPUT_EXISTS.json` (exit `2`, bestehende Daten unberührt).

---

## 3. Hinweise (Nicht-blockierende Befunde)

1. **`runs/wind-1/motion/first.png` (und `motion/window.mp4` Frame 0) ohne ImGui-Overlay:**
   - **Befund:** `runs/wind-1/motion/first.png` stimmt bitgenau (`0` abweichende Pixel) mit dem Offscreen-Bild `runs/wind-1/before/view-0/rgb.png` überein und enthält noch keine Editor-UI, während ab Frame 1 von `motion/window.mp4` sowie in `runs/wind-1/motion/middle.png` (Frame 24) Toolbar und Revisions-Badge sichtbar sind.
   - **Ursache:** `apps/wind_editor/main.cpp:225-256` nutzt `ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings` (Dear ImGui blendet neue Auto-Resize-Fenster im allerersten Layout-Frame aus), und `scripts/window_probe.py:78` wartet bei `record()` nur auf `np.ptp(p) > 160` statt (wie `scripts/verify_gpu.py:213`) auf das sichtbare UI-Badge.
   - **Auswirkung:** 1-Frame-UI-Flackern beim Start; `motion/first.png` allein zeigt noch keine UI, obwohl `motion/middle.png` und `motion/window.mp4` (Frames 1–47) die Live-UI + Bewegung klar belegen.

2. **1-Frame-Höhennachlauf der unteren Revisions-Box in `runs/wind-1/window-after.png`:**
   - **Befund:** Die untere UI-Box belegt in `window-after.png` `y=478..525` statt `y=495..525` in `window-before.png`, mit einer sichtbaren Leerzeile unter `Szene fnv1a64:2e0a398705ede5d9`.
   - **Ursache & Auswirkung:** Typischer 1-Frame-`AlwaysAutoResize`-Nachlauf von Dear ImGui unmittelbar nach dem Löschen der `Abgelehnt ...`-Fehlerzeile (`apps/wind_editor/main.cpp:251-256`). Rein kosmetisch; belegt forensisch sogar, dass `window-after.png` exakt im ersten gültigen Frame nach den beiden abgelehnten Reloads aufgezeichnet wurde.

3. **`runs/wind-1/editor/view-0/window.png` enthält systembedingt kein UI-Overlay:**
   - **Befund:** `editor/view-0/window.png` zeigt nur die 3D-Szene ohne Toolbar/Badge (`0` Pixel Differenz zu `after/view-0/rgb.png`), da `Presenter::compose` (`engine/render_vk/src/presenter.cpp:173-204`) das Swapchain-Image nach dem Scene-Blit, aber *vor* dem ImGui-Overlay-Pass zurückliest.
   - **Auswirkung:** Kein Defekt, sollte aber terminologisch klar getrennt bleiben: `editor/view-0/window.png` beweist die Swapchain-Szenenidentität, während das vollständige Editorfenster mit UI über die externen X11-Aufnahmen `window-before.png` und `window-after.png` belegt ist.

4. **Abweichender Hash der aktuell auf Platte liegenden `build/release/bin/wind_editor`-Datei:**
   - **Befund:** `build/release/bin/rendercheck` und `build/release/bin/worldctl` stimmen per SHA-256 exakt mit `runs/wind-1/checks.json:2-6` überein (`rendercheck` zudem per FNV1a64 mit `before`/`after/report.json`). Die Datei `build/release/bin/wind_editor` hat hingegen einen neueren Änderungszeitstempel als `runs/wind-1/*` und einen abweichenden SHA-256 (`7341cc13...` statt `e0aff968...` in `runs/wind-1/checks.json:4` und `fnv1a64:be8338fbde5a9ecc` in `runs/wind-1/editor/report.json:27`).
   - **Auswirkung:** Die Rohdaten in `runs/wind-1/` sind untereinander (`checks.json`, `capture.json`, `editor/report.json`, `reloads/report.json`) vollständig konsistent; für spätere Nachläufe ist sicherzustellen, dass `runs/wind-1/` und das Artefakt-Binärverzeichnis synchron bleiben.

5. **Kleinere Prüflücken und Protokoll-Details in `scripts/verify_gpu.py`:**
   - `scripts/verify_gpu.py:287-289` prüft die pixelgenaue Unveränderlichkeit zwischen `before` und `after` für `west` und `tower`, nicht explizit für die Rotor-ID `3569828962` (eigene `.bin`-Nachprüfung bestätigte aber auch dort identische `10459` Pixel und Schwerpunkt `(468.1, 241.9)` bei `tick=0`).
   - Im Eintrag für `wind_editor` in `runs/wind-1/checks.json:139-150` fehlt das Feld `"ms"` (`scripts/verify_gpu.py:253-254`), während `runs/wind-1/editor/report.json:23` `elapsed_ms: 925.04 ms` dokumentiert.
   - `e2e_change_to_png_ms` (`1180.92 ms`, `scripts/verify_gpu.py:229-250`) misst kumulativ ab demselben `start` wie `e2e_change_to_window_ms` (`72.10 ms`) und schließt Editor-Beenden, Editor-Readback/PNG-Write sowie den validierten 3-View-`rendercheck`-Lauf mit ein; die Zahl ist damit eine konservative Obergrenze, keine isolierte reine Offscreen-Latenz.
   - `runs/wind-1/after/view-0/lighting.png` zeigt leichtes Schattenkarten-Aliasing bzw. feine Bias-Streifen an der Kante des unteren rechten Rotorblatts (im finalen `rgb.png` unauffällig).

---

## 4. Explizite Einschränkungen dieser Prüfung

- **Keine Ausführung, kein Build, 0 % GPU:** Gemäß Prüfauftrag wurden weder `rendercheck`, `wind_editor`, `worldctl` noch CPU-Unit-Tests ausgeführt und keine eigenen Laufzeitmessungen erzeugt. Alle Laufzeit- und Validierungszahlen stammen aus den vorgelegten Rohdaten unter `runs/wind-1/`, deren Konsistenz über Hash-, Bild-, `.bin`- und Quellcode-Analyse überprüft wurde.
- **Abgrenzung der Negativtest-Tiefe:**
  - `SYNC_HAZARD` prüft eine synthetische `vkCmdFillBuffer`-WAW-Gefahr beim Command-Buffer-Recording (`engine/render_vk/src/device.cpp:277-293`, ohne Queue-Submit), nicht eine weggelassene Barriere im produktiven `ScenePass`.
  - `VRAM_CAP` prüft das Budget-Limit über das reduzierte Cap `--max-vram-mb 1` beim Erst-Allokationsversuch (`allocation_bytes: 0`), nicht das Ausschöpfen der realen `4 GiB`-Grenze, der `< 1 GiB`-Restbudget-Grenze oder einen Hot-Reload-OOM im laufenden `wind_editor`.
  - Das Einfrieren der Bewegung wurde im GPU-Negativtest `INACTIVE_MOTION` per `--no-motion`-Flag (`tools/capture/application.cpp:251`) geprüft; ein separater GPU-Nachweis für `op: "stop"` bzw. den `Stopp`-Button im Editor liegt unter `runs/wind-1/` nicht vor.
- **Uncommitted Worktree-Stand:** Der geprüfte Stand liegt als gestagter Index (`8b83ae28d2a3504e155a9883cf308409e3e8b9bc`) über `HEAD` `e918654fa1c832492bd9fe83bceb53743f26b845`, nicht als eigener Git-Commit.

---

**Abschließendes Votum:** **`PASS WITH NOTES`** — Die vorgelegten Bild-, Puffer-, Mess- und Negativtest-Nachweise für WIND-1 sind echt, konsistent und belegen die Grundlagen-Testszene sowie den Fenster-/Offscreen-Nachweis vollständig; es bestehen keine Blocker, lediglich die oben dokumentierten Hinweise und methodischen Einschränkungen.
