type Heading = { kicker: string; title: string };
type Item = { title: string; detail: string };
export const pillars = ["web", "databases", "science", "files", "concurrency", "terminal"] as const;
export type Pillar = (typeof pillars)[number];
export const menuRoutes = ["learn", "stdlib", "install", "performance", "play", "status", "about"] as const;
export type MenuRoute = (typeof menuRoutes)[number];
type Chart = {
  title: string;
  caption: string;
  link: string;
  workloads: Record<"binary-trees" | "string-build" | "mandelbrot" | "regex", string>;
};
type Example = { tag: string; title: string; p1: string; p2: string };
type Comparison = Heading & {
  paragraphs: string[];
  highlights: [Item, Item, Item];
  link: string;
};

export interface Dictionary {
  meta: { siteTitle: string; description: string; ogAlt: string };
  nav: {
    home: string;
    main: string;
    learn: string;
    stdlib: string;
    install: string;
    performance: string;
    play: string;
    status: string;
    about: string;
    language: string;
    menu: string;
    closeMenu: string;
    subtitles: Record<MenuRoute, string>;
    light: string;
    dark: string;
    theme: string;
    lightMode: string;
    darkMode: string;
  };
  footer: { label: string; guide: string; specification: string; license: string };
  common: {
    skip: string;
    version: string;
    outputLabel: string;
    copyLabel: string;
    copiedLabel: string;
    selectLabel: string;
  };
  guide: {
    label: string;
    title: string;
    note: [string, string, string, string, string];
    chapter: (number: number, total: number) => string;
    contents: string;
    previous: string;
    next: string;
    all: string;
    alternate: string;
    source: string;
  };
  stdlib: {
    label: string;
    title: string;
    lead: string;
    imports: string;
    detail: string;
    search: string;
    all: string;
    status: (total: number) => string;
    clear: string;
    native: string;
    source: string;
  };
  home: {
    hero: { title: string; poem: string; subtitle: string; install: string; guide: string };
    showcase: Heading & {
      intro: string;
      examples: Record<"delivery" | "timer" | "playlist" | "lambdas" | "rest_api", Example>;
    };
    practice: Comparison;
    library: Heading & { intro: string; pillars: Record<Pillar, Item>; link: string };
    efficiency: Comparison & { chart: Chart };
    closing: Heading & { intro: string; guide: string; install: string; play: string };
  };
}
