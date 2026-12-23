// Interactive examples: loads player.js and player.css only on pages that have a player, when it comes near the screen.
(() => {
  const here = document.currentScript.src, at = p => new URL(p, here).href;
  let ready;
  const load = () => ready ??= new Promise((done, fail) => {
    const css = Object.assign(document.createElement('link'), { rel: 'stylesheet', href: at('../stylesheets/player.css') });
    const js = Object.assign(document.createElement('script'), { src: at('player.js'), onerror: fail });
    let n = 0; css.onload = css.onerror = js.onload = () => ++n === 2 && done();
    document.head.append(css, js);
  });
  const look = () => document.querySelectorAll('.gh-player:not([data-on])').forEach(el => {
    el.dataset.on = 'wait';
    new IntersectionObserver((seen, eye) => {
      if (!seen.some(s => s.isIntersecting)) return;
      eye.disconnect();
      load().then(() => window.OpenNestPlayer.mount(el, at('../assets/players/'))).catch(() => { el.dataset.on = 'failed'; el.textContent = 'The interactive example could not be loaded. The pictures below show the same steps.'; });
    }, { rootMargin: '600px' }).observe(el);
  });
  // navigation.instant swaps the page without loading this file again: the theme announces every page here
  if (window.document$) window.document$.subscribe(look); else if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', look); else look();
})();
