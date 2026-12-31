# Wind Engine — Dokumentationsseite (`docs-site/`)

Eigenständige HTML-Dokumentation der Wind Engine auf Basis von [Astro](https://astro.build) und [Starlight](https://starlight.astro.build) in einfacher deutscher Sprache.

## Voraussetzungen

- Node.js 20+ (getestet mit Node 26) und `npm` (oder `pnpm`)
- Optional Python 3.12+ mit Pillow (`PIL`) zum erneuten Erzeugen der Diagramme und Asset-Vorschaubilder

## Lokal starten und bauen

Alle Befehle werden im Ordner `docs-site/` ausgeführt:

```sh
cd docs-site
npm install
npm run dev      # Entwicklungsserver unter http://127.0.0.1:5430/
```

Für einen vollständigen Produktiv-Build und die Typ-/Link-Prüfung:

```sh
cd docs-site
npm run check    # Astro- und TypeScript-Prüfung
npm run build    # Statisches HTML nach docs-site/dist/
npm run preview  # Gebaute Seite unter http://127.0.0.1:5431/ ansehen
```

## Hilfsskripte (`scripts/`)

| Skript | Zweck |
| --- | --- |
| `scripts/generate_diagrams.py` | Erzeugt die technischen SVG-Grafiken unter `src/assets/diagrams/` |
| `scripts/prepare_assets.py` | Kopiert vorhandene Repo-Bilder, erzeugt verkleinerte PNG-Vorschaubilder für Assets und prüft das Asset-Inventar auf Vollständigkeit |

## Aufbau von `docs-site/`

| Pfad | Inhalt |
| --- | --- |
| `astro.config.mjs` | Starlight-Konfiguration, deutsche Spracheinstellungen und Sidebar-Struktur |
| `src/content/docs/` | Alle Dokumentationsseiten als MDX |
| `src/assets/` | Kopierte Repo-Bilder, generierte SVG-Diagramme und Asset-Vorschaubilder |
| `src/components/` | Wiederverwendbare Astro-Komponenten (`PageMeta`, `Screenshot`, `AssetThumb`, `HomeCard`, `Hero`, `Footer`) |
| `src/styles/` | Schriftart (`fonts.css`) und dunkles Wind-Engine-Theme (`theme.css`) |
| `scripts/` | Python-Hilfsskripte zum Erzeugen und Prüfen von Abbildungen |
