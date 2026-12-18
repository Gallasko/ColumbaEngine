// The playground page: an editor, a cheat sheet that slides in from the left edge of the window, the program's
// canvas frame, and tabs for the log and the bytecode.
import { createLog } from './log.js';

export const STORAGE_KEY = 'pg-playground-source';

export const SAMPLES = [
  { id: 'square', name: 'Square', file: 'samples/square.pg' },
  { id: 'calculation', name: 'Calculation', file: 'samples/calculation.pg' },
  { id: 'fits', name: 'Fits your screen', file: 'samples/fits.pg' },
];

// The cheat sheet file: header lines, then entries opened by "//// Group | Title", each with its "// " description
// lines and then the example, up to the next marker
export function parseCheatSheet(text) {
  const entries = [];
  let current = null;
  let inDescription = false;

  for (const line of String(text).split('\n')) {
    const marker = /^\/\/\/\/\s*(.*?)\s*\|\s*(.*?)\s*$/.exec(line);

    if (marker) {
      current = { group: marker[1], title: marker[2], description: [], example: [] };
      entries.push(current);
      inDescription = true;
      continue;
    }

    if (!current) continue;

    if (inDescription && /^\/\/(?: |$)/.test(line)) {
      current.description.push(line.slice(3));
      continue;
    }

    inDescription = false;
    current.example.push(line.replace(/\r$/, ''));
  }

  return entries.map((e) => {
    while (e.example.length && e.example[e.example.length - 1].trim() === '') e.example.pop();
    return { group: e.group, title: e.title, description: e.description.join('\n'), example: e.example.join('\n') };
  });
}

// The program a link to the playground carries: `#code=<percent-encoded text>` (the docs' "Run in the
// playground" links); null when the address has none or it does not decode
export function codeFromHash(hash) {
  const match = /^#?code=(.*)$/s.exec(hash || '');
  if (!match) return null;
  try { return decodeURIComponent(match[1]); } catch (e) { return null; }
}

// Whether a program can draw on the canvas: only the ecs module makes entities
export function usesScene(text) {
  return /^[ \t]*import[ \t]+"ecs"/m.test(text);
}

export function lineNumbers(text) {
  const count = text.split('\n').length;
  const out = [];
  for (let i = 1; i <= count; i++) out.push(i);
  return out.join('\n');
}

export const HUNG_AFTER_MS = 4000;
// Chrome ends a renderer process some time after its last frame is gone; a frame made before that would join
// the stuck process, so the next frame waits this long after a hung one is removed
export const RESPAWN_WAIT_MS = 3000;

// A frame that has spoken (ready, beats, lines) and then been silent for a while: its thread is busy. A loop can
// start before the program's first line gets out, so this does not wait for @pg:run
export function isHung(lastSeenMs, nowMs, started) {
  return !!started && nowMs - lastSeenMs > HUNG_AFTER_MS;
}

export function isFrameMessage(event, frame) {
  return !!event.source && event.source === frame.contentWindow;
}

// Desktop Chromium gives a sandboxed frame its own process. Android Chrome does not, and says it is mobile
export function canIsolateFrames(navigator) {
  const data = navigator && navigator.userAgentData;
  const brands = data && data.brands;
  return Array.isArray(brands) && brands.some((b) => /chromium/i.test(b.brand)) && data.mobile === false;
}

function el(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

// An open book, drawn with the text colour
function bookIcon() {
  const ns = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(ns, 'svg');
  svg.setAttribute('viewBox', '0 0 24 24');
  svg.setAttribute('width', '20');
  svg.setAttribute('height', '20');
  svg.setAttribute('aria-hidden', 'true');
  svg.setAttribute('fill', 'none');
  svg.setAttribute('stroke', 'currentColor');
  svg.setAttribute('stroke-width', '1.8');
  svg.setAttribute('stroke-linecap', 'round');
  svg.setAttribute('stroke-linejoin', 'round');
  for (const d of ['M2 5.5C5 4 8.5 4 12 6c3.5-2 7-2 10-.5V19c-3-1.5-6.5-1.5-10 .5C8.5 17.5 5 17.5 2 19z', 'M12 6v13.5']) {
    const path = document.createElementNS(ns, 'path');
    path.setAttribute('d', d);
    svg.appendChild(path);
  }
  return svg;
}

function readStorage() {
  try { return localStorage.getItem(STORAGE_KEY); } catch (e) { return null; }
}

function writeStorage(text) {
  try { localStorage.setItem(STORAGE_KEY, text); } catch (e) { /* storage may be blocked */ }
}

// embed: a box of a docs page (its "Try it here"), started on `code`: no sample picker, no cheat sheet, one
// column, and the visitor's own saved code is neither read nor written. An example that only prints gets its
// canvas as a Scene tab, after the Log and the Bytecode
export function mountPlayground(root, { base = './', code = '', embed = false } = {}) {
  const sceneTab = embed && !usesScene(code);
  root.textContent = '';
  root.classList.add('pgp');
  if (embed) root.classList.add('pgp-embed');
  const save = embed ? () => {} : writeStorage;

  const bar = el('div', 'pgp-bar');
  const select = el('select', 'pgp-select');
  select.setAttribute('aria-label', 'Sample program');
  // Shown when the text in the editor is not one of the samples
  const customOption = el('option', '', 'Your code');
  customOption.value = '';
  customOption.hidden = true;
  select.appendChild(customOption);
  for (const s of SAMPLES) {
    const o = el('option', '', s.name);
    o.value = s.id;
    select.appendChild(o);
  }
  const run = el('button', 'pgp-run', 'Run');
  run.type = 'button';
  const hint = el('span', 'pgp-hint', 'Ctrl+Enter also runs. Tab indents; press Escape, then Tab, to leave the editor.');
  // The cheat sheet slides in over the editor from the left
  const book = el('button', 'pgp-book');
  book.type = 'button';
  book.title = 'Cheat sheet';
  book.setAttribute('aria-label', 'Cheat sheet');
  book.setAttribute('aria-expanded', 'false');
  book.setAttribute('aria-controls', 'pgp-sheet');
  book.appendChild(bookIcon());
  bar.append(book, select, run, hint);
  if (embed) {
    book.hidden = true;
    select.hidden = true;
  }
  const warn = el('p', 'pgp-warn', 'If your script never ends, reload the page: your code is kept.');
  warn.hidden = canIsolateFrames(navigator);

  const editor = el('div', 'pgp-editor');
  const gutter = el('pre', 'pgp-gutter', '1');
  gutter.setAttribute('aria-hidden', 'true');
  const area = el('textarea', 'pgp-text');
  area.spellcheck = false;
  area.setAttribute('aria-label', 'Program');
  area.setAttribute('autocapitalize', 'off');
  area.setAttribute('autocomplete', 'off');
  area.wrap = 'off';
  editor.append(gutter, area);

  const drawer = el('aside', 'pgp-drawer');
  drawer.id = 'pgp-sheet';
  drawer.setAttribute('aria-label', 'Cheat sheet');
  const drawerHead = el('div', 'pgp-drawer-head');
  const closeSheet = el('button', 'pgp-drawer-close', 'Close');
  closeSheet.type = 'button';
  drawerHead.append(el('h3', 'pgp-drawer-title', 'Cheat sheet'), closeSheet);
  const sheetBox = el('div', 'pgp-sheet');
  sheetBox.id = 'pgp-sheet-body';
  drawer.append(drawerHead, sheetBox);

  const left = el('div', 'pgp-left');
  left.append(bar, warn, editor);

  const stage = el('div', 'pgp-stage');
  const stageNote = el('div', 'pgp-stage-note', 'Press Run to start your program.');
  stage.appendChild(stageNote);

  const logBox = el('div', 'pgp-log');
  logBox.setAttribute('role', 'log');
  logBox.tabIndex = 0;
  const logPanel = el('div', 'pgp-panel');
  logPanel.appendChild(logBox);
  const bcText = el('pre', 'pgp-bc-text pgp-panel');
  bcText.tabIndex = 0;

  // The tab list: Log is shown at the start; arrow keys move between tabs
  const tabList = el('div', 'pgp-tabs');
  tabList.setAttribute('role', 'tablist');
  tabList.setAttribute('aria-label', 'Program output');
  const tabs = [
    { id: 'log', name: 'Log', panel: logPanel },
    { id: 'bytecode', name: 'Bytecode', panel: bcText },
  ];
  if (sceneTab) tabs.push({ id: 'scene', name: 'Scene', panel: stage });
  for (const t of tabs) {
    t.button = el('button', 'pgp-tab');
    t.button.type = 'button';
    t.button.id = 'pgp-tab-' + t.id;
    t.button.setAttribute('role', 'tab');
    t.button.setAttribute('aria-controls', 'pgp-panel-' + t.id);
    t.label = el('span', '', t.name);
    t.button.appendChild(t.label);
    t.panel.id = 'pgp-panel-' + t.id;
    t.panel.setAttribute('aria-labelledby', t.button.id);
    t.panel.setAttribute('role', 'tabpanel');
    tabList.appendChild(t.button);
  }
  const logMark = el('span', 'pgp-tab-mark');
  logMark.setAttribute('role', 'img');
  logMark.setAttribute('aria-label', 'new errors');
  logMark.hidden = true;
  tabs[0].button.appendChild(logMark);

  let shown = 'log';
  // A hidden log cannot be measured: this remembers whether it followed the end when it was last shown
  let logAtBottom = true;
  let sheetLoaded = false;

  // The log scrolls in its own box, the other panels scroll themselves
  const scrollerOf = (t) => (t.id === 'log' ? logBox : t.panel);
  const scrolls = {};

  function showTab(id, focus) {
    // A hidden panel loses its scroll position: it is kept here and put back
    for (const t of tabs) if (t.id === shown && !t.panel.hidden) scrolls[t.id] = scrollerOf(t).scrollTop;
    if (shown === 'log' && !logPanel.hidden) logAtBottom = logBox.scrollTop + logBox.clientHeight >= logBox.scrollHeight - 4;
    shown = id;
    for (const t of tabs) {
      const on = t.id === id;
      t.button.setAttribute('aria-selected', on ? 'true' : 'false');
      t.button.tabIndex = on ? 0 : -1;
      // A frame taken out of the layout never starts its program: the canvas is only shrunk to no height
      if (t.panel === stage) {
        stage.classList.toggle('pgp-tucked', !on);
        stage.setAttribute('aria-hidden', on ? 'false' : 'true');
      } else {
        t.panel.hidden = !on;
      }
      if (on && focus) t.button.focus();
    }
    const now = tabs.find((t) => t.id === id);
    scrollerOf(now).scrollTop = scrolls[id] || 0;
    if (id === 'log') {
      logMark.hidden = true;
      if (logAtBottom) logBox.scrollTop = logBox.scrollHeight;
    }
  }

  function showSheet(open) {
    drawer.classList.toggle('pgp-open', open);
    book.setAttribute('aria-expanded', open ? 'true' : 'false');
    if (open) {
      if (!sheetLoaded) loadSheet();
      closeSheet.focus();
    } else if (drawer.contains(document.activeElement)) {
      book.focus();
    }
  }

  book.addEventListener('click', () => showSheet(!drawer.classList.contains('pgp-open')));
  closeSheet.addEventListener('click', () => showSheet(false));
  drawer.addEventListener('keydown', (e) => {
    if (e.key === 'Escape') { e.preventDefault(); showSheet(false); }
  });

  tabs.forEach((t, i) => {
    t.button.addEventListener('click', () => showTab(t.id, false));
    t.button.addEventListener('keydown', (e) => {
      let to = -1;
      if (e.key === 'ArrowRight') to = (i + 1) % tabs.length;
      else if (e.key === 'ArrowLeft') to = (i + tabs.length - 1) % tabs.length;
      else if (e.key === 'Home') to = 0;
      else if (e.key === 'End') to = tabs.length - 1;
      if (to < 0) return;
      e.preventDefault();
      showTab(tabs[to].id, true);
    });
  });

  function loadSheet() {
    sheetLoaded = true;
    sheetBox.textContent = '';
    sheetBox.appendChild(el('p', 'pgp-sheet-note', 'Loading...'));
    fetch(base + 'cheatsheet.pg').then((r) => {
      if (!r.ok) throw new Error('cheat sheet ' + r.status);
      return r.text();
    }).then((text) => {
      sheetBox.textContent = '';
      let group = null;
      for (const entry of parseCheatSheet(text)) {
        if (entry.group !== group) {
          group = entry.group;
          sheetBox.appendChild(el('h4', 'pgp-sheet-group', group));
        }
        sheetBox.appendChild(sheetEntry(entry));
      }
    }).catch(() => {
      sheetLoaded = false;
      sheetBox.textContent = '';
      sheetBox.appendChild(el('p', 'pgp-sheet-note', 'The cheat sheet could not be loaded.'));
    });
  }

  function sheetEntry(entry) {
    const box = el('div', 'pgp-entry');
    box.appendChild(el('h5', 'pgp-entry-title', entry.title));
    if (entry.description) box.appendChild(el('p', 'pgp-entry-text', entry.description.split('\n').join(' ')));
    const pre = el('pre', 'pgp-entry-code', entry.example);
    const copy = el('button', 'pgp-copy', 'Copy');
    copy.type = 'button';
    const status = el('span', 'pgp-copy-status');
    status.setAttribute('role', 'status');
    let timer = null;
    copy.addEventListener('click', () => {
      clearTimeout(timer);
      const fallback = () => {
        const range = document.createRange();
        range.selectNodeContents(pre);
        const selection = window.getSelection();
        selection.removeAllRanges();
        selection.addRange(range);
        status.textContent = 'Press Ctrl+C (Cmd+C on a Mac) to copy';
      };
      if (!navigator.clipboard || !navigator.clipboard.writeText) { fallback(); return; }
      let result;
      try { result = navigator.clipboard.writeText(entry.example); } catch (e) { fallback(); return; }
      Promise.resolve(result).then(() => {
        status.textContent = 'Copied';
        timer = setTimeout(() => { status.textContent = ''; }, 2000);
      }, fallback);
    });
    const row = el('div', 'pgp-entry-row');
    row.append(copy, status);
    box.append(pre, row);
    return box;
  }

  const right = el('div', 'pgp-right');
  if (sceneTab) right.append(tabList, stage, logPanel, bcText);
  else right.append(stage, tabList, logPanel, bcText);

  root.append(left, right, drawer);

  let log = createLog();
  let frame = null;
  let source = '';
  let starting = false;
  let lastSeen = 0;
  let respawnAt = 0;
  let heard = false;
  let hungTimer = null;
  let frameAddedAt = 0;
  let lastTick = Date.now();
  let frozeNoted = false;

  // At most one render per frame. New entries are appended and the oldest nodes dropped, so a long log is
  // not rebuilt for every line
  let entryNodes = [];
  let extraNode = null;
  let lastEntry = null;
  let lastBc = null;
  let renderPending = false;

  function renderLog() {
    if (renderPending) return;
    renderPending = true;
    requestAnimationFrame(drawLog);
  }

  function drawLog() {
    renderPending = false;
    const entries = log.entries();
    const visible = shown === 'log';
    const atBottom = visible ? logBox.scrollTop + logBox.clientHeight >= logBox.scrollHeight - 4 : logAtBottom;
    let fresh = entries;
    let first = false;

    if (lastEntry) {
      const at = entries.lastIndexOf(lastEntry);
      if (at >= 0) fresh = entries.slice(at + 1);
      else first = true;
    } else {
      first = true;
    }

    if (first) {
      logBox.textContent = '';
      entryNodes = [];
      extraNode = null;
    }

    if (extraNode) { extraNode.remove(); extraNode = null; }
    for (const e of fresh) {
      const node = el('div', 'pgp-line pgp-' + e.kind, e.text);
      logBox.appendChild(node);
      entryNodes.push(node);
    }
    while (entryNodes.length > entries.length) entryNodes.shift().remove();

    if (entries.length === 0 && !starting) extraNode = el('div', 'pgp-line pgp-note', 'Nothing yet. Run your program to see its output here.');
    else if (starting && !log.started()) extraNode = el('div', 'pgp-line pgp-note', 'Starting...');
    if (extraNode) logBox.appendChild(extraNode);

    lastEntry = entries.length ? entries[entries.length - 1] : null;
    if (first || atBottom) logBox.scrollTop = logBox.scrollHeight;
    logAtBottom = first || atBottom;
    const freshBad = fresh.some((e) => e.kind === 'error' || e.kind === 'stopped');
    if (first) logMark.hidden = !(shown !== 'log' && freshBad);
    else if (shown !== 'log' && freshBad) logMark.hidden = false;

    const bc = log.bytecode() || 'No bytecode yet.';
    if (bc !== lastBc) { bcText.textContent = bc; lastBc = bc; }
  }

  function onLine(stream, text) {
    log.push(stream, text);
    if (log.started()) { starting = false; clearTimeout(runTimer); }
    renderLog();
  }

  window.addEventListener('message', (event) => {
    if (!frame || !isFrameMessage(event, frame)) return;
    const d = event.data;
    if (!d || typeof d !== 'object') return;
    lastSeen = Date.now();
    heard = true;
    if (d.type === 'ready') {
      clearTimeout(readyTimer);
      frame.contentWindow.postMessage({ type: 'run', source }, '*');
      const mine = frame;
      clearTimeout(runTimer);
      runTimer = setTimeout(() => {
        if (frame !== mine || log.started() || log.entries().some((e) => e.kind === 'stopped')) return;
        starting = false;
        log.note('The program did not start. Reload the page to try again.');
        renderLog();
      }, RUN_WAIT_MS);
    } else if (d.type === 'line' && typeof d.text === 'string') {
      onLine(d.stream === 'err' ? 'err' : 'out', d.text);
    } else if (d.type === 'abort') {
      starting = false;
      log.note('The program could not run: ' + (typeof d.text === 'string' ? d.text : 'it was aborted'));
      log.push('err', '@pg:stopped');
      renderLog();
    }
  });

  // The frame says 'ready' once the runner is up; without it the visitor is told, not left waiting
  let readyTimer = null;
  let runTimer = null;
  const READY_WAIT_MS = 20000;
  // A frame silent this long after it was added is taken to share a stuck process
  const JOIN_WAIT_MS = 2000;
  // After 'ready' the program should say @pg:run within this time
  const RUN_WAIT_MS = 10000;

  function runProgram() {
    clearTimeout(readyTimer);
    clearTimeout(runTimer);
    source = area.value;
    log = createLog();
    if (sceneTab && shown !== 'scene' && usesScene(source)) log.note('Your program uses the scene: the Scene tab shows it.');
    starting = true;
    renderLog();
    if (frame) {
      // A frame that looks stuck (three missed beats, or never ready) keeps its process for a while after it is
      // removed: the next frame must wait for that, like after a hang verdict
      const now = Date.now();
      const stuck = (heard && now - lastSeen > 1500) || (!heard && frameAddedAt > 0 && now - frameAddedAt > 5000);
      if (stuck) respawnAt = Math.max(respawnAt, now + RESPAWN_WAIT_MS);
      frame.remove();
    }
    frameAddedAt = 0;
    stageNote.hidden = true;
    lastSeen = Date.now();
    heard = false;
    // Every Run keeps the deadline: a second press during the wait must not append earlier
    const wait = Math.max(0, respawnAt - Date.now());
    const mine = frame = document.createElement('iframe');
    mine.className = 'pgp-frame';
    mine.title = 'Program canvas';
    mine.setAttribute('sandbox', 'allow-scripts');
    mine.src = base + 'runner.html';
    // A frame that does not say 'ready' soon joined a process that is stuck (the old program's loop had not
    // shown yet when Run was pressed): it is removed and made again after the process had time to end
    function place(retry) {
      stage.appendChild(mine);
      frameAddedAt = Date.now();
      if (!retry) return;
      setTimeout(() => {
        if (frame !== mine || heard) return;
        mine.remove();
        respawnAt = Math.max(respawnAt, Date.now() + RESPAWN_WAIT_MS);
        setTimeout(() => { if (frame === mine) { mine.src = base + 'runner.html'; place(false); } }, RESPAWN_WAIT_MS);
      }, JOIN_WAIT_MS);
    }
    if (wait > 0) setTimeout(() => { if (frame === mine) place(false); }, wait);
    else place(true);
    readyTimer = setTimeout(() => {
      if (frame !== mine) return;
      starting = false;
      log.note('The runner did not start. Reload the page to try again.');
      renderLog();
    }, READY_WAIT_MS);
  }

  hungTimer = setInterval(() => {
    const now = Date.now();
    const gap = now - lastTick;
    lastTick = now;
    // A hidden tab has its timers throttled: no verdict on silence then
    if (document.hidden) return;
    // The page's own thread was blocked: its frame shared the process with a program that never ends
    if (gap > 3000 && !frozeNoted) {
      frozeNoted = true;
      log.note('Your program froze the page (a loop that never ends?). Your code is kept; if the page is stuck again, reload it.');
      renderLog();
    }
    if (!frame || !isHung(lastSeen, now, heard)) return;
    // Removing the frame ends its stuck process, which frees the page
    frame.remove();
    frame = null;
    respawnAt = Date.now() + RESPAWN_WAIT_MS;
    stageNote.textContent = 'The program was stopped.';
    stageNote.hidden = false;
    log.note('Your program is not answering (a loop that never ends?) and was stopped. Press Run to start again.');
    renderLog();
  }, 500);

  document.addEventListener('visibilitychange', () => { if (!document.hidden) { lastSeen = Date.now(); lastTick = Date.now(); } });

  function refresh() {
    gutter.textContent = lineNumbers(area.value);
    gutter.scrollTop = area.scrollTop;
  }

  const samples = {};
  function loadSample(id) {
    const s = SAMPLES.find((x) => x.id === id);
    if (samples[id] !== undefined) return Promise.resolve(samples[id]);
    return fetch(base + s.file).then((r) => {
      if (!r.ok) throw new Error('sample ' + r.status);
      return r.text();
    }).then((t) => { samples[id] = t; syncSelect(); return t; });
  }

  // The select shows the sample whose text is in the editor, or "Your code" when none matches
  function syncSelect() {
    const match = SAMPLES.find((s) => samples[s.id] !== undefined && samples[s.id] === area.value);
    customOption.hidden = !!match;
    select.value = match ? match.id : '';
  }

  select.addEventListener('change', () => {
    const id = select.value;
    if (!id) return;
    loadSample(id).then((text) => {
      const known = Object.values(samples);
      if (known.indexOf(area.value) < 0 && !confirm('Replace your code with this sample?')) {
        syncSelect();
        return;
      }
      area.value = text;
      save(text);
      refresh();
      syncSelect();
    }).catch(() => {
      syncSelect();
      log.note('The sample could not be loaded.');
      renderLog();
    });
  });

  area.addEventListener('input', () => { save(area.value); refresh(); syncSelect(); });
  area.addEventListener('scroll', () => { gutter.scrollTop = area.scrollTop; });
  // Escape, then Tab, leaves the editor: Tab otherwise indents
  let escaped = false;
  area.addEventListener('blur', () => { escaped = false; });
  area.addEventListener('keydown', (e) => {
    const wasEscaped = escaped;
    escaped = e.key === 'Escape';
    if ((e.ctrlKey || e.metaKey) && e.key === 'Enter') {
      e.preventDefault();
      runProgram();
    } else if (e.key === 'Tab' && !wasEscaped && !e.shiftKey && !e.ctrlKey && !e.altKey && !e.metaKey) {
      e.preventDefault();
      // insertText keeps the browser's undo; it fires the input event, which saves and refreshes
      if (!document.execCommand('insertText', false, '    ')) {
        const a = area.selectionStart;
        const b = area.selectionEnd;
        area.value = area.value.slice(0, a) + '    ' + area.value.slice(b);
        area.selectionStart = area.selectionEnd = a + 4;
        save(area.value);
        refresh();
        syncSelect();
      }
    }
  });
  run.addEventListener('click', runProgram);

  if (embed) {
    area.value = code;
    refresh();
    showTab('log', false);
    log.note('Press Run to start the example. Your changes are not kept.');
    renderLog();
    return;
  }

  const saved = readStorage();
  // known samples let a pick over untouched sample text go without a confirm
  SAMPLES.forEach((s) => { if (s.id !== 'square' || (saved !== null && saved !== '')) loadSample(s.id).catch(() => {}); });
  // A docs example in the address replaces the editor's text, after a confirm when the visitor had their own
  // code there; the address is cleared so that a reload keeps what they write next
  const linked = codeFromHash(location.hash);
  if (linked !== null) {
    try { history.replaceState(null, '', location.pathname + location.search); } catch (e) { /* kept as is */ }
  }
  const takeLinked = linked !== null && (saved === null || saved === '' || saved === linked
    || confirm('Replace your code with the example from the docs?'));
  if (takeLinked) {
    area.value = linked;
    save(linked);
    refresh();
    syncSelect();
    log.note('Loaded an example from the docs: press Run.');
  } else if (saved !== null && saved !== '') {
    area.value = saved;
    refresh();
    syncSelect();
  } else {
    loadSample('square').then((t) => { area.value = t; refresh(); syncSelect(); }).catch(() => {
      log.note('The sample could not be loaded.');
      renderLog();
    });
  }
  showTab('log', false);
  renderLog();
  refresh();
}
