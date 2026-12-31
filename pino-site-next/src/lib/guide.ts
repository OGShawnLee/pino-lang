import { getCollection, getEntry, type CollectionEntry } from "astro:content";
import type { ActiveLocale } from "../i18n/locales";

export interface GuidePage {
  entry: CollectionEntry<"guide">;
  number: number;
  slug: string;
  title: string;
  description: string;
}

interface GuideSection {
  title: string;
  pages: GuidePage[];
}

function prefix(locale: ActiveLocale) {
  return locale === "es" ? "es/" : "";
}

async function readme(locale: ActiveLocale) {
  const entry = await getEntry("guide", prefix(locale) + "readme");
  if (!entry?.body) throw new Error("Missing guide index for " + locale);
  return entry.body.replace(/\r\n/g, "\n");
}

export async function guideIntro(locale: ActiveLocale) {
  const body = await readme(locale);
  return body.split(/\n{2,}/)[1].replace(/\s+/g, " ").trim();
}

export async function guideSections(locale: ActiveLocale): Promise<GuideSection[]> {
  const body = await readme(locale);
  const entries = new Map((await getCollection("guide")).map((entry) => [entry.id, entry]));
  const sections: GuideSection[] = [];

  for (const line of body.split("\n")) {
    if (line.startsWith("## ")) {
      sections.push({ title: line.slice(3).trim(), pages: [] });
      continue;
    }
    const chapter = line.match(/^(\d+)\. \[([^\]]+)\]\(([^/]+)\.md\)\s*\u2014\s*(.*)$/);
    if (!chapter) {
      if (/^\d+\./.test(line)) throw new Error("Invalid guide entry: " + line);
      continue;
    }
    const [, number, title, slug, summary] = chapter;
    const entry = entries.get(prefix(locale) + slug);
    const section = sections.at(-1);
    if (!entry || !section) throw new Error("Invalid guide chapter: " + line);
    section.pages.push({
      entry,
      number: Number(number),
      slug,
      title,
      description: summary.replace(/`/g, ""),
    });
  }
  return sections;
}

export async function guidePages(locale: ActiveLocale) {
  return (await guideSections(locale)).flatMap((section) => section.pages);
}

export async function guidePaths(locale: ActiveLocale) {
  const pages = await guidePages(locale);
  return pages.map((page, index) => ({
    params: { slug: page.slug },
    props: { locale, page, total: pages.length, prev: pages[index - 1], next: pages[index + 1] },
  }));
}
