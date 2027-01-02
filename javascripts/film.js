// First page: a browser chooses the wide or the upright film only while it loads. When the screen is turned, it chooses again; the film goes on from the same moment.
(() => {
  const upright = matchMedia('(orientation: portrait)');
  let at = 0, runs = true, waits = false;
  const turn = () => {
    const film = document.getElementById('film');
    if (!film) return;
    if (!waits) { at = film.currentTime; runs = !film.paused || (film.autoplay && !film.played.length); }   // turned again before the last film was there: keep the first moment; a film that has not started yet is to start
    waits = true;
    film.addEventListener('loadedmetadata', () => { waits = false; film.currentTime = at; if (runs) film.play().catch(() => {}); else film.pause(); }, { once: true });
    film.autoplay = runs;
    film.load();
  };
  upright.addEventListener('change', turn);
  if (window.document$) window.document$.subscribe(() => { waits = false; });
})();
