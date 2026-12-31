// Astro runs each bundled module once, but replaces the body on navigation.
// Mount before paint on repeat visits and on page-load for newly loaded scripts.
export function onPage<T extends HTMLElement = HTMLElement>(
  selector: string,
  setup: (element: T, signal: AbortSignal) => void,
) {
  let controller: AbortController | undefined;
  function mount() {
    if (controller) return;
    const elements = document.querySelectorAll<T>(selector);
    if (!elements.length) return;
    controller = new AbortController();
    for (const element of elements) setup(element, controller.signal);
  }

  document.addEventListener("astro:before-swap", () => {
    controller?.abort();
    controller = undefined;
  });
  document.addEventListener("astro:after-swap", mount);
  document.addEventListener("astro:page-load", mount);
  mount();
}
