// Builds parts of a page. Text from the server always becomes text, never markup.

export function h(name, properties, ...children) {
  const element = document.createElement(name);
  for (const [key, value] of Object.entries(properties ?? {})) {
    if (value === undefined || value === null || value === false) continue;
    if (key.startsWith("on")) element.addEventListener(key.slice(2), value);
    else if (key === "value") element.value = value;
    else element.setAttribute(key, value === true ? "" : value);
  }
  element.append(...children.flat(3).filter((child) => child !== null && child !== undefined && child !== false));
  return element;
}

/** Shows a short message that screen readers also read out. */
export function announce(text) {
  const place = document.getElementById("announcement");
  place.textContent = text;
  clearTimeout(announce.timer);
  announce.timer = setTimeout(() => (place.textContent = ""), 6000);
}

/** A button that cannot be pressed twice while its work is going on. */
export function button(label, work, kind = "") {
  const element = h("button", { type: "button", class: kind }, label);
  element.addEventListener("click", async () => {
    element.disabled = true;
    try {
      await work(element);
    } finally {
      element.disabled = false;
    }
  });
  return element;
}

/**
 * Opens a dialog with a form. `submit` gets the form's data; the dialog closes
 * when it succeeds, and otherwise shows the error and keeps what was entered.
 */
export function formDialog({ title, content, action, danger, submit, explain }) {
  const problem = h("p", { class: "error", role: "alert", hidden: true });
  const send = h("button", { class: danger ? "main danger" : "main" }, action);
  const close = h("button", { type: "button" }, "Cancel");
  const form = h("form", {}, h("h2", { id: "dialog-title" }, title), content, problem, h("div", { class: "actions" }, send, close));
  const dialog = h("dialog", { "aria-labelledby": "dialog-title" }, form);
  close.addEventListener("click", () => dialog.close());
  dialog.addEventListener("close", () => dialog.remove());
  form.addEventListener("submit", async (event) => {
    event.preventDefault();
    send.disabled = true;
    problem.hidden = true;
    try {
      await submit(new FormData(form));
      dialog.close();
    } catch (error) {
      problem.replaceChildren(...[explain(error)].flat());
      problem.hidden = false;
    } finally {
      send.disabled = false;
    }
  });
  document.body.append(dialog);
  dialog.showModal();
  return dialog;
}
