import path from "node:path";
import { fileURLToPath } from "node:url";

const REPO_BLOB = "https://github.com/OGShawnLee/pino-lang/blob/main/";

export function rewriteGuideUrl(url, spanish = false) {
  if (!url || url.startsWith("#") || /^(https?:|mailto:)/i.test(url)) {
    return url;
  }

  const hashIdx = url.indexOf("#");
  const target = hashIdx === -1 ? url : url.slice(0, hashIdx);
  const frag = hashIdx === -1 ? "" : url.slice(hashIdx);

  const base = spanish ? "docs/guide/es/" : "docs/guide/";
  const resolved = path.posix.normalize(base + target);
  const guide = resolved.match(/^docs\/guide\/(es\/)?([^/]+)\.md$/i);
  if (guide) {
    const [, locale = "", slug] = guide;
    const chapter = slug.toLowerCase() === "readme" ? "" : `${slug}/`;
    return `/${locale}learn/${chapter}${frag}`;
  }

  if (target.startsWith("../") && !resolved.startsWith("..")) {
    return `${REPO_BLOB}${resolved}${frag}`;
  }
  return url;
}

function guidePath(fileURL) {
  if (!fileURL) return "";
  const fsPath = fileURL instanceof URL ? fileURLToPath(fileURL) : String(fileURL);
  const normalized = fsPath.replace(/\\/g, "/");
  return normalized.includes("/docs/guide/") ? normalized : "";
}

/** Sätteri mdast plugin (Astro 7's default Markdown processor) that rewrites links in docs/guide/. */
export function remarkGuideLinks() {
  const visitLink = (node, ctx) => {
    const file = guidePath(ctx.fileURL);
    if (!file || typeof node.url !== "string") return;
    const next = rewriteGuideUrl(node.url, file.includes("/docs/guide/es/"));
    if (next !== node.url) {
      ctx.setProperty(node, "url", next);
    }
  };

  return {
    name: "pino-guide-navigation",
    // Hero, GuideNav and the contents list render these parts of the GitHub guide.
    // Normalize punctuation only in prose, leaving code samples untouched.
    text(node, ctx) {
      if (node.value.includes("\u2014") && guidePath(ctx.fileURL)) {
        ctx.setProperty(node, "value", node.value.replace(/ *\u2014 */g, " – ").replace(/ ,/g, ","));
      }
    },
    heading(node, ctx) {
      if (guidePath(ctx.fileURL) && node.depth === 1) ctx.removeNode(node);
    },
    paragraph(node, ctx) {
      if (!guidePath(ctx.fileURL)) return;
      const first = node.children[0];
      const navigation = first?.type === "text" && /^(?:(?:Prev|Next|Anterior|Siguiente): |Back to the |Volver a la )/.test(first.value);
      const contents = first?.type === "strong" && /^(On this page|En esta página):$/.test(first.children[0]?.value);
      if ((navigation || contents) && node.children.some((child) => child.type === "link")) {
        ctx.removeNode(node);
      }
    },
    link: visitLink,
    definition: visitLink,
  };
}
