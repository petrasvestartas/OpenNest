// Interactive examples: loads player.js only on pages that have a player, when it comes near the screen. Its style is in extra_css.
(() => {
  const here = document.currentScript.src, at = p => new URL(p, here).href, mark = new URL(here).search;   // the mark of tools/docs_hooks.py: scripts that change get a new address
  let ready;
  const load = () => ready ??= new Promise((done, fail) => document.head.append(Object.assign(document.createElement('script'), { src: at('player.js' + mark), onload: done, onerror: fail })));
  let order;
  const loadOrder = () => order ??= load().then(() => new Promise((done, fail) => document.head.append(Object.assign(document.createElement('script'), { src: at('order.js' + mark), onload: done, onerror: fail }))));
  const look = () => document.querySelectorAll('.gh-player:not([data-on])').forEach(el => {
    el.dataset.on = 'wait';
    new IntersectionObserver((seen, eye) => {
      if (!seen.some(s => s.isIntersecting)) return;
      eye.disconnect();
      (el.dataset.order ? loadOrder().then(() => window.OpenNestOrder) : load().then(() => window.OpenNestPlayer)).then(p => p.mount(el, at('../assets/players/'))).catch(() => { el.dataset.on = 'failed'; el.textContent = 'The interactive example could not be loaded. The pictures below show the same steps.'; });
    }, { rootMargin: '600px' }).observe(el);
  });
  // navigation.instant swaps the page without loading this file again: the theme announces every page here
  if (window.document$) window.document$.subscribe(look); else if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', look); else look();
})();
