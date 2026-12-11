// "Try it here" under the examples of the script reference: the button mounts the playground in place, started
// on the example's code. The playground is the site's (columbaengine.org/playground, which lets these pages
// frame its runner); ?playground=<folder url> in the page's address takes another one (a local build).
(function () {
  'use strict';

  var params = new URLSearchParams(location.search);
  var base = params.get('playground') || 'https://columbaengine.org/playground/';
  if (base.charAt(base.length - 1) !== '/') base += '/';

  function addStyle(href) {
    if (document.querySelector('link[data-pg-try]')) return;
    var link = document.createElement('link');
    link.rel = 'stylesheet';
    link.href = href;
    link.setAttribute('data-pg-try', '');
    document.head.appendChild(link);
  }

  document.addEventListener('click', function (event) {
    var button = event.target.closest ? event.target.closest('.pg-try') : null;
    if (!button || button.disabled) return;

    button.disabled = true;
    button.textContent = 'Loading the playground...';
    addStyle(base + 'playground.css');

    import(base + 'playground.js').then(function (module) {
      var box = document.createElement('div');
      button.replaceWith(box);
      module.mountPlayground(box, { base: base, code: decodeURIComponent(button.getAttribute('data-code')), embed: true });
    }).catch(function () {
      button.disabled = false;
      button.textContent = 'The playground could not load here: use the link to open it on the site';
    });
  });
})();
