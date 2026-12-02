// Each selector opens its full-size capture when scripting is unavailable.
const views = document.querySelectorAll(".selector a");
const screen = document.getElementById("editor-image");
const fullSize = document.getElementById("full-image");

for (const view of views) {
  view.addEventListener("click", (event) => {
    if (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
    event.preventDefault();
    screen.src = view.href;
    screen.alt = view.dataset.alt;
    fullSize.href = view.href;
    fullSize.setAttribute("aria-label", "Open full-size " + view.dataset.view + " screenshot");
    for (const other of views) other.removeAttribute("aria-current");
    view.setAttribute("aria-current", "true");
  });
}
