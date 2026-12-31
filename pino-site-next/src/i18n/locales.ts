import { en } from "./en";
import { es } from "./es";
import type { Dictionary } from "./types";

export const ALL_LOCALES = ["en", "es", "fr", "ru", "zh", "ja"] as const;
export const ACTIVE_LOCALES = ["en", "es"] as const;
export const DEFAULT_LOCALE = "en";
export type Locale = (typeof ALL_LOCALES)[number];
export type ActiveLocale = (typeof ACTIVE_LOCALES)[number];

export const locales = {
  en: { code: "en", label: "EN", nativeName: "English", dir: "ltr" },
  es: { code: "es", label: "ES", nativeName: "Español", dir: "ltr" },
  fr: { code: "fr", label: "FR", nativeName: "Français", dir: "ltr" },
  ru: { code: "ru", label: "RU", nativeName: "Русский", dir: "ltr" },
  zh: { code: "zh", label: "ZH", nativeName: "中文", dir: "ltr" },
  ja: { code: "ja", label: "JA", nativeName: "日本語", dir: "ltr" },
} as const satisfies { [L in Locale]: { code: L; label: string; nativeName: string; dir: "ltr" | "rtl" } };

export const dictionaries: Record<ActiveLocale, Dictionary> = { en, es };

// Add each translated route here when its page ships.
function translated(path: string) {
  return path.startsWith("/learn/") ||
    ["/", "/stdlib/", "/install/", "/performance/", "/play/", "/status/", "/about/"].includes(path);
}

export function localePath(locale: ActiveLocale, path: string) {
  const parts = path.split("/").filter(Boolean);
  if (ACTIVE_LOCALES.some((code) => code === parts[0])) parts.shift();
  if (locale !== DEFAULT_LOCALE) parts.unshift(locale);
  return parts.length ? `/${parts.join("/")}/` : "/";
}

// Navigation keeps the requested destination, while a language switch keeps the selected locale.
export function pagePath(locale: ActiveLocale, path: string) {
  const base = localePath(DEFAULT_LOCALE, path);
  return locale !== DEFAULT_LOCALE && translated(base) ? localePath(locale, base) : base;
}

export function alternateLocalePath(currentPathname: string, targetLocale: ActiveLocale) {
  const base = localePath(DEFAULT_LOCALE, currentPathname);
  if (targetLocale === DEFAULT_LOCALE) return base;
  return localePath(targetLocale, translated(base) ? base : "/");
}
