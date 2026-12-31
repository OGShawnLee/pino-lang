// The install and benchmark switches both reveal one panel at a time.
export function bindPanels(control: HTMLElement, signal: AbortSignal) {
  const buttons = control.querySelectorAll("button");
  function choose(selected: HTMLButtonElement) {
    for (const button of buttons) {
      button.setAttribute("aria-pressed", String(button === selected));
      document.getElementById(button.getAttribute("aria-controls")!)!.hidden = button !== selected;
    }
  }
  buttons.forEach(button => button.addEventListener("click", () => choose(button), { signal }));
  choose(buttons[0]);
  control.hidden = false;
}
