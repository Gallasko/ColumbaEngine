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

export const RUN_FLAG = 'pg-playground-run';
export const HUNG_AFTER_MS = 2000;

// A run that started and has been silent for a while: its frame's thread is busy
export function isHung(lastSeenMs, nowMs, started) {
  return !!started && nowMs - lastSeenMs > HUNG_AFTER_MS;
}

export function isFrameMessage(event, frame) {
  return !!event.source && event.source === frame.contentWindow;
}

export function canIsolateFrames(navigator) {
  const brands = navigator && navigator.userAgentData && navigator.userAgentData.brands;
  return Array.isArray(brands) && brands.some((b) => /chromium/i.test(b.brand));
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
  for (const s of SAMPLES) {
    const o = el('option', '', s.name);
    o.value = s.id;
    select.appendChild(o);
  }
  const run = el('button', 'pgp-run', 'Run');
  run.type = 'button';
  const hint = el('span', 'pgp-hint', 'Ctrl+Enter also runs.');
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
  let hung = false;
  let hungTimer = null;

  function renderLog() {
    const entries = log.entries();
    logBox.textContent = '';
    if (entries.length === 0 && !starting) logBox.appendChild(el('div', 'pgp-line pgp-note', 'Nothing yet. Run your program to see its output here.'));
    for (const e of entries) logBox.appendChild(el('div', 'pgp-line pgp-' + e.kind, e.text));
    if (starting && !log.started()) logBox.appendChild(el('div', 'pgp-line pgp-note', 'Starting...'));
    logBox.scrollTop = logBox.scrollHeight;
    bcText.textContent = log.bytecode() || 'No bytecode yet.';
  }

  function onLine(stream, text) {
    log.push(stream, text);
    if (log.started()) starting = false;
    renderLog();
  }

  window.addEventListener('message', (event) => {
    if (!frame || !isFrameMessage(event, frame)) return;
    const d = event.data;
    if (!d || typeof d !== 'object') return;
    lastSeen = Date.now();
    if (d.type === 'ready') {
      clearTimeout(readyTimer);
      frame.contentWindow.postMessage({ type: 'run', source }, '*');
    } else if (d.type === 'line' && typeof d.text === 'string') {
      onLine(d.stream === 'err' ? 'err' : 'out', d.text);
    } else if (d.type === 'abort') {
      starting = false;
      log.push('err', '@pg:stopped');
      renderLog();
    }
  });

  // The frame says 'ready' once the runner is up; without it the visitor is told, not left waiting
  let readyTimer = null;
  const READY_WAIT_MS = 20000;

  function runProgram() {
    if (hung) {
      // The frame's thread is stuck: only a reload frees it. The text is kept, and the run starts again after
      writeStorage(area.value);
      try { sessionStorage.setItem(RUN_FLAG, '1'); } catch (e) { /* the visitor presses Run again */ }
      location.reload();
      return;
    }
    clearTimeout(readyTimer);
    source = area.value;
    log = createLog();
    starting = true;
    renderLog();
    if (frame) frame.remove();
    stageNote.hidden = true;
    lastSeen = Date.now();
    hung = false;
    frame = document.createElement('iframe');
    frame.className = 'pgp-frame';
    frame.title = 'Program canvas';
    frame.setAttribute('sandbox', 'allow-scripts');
    frame.src = base + 'runner.html';
    stage.appendChild(frame);
    const mine = frame;
    readyTimer = setTimeout(() => {
      if (frame !== mine) return;
      starting = false;
      log.note('The runner did not start. Reload the page to try again.');
      renderLog();
    }, READY_WAIT_MS);
  }

  hungTimer = setInterval(() => {
    if (hung || !frame || !isHung(lastSeen, Date.now(), log.started())) return;
    hung = true;
    log.note('Your program is not answering (a loop that never ends?). Press Run to start again: the page reloads and your code is kept.');
    renderLog();
  }, 500);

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
    }).then((t) => { samples[id] = t; return t; });
  }

  let current = 'square';
  select.addEventListener('change', () => {
    const id = select.value;
    loadSample(id).then((text) => {
      const known = Object.values(samples);
      if (known.indexOf(area.value) < 0 && !confirm('Replace your code with this sample?')) {
        select.value = current;
        return;
      }
      current = id;
      area.value = text;
      writeStorage(text);
      refresh();
    }).catch(() => {
      select.value = current;
      log.note('The sample could not be loaded.');
      renderLog();
    });
  });

  area.addEventListener('input', () => { writeStorage(area.value); refresh(); });
  area.addEventListener('scroll', () => { gutter.scrollTop = area.scrollTop; });
  area.addEventListener('keydown', (e) => {
    if ((e.ctrlKey || e.metaKey) && e.key === 'Enter') {
      e.preventDefault();
      runProgram();
    } else if (e.key === 'Tab' && !e.shiftKey && !e.ctrlKey && !e.altKey && !e.metaKey) {
      e.preventDefault();
      const a = area.selectionStart;
      const b = area.selectionEnd;
      area.value = area.value.slice(0, a) + '    ' + area.value.slice(b);
      area.selectionStart = area.selectionEnd = a + 4;
      writeStorage(area.value);
      refresh();
    }
  });
  run.addEventListener('click', runProgram);

  const saved = readStorage();
  // known samples let a pick over untouched sample text go without a confirm
  SAMPLES.forEach((s) => { if (s.id !== 'square' || (saved !== null && saved !== '')) loadSample(s.id).catch(() => {}); });
  if (saved !== null && saved !== '') {
    area.value = saved;
    refresh();
  } else {
    loadSample('square').then((t) => { area.value = t; refresh(); }).catch(() => {
      log.note('The sample could not be loaded.');
      renderLog();
    });
  }
  renderLog();
  refresh();

  let again = false;
  try {
    again = sessionStorage.getItem(RUN_FLAG) === '1';
    sessionStorage.removeItem(RUN_FLAG);
  } catch (e) { /* no storage: no automatic run */ }
  if (again) {
    // The text is read once it is in the editor
    const begin = () => { if (area.value) runProgram(); else setTimeout(begin, 50); };
    begin();
  }
}
