/* Plays the recorded talks of docs/mcp.md step by step. Loaded by that page only.
   All text and drawings are in the page; without this script the whole talk is visible. */
(() => {
  const calm = matchMedia("(prefers-reduced-motion: reduce)");
  const el = (tag, props, ...children) => {
    const e = Object.assign(document.createElement(tag), props);
    e.append(...children);
    return e;
  };
  const words = (e) => (e.innerText.match(/\S+/g) || []).length;

  /* Parts slide in from the right, one after the other, in the order of the list. Returns the time it takes in ms. */
  const placeParts = (step) => {
    const box = step.querySelector(".talk-sheets");
    if (!box || calm.matches || !box.animate) return 0;
    const count = +box.dataset.count, gap = count <= 12 ? 420 : Math.max(70, 3600 / count), move = count <= 12 ? 700 : 520;
    for (const part of box.querySelectorAll(".talk-part")) {
      const svg = part.ownerSVGElement, view = svg.viewBox.baseVal, own = part.getBBox();
      part.animate([{ transform: `translateX(${1.02 * (view.x + view.width - own.x)}px)` }, { transform: "none" }],
        { duration: move, delay: +part.style.getPropertyValue("--n") * gap, easing: "cubic-bezier(.2,.7,.3,1)", fill: "backwards" });
    }
    const total = count * gap + move;
    for (const line of box.querySelectorAll(".talk-shared"))
      line.animate([{ opacity: 0 }, { opacity: 0 }, { opacity: 1 }], { duration: total + 700, fill: "backwards" });
    return total;
  };

  const setup = (talk) => {
    talk.dataset.ready = "";
    const list = talk.querySelector(".talk-steps"), steps = [...list.children];
    let shown = 1, timer = 0, playing = false;

    const status = el("span", { className: "talk-status" });
    status.setAttribute("aria-live", "polite");
    const line = el("i", {});
    const button = (text, run, name) => {
      const b = el("button", { type: "button", className: `talk-button ${name || ""}`, textContent: text });
      b.addEventListener("click", run);
      return b;
    };
    const stop = () => { playing = false; clearTimeout(timer); };
    const paint = () => {
      steps.forEach((s, i) => { s.hidden = i >= shown; });
      status.textContent = `${shown} / ${steps.length}`;
      line.style.width = `${(100 * shown) / steps.length}%`;
      play.textContent = playing ? "Pause" : shown >= steps.length ? "Play again" : "Play";
      back.disabled = shown <= 1;
      next.disabled = shown >= steps.length;
      all.disabled = shown >= steps.length;
    };
    /* Show one step more. Returns how long a reader needs for it, in ms. */
    const forward = () => {
      const step = steps[shown++];
      paint();
      const time = placeParts(step);
      if (!calm.matches && step.animate) step.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 250 });
      /* keep the step and the buttons below the talk in view; of a step higher than the window show its top */
      const top = step.getBoundingClientRect().top - 90, bottom = list.nextSibling.getBoundingClientRect().bottom + 12 - innerHeight;
      if (bottom > 0 || top < 0) scrollBy({ top: Math.min(top, bottom), behavior: calm.matches ? "auto" : "smooth" });
      return Math.max(time + 2500, 1500 + words(step) * 230);
    };
    const run = () => {
      if (!talk.isConnected || !playing) return stop();
      if (shown >= steps.length) { stop(); return paint(); }
      timer = setTimeout(run, forward());
    };
    const play = button("Play", () => {
      if (playing) { stop(); return paint(); }
      playing = true;
      if (shown >= steps.length) { shown = 1; paint(); talk.scrollIntoView({ block: "start" }); timer = setTimeout(run, 1200); } else run();
      paint();
    }, "talk-play");
    const goBack = () => { stop(); if (shown > 1) shown--; paint(); };
    const goNext = () => { stop(); if (shown < steps.length) forward(); paint(); };
    const back = button("Back", goBack), next = button("Next", goNext);
    const all = button("Show all", () => { stop(); shown = steps.length; paint(); }, "talk-all");

    list.after(el("div", { className: "talk-bar" }, el("div", { className: "talk-line" }, line), play, back, next, status, all));
    talk.addEventListener("keydown", (e) => {
      if (e.altKey || e.ctrlKey || e.metaKey || e.target.closest("pre, .talk-table")) return;
      if (e.key === "ArrowRight") goNext(); else if (e.key === "ArrowLeft") goBack(); else return;
      e.preventDefault();
      e.stopPropagation();
    });
    for (const step of talk.querySelectorAll("[data-copy]")) {
      const text = step.querySelector("p:not(.talk-who)").textContent;
      const copy = button("Copy this question", async () => {
        try { await navigator.clipboard.writeText(text); copy.textContent = "Copied"; } catch { copy.textContent = "Not copied: select the text"; }
        setTimeout(() => { copy.textContent = "Copy this question"; }, 1800);
      }, "talk-copy");
      step.append(copy);
    }
    paint();
  };

  document.querySelectorAll("[data-talk]:not([data-ready])").forEach(setup);
})();
