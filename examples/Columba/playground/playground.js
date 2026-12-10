// The playground page: an editor, the program's canvas frame, the log and the tucked away bytecode.
import { createLog } from './log.js';

export const STORAGE_KEY = 'pg-playground-source';

const SAMPLES = [
  { id: 'square', name: 'Square', file: 'samples/square.pg' },
  { id: 'calculation', name: 'Calculation', file: 'samples/calculation.pg' },
];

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

function readStorage() {
  try { return localStorage.getItem(STORAGE_KEY); } catch (e) { return null; }
}

function writeStorage(text) {
  try { localStorage.setItem(STORAGE_KEY, text); } catch (e) { /* storage may be blocked */ }
}

export function mountPlayground(root, { base = './' } = {}) {
  root.textContent = '';
  root.classList.add('pgp');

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
  bar.append(select, run, hint);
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

  const left = el('div', 'pgp-left');
  left.append(bar, warn, editor);

  const stage = el('div', 'pgp-stage');
  const stageNote = el('div', 'pgp-stage-note', 'Press Run to start your program.');
  stage.appendChild(stageNote);

  const logBox = el('div', 'pgp-log');
  logBox.setAttribute('role', 'log');
  const bcBox = el('details', 'pgp-bc');
  bcBox.appendChild(el('summary', '', 'Bytecode'));
  const bcText = el('pre', 'pgp-bc-text');
  bcBox.appendChild(bcText);

  const right = el('div', 'pgp-right');
  right.append(stage, el('h3', 'pgp-title', 'Log'), logBox, bcBox);

  root.append(left, right);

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
    const atBottom = logBox.scrollTop + logBox.clientHeight >= logBox.scrollHeight - 4;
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
      writeStorage(text);
      refresh();
      syncSelect();
    }).catch(() => {
      syncSelect();
      log.note('The sample could not be loaded.');
      renderLog();
    });
  });

  area.addEventListener('input', () => { writeStorage(area.value); refresh(); syncSelect(); });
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
        writeStorage(area.value);
        refresh();
        syncSelect();
      }
    }
  });
  run.addEventListener('click', runProgram);

  const saved = readStorage();
  // known samples let a pick over untouched sample text go without a confirm
  SAMPLES.forEach((s) => { if (s.id !== 'square' || (saved !== null && saved !== '')) loadSample(s.id).catch(() => {}); });
  if (saved !== null && saved !== '') {
    area.value = saved;
    refresh();
    syncSelect();
  } else {
    loadSample('square').then((t) => { area.value = t; refresh(); syncSelect(); }).catch(() => {
      log.note('The sample could not be loaded.');
      renderLog();
    });
  }
  renderLog();
  refresh();
}
