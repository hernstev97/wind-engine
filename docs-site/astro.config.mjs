import starlight from '@astrojs/starlight';
import { defineConfig } from 'astro/config';
import mermaid from 'astro-mermaid';

export default defineConfig({
  trailingSlash: 'ignore',
  integrations: [
    mermaid({
      theme: 'dark',
      autoTheme: true,
    }),
    starlight({
      title: 'Wind Engine',
      description:
        'Vollständige, verständliche Dokumentation der Wind Engine (C++20, Vulkan 1.3, Jolt Physics, Slang) — für Menschen ohne Engine-Vorwissen und für Coding-Agenten.',
      defaultLocale: 'root',
      locales: {
        root: {
          label: 'Deutsch',
          lang: 'de',
        },
      },
      logo: {
        light: './src/assets/logo-light.svg',
        dark: './src/assets/logo-dark.svg',
        replacesTitle: true,
        alt: 'Wind Engine',
      },
      favicon: '/favicon.svg',
      lastUpdated: false,
      customCss: ['./src/styles/fonts.css', './src/styles/theme.css'],
      components: {
        Hero: './src/components/Hero.astro',
        Footer: './src/components/Footer.astro',
      },
      expressiveCode: {
        themes: ['github-dark-dimmed', 'github-light'],
        useStarlightUiThemeColors: false,
        styleOverrides: {
          borderRadius: 'var(--we-radius)',
          borderColor: 'var(--we-border)',
          borderWidth: '1px',
          codeBackground: 'var(--we-code-bg)',
          codeFontFamily: 'var(--we-mono)',
          codeFontSize: '0.82rem',
          codeLineHeight: '1.68',
          codePaddingBlock: '0.85rem',
          codePaddingInline: '1rem',
          uiFontFamily: 'var(--__sl-font)',
          uiFontSize: '0.82rem',
          focusBorder: 'var(--we-focus-ring)',
          frames: {
            shadowColor: 'transparent',
            frameBoxShadowCssValue: 'none',
            editorBackground: 'var(--we-code-bg)',
            terminalBackground: 'var(--we-code-bg)',
            editorTabBarBackground: 'var(--we-bg-app)',
            editorTabBarBorderColor: 'var(--we-border)',
            editorTabBarBorderBottomColor: 'var(--we-border)',
            editorActiveTabBackground: 'var(--we-code-bg)',
            editorActiveTabForeground: 'var(--we-text)',
            editorActiveTabIndicatorBottomColor: 'var(--we-accent)',
            terminalTitlebarBackground: 'var(--we-bg-app)',
            terminalTitlebarForeground: 'var(--we-text-muted)',
            terminalTitlebarBorderBottomColor: 'var(--we-border)',
          },
        },
      },
      sidebar: [
        {
          label: 'Einstieg & Grundlagen',
          items: [
            { label: 'Startseite', slug: '' },
            { label: 'Überblick und Ziele', slug: 'grundlagen/ueberblick-und-ziele' },
            { label: 'Architektur', slug: 'grundlagen/architektur' },
            { label: 'Abläufe Schritt für Schritt', slug: 'grundlagen/ablaeufe' },
          ],
        },
        {
          label: 'Systeme der Engine',
          items: [
            { label: 'Welt & Weltformat', slug: 'systeme/welt-und-weltformat' },
            { label: 'Befehlssystem', slug: 'systeme/befehlssystem' },
            { label: 'Physik (Jolt, Z-up)', slug: 'systeme/physik' },
            { label: 'Terrain & Boden-Blending', slug: 'systeme/terrain-und-boden-blending' },
            { label: 'Natur, Wiese & Windfeld', slug: 'systeme/natur' },
            { label: 'Wasser, Wasserfall & Unterwasser', slug: 'systeme/wasser' },
            { label: 'Platzierung & Stegbau', slug: 'systeme/platzierung' },
            { label: 'Speichern & Replay', slug: 'systeme/replay' },
            { label: 'Editor & Showcase-Szenen', slug: 'systeme/editor-und-showcase' },
            { label: 'Roboter unit-07', slug: 'systeme/roboter-unit-07' },
            { label: 'Plattform, Input & Fenster', slug: 'systeme/plattform-input-fenster' },
          ],
        },
        {
          label: 'Rendering & Grafik',
          items: [{ label: 'Vulkan-Render-Pipeline', slug: 'rendering/pipeline' }],
        },
        {
          label: 'Referenz',
          items: [
            { label: 'APIs, Schema, CLI & Skripte', slug: 'referenz/apis' },
            { label: 'Asset-Inventar', slug: 'referenz/assets' },
          ],
        },
        {
          label: 'Qualität & Agenten',
          items: [
            { label: 'Tests, Benchmarks & Abnahme', slug: 'qualitaet/tests-und-qualitaet' },
            { label: 'Entwickeln mit Agenten', slug: 'qualitaet/entwickeln-mit-agenten' },
          ],
        },
        {
          label: 'Projekt & Nachschlagen',
          items: [
            { label: 'Historie (WIND-1 bis WIND-31)', slug: 'projekt/historie' },
            { label: 'Offene Punkte & Schulden', slug: 'projekt/offene-punkte' },
            { label: 'Glossar', slug: 'projekt/glossar' },
          ],
        },
      ],
    }),
  ],
});
