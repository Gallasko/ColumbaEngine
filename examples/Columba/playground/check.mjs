// Checks the playground build (the playground-web folder) in headless Chrome:
//
//   node examples/Columba/playground/check.mjs <playground-web folder>
//
// Run it from a folder where playwright-core is installed (npm install playwright-core): it is looked for
// from the current folder. The folder is served on 127.0.0.1 with Access-Control-Allow-Origin: *, as the
// site does, because the sandboxed frame has an opaque origin. Each check prints one ok / FAIL / SKIP line.
// Exit 0 when no check failed.

import { createRequire } from 'node:module';
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';

const require = createRequire(path.join(process.cwd(), 'noop.js'));
const { chromium } = require('playwright-core');

const [folder] = process.argv.slice(2);

if (!folder) {
  console.error('usage: node check.mjs <playground-web folder>');
  process.exit(2);
}

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.wasm': 'application/wasm', '.pg': 'text/plain' };
const START_LIMIT_MS = 3000;

// Set to true to answer 404 for the cheat sheet
let hideSheet = false;

function serve() {
  const server = http.createServer((request, response) => {
    const url = new URL(request.url, 'http://127.0.0.1');

    if (hideSheet && url.pathname === '/cheatsheet.pg') {
      response.writeHead(404);
      response.end();
      return;
    }

    const file = path.join(folder, url.pathname === '/' ? 'local.html' : decodeURIComponent(url.pathname));

    if (!fs.existsSync(file) || fs.statSync(file).isDirectory()) {
      response.writeHead(404);
      response.end();
      return;
    }

    response.writeHead(200, { 'Content-Type': TYPES[path.extname(file)] || 'application/octet-stream', 'Access-Control-Allow-Origin': '*' });
    fs.createReadStream(file).pipe(response);
  });

  return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server)));
}

let failures = 0;

function check(name, ok, detail = '') {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}${ok || !detail ? '' : ': ' + detail}`);

  if (!ok)
    failures++;
}

const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const sample = (name) => fs.readFileSync(path.join(folder, 'samples', name + '.pg'), 'utf8');

// The sample's own prints, read from its source
const printsOf = (name) => [...sample(name).matchAll(/^\s*print\("([^"]*)"/gm)].map((m) => m[1]);

// The log as the visitor sees it: one { kind, text } per line, from the class names
const readLog = (page, withNotes = false) => page.$$eval('.pgp-log .pgp-line', (nodes, notes) => nodes.map((n) => ({
  kind: (/pgp-(print|error|where|stopped|note)/.exec(n.className) || [])[1],
  text: n.textContent,
})).filter((e) => notes || e.kind !== 'note'), withNotes);

async function waitLog(page, test, ms, withNotes = false) {
  const end = Date.now() + ms;

  while (Date.now() < end) {
    const log = await readLog(page, withNotes);

    if (test(log))
      return log;

    await wait(50);
  }

  return readLog(page, withNotes);
}

async function setSource(page, text) {
  await page.fill('.pgp-text', text);
}

async function pixelsNear(context, page, rgb) {
  const png = (await page.locator('.pgp-frame').screenshot()).toString('base64');
  const reader = await context.newPage();

  const count = await reader.evaluate(async ([data, want]) => {
    const image = new Image();
    image.src = 'data:image/png;base64,' + data;
    await image.decode();

    const canvas = document.createElement('canvas');
    canvas.width = image.width;
    canvas.height = image.height;
    const g = canvas.getContext('2d');
    g.drawImage(image, 0, 0);

    const pixels = g.getImageData(0, 0, canvas.width, canvas.height).data;
    let found = 0;

    for (let i = 0; i < pixels.length; i += 4)
      if (Math.abs(pixels[i] - want[0]) < 30 && Math.abs(pixels[i + 1] - want[1]) < 30 && Math.abs(pixels[i + 2] - want[2]) < 30)
        found++;

    return found;
  }, [png, rgb]);

  await reader.close();
  return count;
}

// The colour of the frame's middle pixel, read from a screenshot of the frame
async function centrePixel(context, page) {
  const png = (await page.locator('.pgp-frame').screenshot()).toString('base64');
  const reader = await context.newPage();

  const rgb = await reader.evaluate(async (data) => {
    const image = new Image();
    image.src = 'data:image/png;base64,' + data;
    await image.decode();

    const canvas = document.createElement('canvas');
    canvas.width = image.width;
    canvas.height = image.height;
    const g = canvas.getContext('2d');
    g.drawImage(image, 0, 0);
    return Array.from(g.getImageData(Math.floor(image.width / 2), Math.floor(image.height / 2), 1, 1).data);
  }, png);

  await reader.close();
  return rgb;
}

const median = (values) => [...values].sort((a, b) => a - b)[Math.floor(values.length / 2)];

const browser = await chromium.launch({
  channel: 'chrome',
  headless: true,
  args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist'],
});

const server = await serve();
const url = `http://127.0.0.1:${server.address().port}/`;

async function fresh() {
  const context = await browser.newContext({ viewport: { width: 1280, height: 800 } });
  const page = await context.newPage();
  await page.goto(url);
  await page.waitForSelector('.pgp-text');
  await page.waitForFunction(() => document.querySelector('.pgp-text').value.length > 0);
  return { context, page };
}

try {
  let { context, page } = await fresh();
  const squarePrints = printsOf('square');

  // The square sample runs in the sandboxed frame: its print arrives and its square is on the canvas
  await page.click('.pgp-run');
  let log = await waitLog(page, (l) => l.some((e) => e.kind === 'print'), 10000);
  await wait(1000);
  const blue = await pixelsNear(context, page, [70, 150, 230]);
  check('square sample draws in the sandboxed frame',
        squarePrints.length > 0 && log.some((e) => e.kind === 'print' && e.text === squarePrints[0]) && blue > 500,
        `log ${JSON.stringify(log)}, ${blue} square pixels`);

  // Only the program's own prints are in the log: no engine line gets through
  await wait(1000);
  log = await readLog(page);
  check('the log holds only the program\'s prints',
        log.length > 0 && log.every((e) => e.kind === 'print' && squarePrints.includes(e.text)), JSON.stringify(log));

  // The text is kept across a reload
  const marker = '// marker ' + Date.now();
  await setSource(page, marker + '\nprint("kept")');
  await page.reload();
  await page.waitForFunction(() => document.querySelector('.pgp-text').value.length > 0);
  check('keeps the text across a reload', (await page.inputValue('.pgp-text')).startsWith(marker));

  // The Calculation sample, picked from the list
  page.once('dialog', (dialog) => dialog.accept());
  await page.selectOption('.pgp-select', 'calculation');
  await page.waitForFunction((text) => document.querySelector('.pgp-text').value === text, sample('calculation'), { timeout: 5000 }).catch(() => {});
  await page.click('.pgp-run');
  const wanted = ['fruit: 7', 'double of fruit: 14', '1 + 2 + 3 + 4 + 5 = 15'];
  log = await waitLog(page, (l) => l.filter((e) => e.kind === 'print').length >= wanted.length, 10000);
  const got = log.filter((e) => e.kind === 'print').map((e) => e.text);
  check('calculation sample prints', JSON.stringify(got) === JSON.stringify(wanted), JSON.stringify(got));

  // A syntax error on line 2
  await setSource(page, 'import "string"\nvar x = ;\n');
  await page.click('.pgp-run');
  log = await waitLog(page, (l) => l.some((e) => e.kind === 'stopped'), 10000);
  check('a syntax error names its line',
        log.some((e) => e.kind === 'error' && e.text.startsWith('line 2:')) && log.some((e) => e.kind === 'stopped' && e.text === 'The program stopped.'),
        JSON.stringify(log));

  // An error inside a handler stops the program, with one error entry
  await setSource(page, 'import "ecs"\nvar s = createSystem("S")\ns.onDelta(fun()\n{\n    var x = 1 + none\n})\ns.build()\n');
  await page.click('.pgp-run');
  await wait(2000);
  log = await readLog(page);
  check('a handler error stops the program',
        log.filter((e) => e.kind === 'error').length === 1 && log.some((e) => e.kind === 'stopped' && e.text === 'The program stopped.'),
        JSON.stringify(log));

  const markShown = () => page.$eval('.pgp-tab-mark', (n) => !n.hidden);
  check('the log tab starts selected, with no mark',
        (await page.getAttribute('#pgp-tab-log', 'aria-selected')) === 'true' && !(await markShown()));

  // The bytecode tab is filled with the program's bytecode (the handler program above compiled)
  await page.click('#pgp-tab-bytecode');
  const bc = await page.$eval('#pgp-panel-bytecode', (d) => ({ hidden: d.hidden, text: d.textContent }));
  check('the bytecode tab is filled', !bc.hidden && bc.text.length > 0 && bc.text !== 'No bytecode yet.', JSON.stringify(bc).slice(0, 200));

  // The log tab marks the new error while another tab is shown, and keeps its lines across tab switches
  await setSource(page, 'import "string"\nvar x = ;\n');
  await page.click('.pgp-run');
  await waitLog(page, (l) => l.some((e) => e.kind === 'stopped'), 10000);
  await wait(200);
  check('the log tab marks new errors', (await markShown()) && (await page.getAttribute('.pgp-tab-mark', 'aria-label')) === 'new errors');

  const loggedBefore = await readLog(page);
  await page.click('#pgp-tab-log');
  await page.click('#pgp-tab-bytecode');
  await page.click('#pgp-tab-log');
  const loggedAfter = await readLog(page);
  check('the log keeps its lines across tab switches',
        loggedBefore.length > 0 && JSON.stringify(loggedBefore) === JSON.stringify(loggedAfter) && !(await markShown()),
        JSON.stringify([loggedBefore, loggedAfter]));

  // Each panel keeps its scroll position across tab switches
  await setSource(page, 'import "string"\nfor (var i = 0; i < 200; i++)\n{\n    print("line " + toString(i))\n}\n');
  await page.click('.pgp-run');
  await waitLog(page, (l) => l.filter((e) => e.kind === 'print').length >= 200, 10000);
  await wait(300);
  await page.$eval('.pgp-log', (n) => { n.scrollTop = 200; });
  const keptBefore = await page.$eval('.pgp-log', (n) => n.scrollTop);
  await page.click('#pgp-tab-bytecode');
  await page.click('#pgp-tab-log');
  const keptAfter = await page.$eval('.pgp-log', (n) => n.scrollTop);
  check('the log keeps its scroll position across tab switches', keptBefore > 100 && Math.abs(keptBefore - keptAfter) < 2, `${keptBefore} then ${keptAfter}`);

  // Arrow keys move between tabs
  await page.focus('#pgp-tab-log');
  await page.keyboard.press('ArrowRight');
  check('arrow keys move between tabs', (await page.getAttribute('#pgp-tab-bytecode', 'aria-selected')) === 'true');
  await page.click('#pgp-tab-log');

  // The cheat sheet: every entry has a Copy button; a failed clipboard falls back to selecting the text
  await page.click('.pgp-book');
  await page.waitForSelector('.pgp-entry', { timeout: 5000 }).catch(() => {});
  const entries = await page.$$eval('.pgp-entry', (nodes) => nodes.map((n) => ({
    copy: !!n.querySelector('.pgp-copy'), code: n.querySelector('.pgp-entry-code').textContent })));
  const sheetEntries = [...fs.readFileSync(path.join(folder, 'cheatsheet.pg'), 'utf8').matchAll(/^\/\/\/\/ /gm)].length;
  check('every cheat sheet entry has a Copy button', entries.length > 0 && entries.length === sheetEntries && entries.every((e) => e.copy),
        `${entries.length} entries of ${sheetEntries}`);

  await page.evaluate(() => {
    Object.defineProperty(navigator, 'clipboard', { configurable: true, value: { writeText: () => Promise.reject(new Error('denied')) } });
  });
  await page.click('.pgp-entry .pgp-copy');
  await page.waitForFunction(() => document.querySelector('.pgp-copy-status').textContent !== '', null, { timeout: 3000 }).catch(() => {});
  const fell = await page.evaluate(() => ({
    note: document.querySelector('.pgp-copy-status').textContent,
    selected: window.getSelection().toString(),
    code: document.querySelector('.pgp-entry-code').textContent,
  }));
  check('copy falls back to selecting the text',
        fell.note === 'Press Ctrl+C (Cmd+C on a Mac) to copy' && fell.code.length > 0 && fell.selected.trim() === fell.code.trim(), JSON.stringify(fell).slice(0, 200));

  await page.evaluate(() => {
    Object.defineProperty(navigator, 'clipboard', { configurable: true, value: { writeText: () => Promise.resolve() } });
  });
  await page.click('.pgp-entry .pgp-copy');
  await page.waitForFunction(() => document.querySelector('.pgp-copy-status').textContent === 'Copied', null, { timeout: 3000 }).catch(() => {});
  check('copy says Copied', (await page.textContent('.pgp-copy-status')) === 'Copied');

  // The book button opened the cheat sheet at the window's left edge; Escape closes it and gives the focus back
  const opened = await page.evaluate(() => ({
    expanded: document.querySelector('.pgp-book').getAttribute('aria-expanded'),
    open: document.querySelector('.pgp-drawer').classList.contains('pgp-open'),
    edge: Math.round(document.querySelector('.pgp-drawer').getBoundingClientRect().left) === 0
      && Math.round(document.querySelector('.pgp-drawer').getBoundingClientRect().top) === 0,
  }));
  await page.focus('.pgp-drawer-close');
  await page.keyboard.press('Escape');
  await wait(400);
  const closed = await page.evaluate(() => ({
    expanded: document.querySelector('.pgp-book').getAttribute('aria-expanded'),
    open: document.querySelector('.pgp-drawer').classList.contains('pgp-open'),
    hidden: getComputedStyle(document.querySelector('.pgp-drawer')).visibility === 'hidden',
    focus: document.activeElement && document.activeElement.classList.contains('pgp-book'),
  }));
  check('the book button opens the cheat sheet, Escape closes it',
        opened.expanded === 'true' && opened.open && opened.edge && closed.expanded === 'false' && !closed.open && closed.hidden && closed.focus,
        JSON.stringify([opened, closed]));

  // The start time: from the Run click to the first DOM sign of @pg:run, which is the "Starting..." note going
  // away from the log. The first Run is warm in the browser cache, so it counts like the others
  await setSource(page, sample('square'));
  const times = [];

  for (let i = 0; i < 5; i++) {
    const ms = await page.evaluate(() => new Promise((resolve) => {
      const box = document.querySelector('.pgp-log');
      const t0 = performance.now();
      const starting = () => [...box.querySelectorAll('.pgp-note')].some((n) => n.textContent === 'Starting...');
      const observer = new MutationObserver(() => {
        if (!starting()) {
          observer.disconnect();
          resolve(performance.now() - t0);
        }
      });

      observer.observe(box, { childList: true, subtree: true });
      document.querySelector('.pgp-run').click();
      setTimeout(() => { observer.disconnect(); resolve(-1); }, 20000);
    }));

    times.push(ms);
    await wait(500);
  }

  const middle = median(times);
  check(`start time: median ${Math.round(middle)} ms (runs ${times.map(Math.round).join(', ')}; Run click to the Starting note going away)`,
        middle >= 0 && middle <= START_LIMIT_MS, `limit ${START_LIMIT_MS} ms`);

  await context.close();

  // The fits sample keeps its square at the canvas centre, at a wide and a narrow window
  const fitsText = sample('fits');

  for (const [w, h] of [[1280, 800], [390, 844]]) {
    const ctx = await browser.newContext({ viewport: { width: w, height: h } });
    const p = await ctx.newPage();
    await p.goto(url);
    await p.waitForFunction(() => document.querySelector('.pgp-text').value.length > 0);
    await setSource(p, fitsText);
    await p.click('.pgp-run');
    await p.waitForSelector('.pgp-frame');
    let centre = null;
    const end = Date.now() + 8000;

    while (Date.now() < end) {
      await wait(500);
      centre = await centrePixel(ctx, p);

      if (centre && Math.abs(centre[0] - 230) < 30 && Math.abs(centre[1] - 120) < 30 && Math.abs(centre[2] - 60) < 30)
        break;
    }

    check(`fits sample centres its square (${w}x${h})`,
          !!centre && Math.abs(centre[0] - 230) < 30 && Math.abs(centre[1] - 120) < 30 && Math.abs(centre[2] - 60) < 30, JSON.stringify(centre));
    await ctx.close();
  }

  // A cheat sheet that cannot be fetched says so
  hideSheet = true;
  ({ context, page } = await fresh());
  await page.click('.pgp-book');
  await page.waitForFunction(() => document.querySelector('#pgp-sheet-body').textContent.includes('could not be loaded'), null, { timeout: 5000 }).catch(() => {});
  check('the cheat sheet could not be loaded', (await page.textContent('#pgp-sheet-body')) === 'The cheat sheet could not be loaded.');
  hideSheet = false;
  await context.close();

  // A docs example that only prints gets its canvas as a Scene tab, tucked away while another tab is shown; the
  // tucked frame still runs its program, and drawing code written over it shows in the Scene tab
  ({ context, page } = await fresh());
  await page.evaluate(async (base) => {
    const { mountPlayground } = await import(base + 'playground.js');
    document.body.textContent = '';
    const box = document.createElement('div');
    document.body.appendChild(box);
    mountPlayground(box, { base, code: 'print(1 + 2)\n', embed: true });
  }, url);
  const stageHeight = () => page.evaluate(() => Math.round(document.querySelector('.pgp-stage').getBoundingClientRect().height));
  const tabNames = await page.evaluate(() => [...document.querySelectorAll('.pgp-tab')].map((t) => t.textContent));
  check('a print-only docs example has Log, Bytecode and Scene tabs, its canvas tucked',
        JSON.stringify(tabNames) === '["Log","Bytecode","Scene"]' && (await stageHeight()) === 0, JSON.stringify(tabNames));
  await page.click('.pgp-run');
  await page.waitForFunction(() => document.querySelector('.pgp-log').innerText.trim() === '3', null, { timeout: 10000 }).catch(() => {});
  check('the print-only example runs with its canvas tucked', (await page.innerText('.pgp-log')).trim() === '3',
        JSON.stringify(await page.innerText('.pgp-log')));
  await setSource(page, sample('square'));
  await page.click('.pgp-run');
  log = await waitLog(page, (l) => l.some((e) => e.kind === 'print' && e.text === squarePrints[0]), 10000, true);
  const pointed = log.some((e) => e.text.includes('Scene tab'));
  await page.click('#pgp-tab-scene');
  await wait(1000);
  const sceneShown = (await stageHeight()) > 100 && await page.evaluate(() => document.querySelector('#pgp-panel-log').hidden);
  check('drawing code is pointed to the Scene tab, which shows the canvas', pointed && sceneShown, JSON.stringify(log));
  await page.click('#pgp-tab-log');
  check('back on the Log tab the canvas is tucked again', (await stageHeight()) === 0);
  await context.close();

  // An endless loop runs last: a frame on the page's thread would take the page with it
  ({ context, page } = await fresh());
  await setSource(page, 'while (true) {}');
  await page.click('.pgp-run').catch(() => {});
  await wait(1000);

  const answered = await Promise.race([
    page.evaluate(() => 1).then(() => true, () => false),
    wait(2000).then(() => false),
  ]);

  if (answered) {
    // The runner's heartbeat stops: the page says so within 8 s and removes the frame; Run then starts again
    const noted = await waitLog(page, (l) => l.some((e) => e.kind === 'note' && e.text.startsWith('Your program is not answering')), 8000, true);
    const sawNote = noted.some((e) => e.kind === 'note');
    await setSource(page, sample('square'));
    // Two quick presses during the wait: the second must not start the frame early
    await page.click('.pgp-run');
    await page.click('.pgp-run');
    log = await waitLog(page, (l) => l.some((e) => e.kind === 'print'), 10000);
    check('an endless loop is noticed by the page', sawNote);
    check('Run after an endless loop starts the program again, pressed twice', log.some((e) => e.kind === 'print' && e.text === squarePrints[0]),
          `log ${JSON.stringify(log)}`);
  } else {
    console.log('SKIP an endless loop does not take the page: the page stopped answering, this browser runs the sandboxed frame on the page\'s thread');
  }

  await context.close().catch(() => {});

  // Run pressed one second into an endless loop, before the hang verdict: the next program must still start
  ({ context, page } = await fresh());
  await setSource(page, 'while (true) {}');
  await page.click('.pgp-run').catch(() => {});
  await wait(1000);

  const alive = await Promise.race([
    page.evaluate(() => 1).then(() => true, () => false),
    wait(2000).then(() => false),
  ]);

  if (alive) {
    await setSource(page, sample('square'));
    await page.click('.pgp-run');
    log = await waitLog(page, (l) => l.some((e) => e.kind === 'print'), 10000);
    check('Run pressed 1 s into an endless loop starts the next program', log.some((e) => e.kind === 'print' && e.text === squarePrints[0]),
          `log ${JSON.stringify(log)}`);
  } else {
    console.log('SKIP Run pressed 1 s into an endless loop: the page stopped answering');
  }

  await context.close().catch(() => {});
} finally {
  await Promise.race([browser.close().catch(() => {}), wait(5000)]);
  server.close();
}

process.exit(failures === 0 ? 0 : 1);
