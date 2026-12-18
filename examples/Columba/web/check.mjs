// Checks two exports of the natives sample (columba --export-web) in headless Chrome:
//
//   node examples/Columba/web/check.mjs [--prebuilt] <threaded out> <no-threads out>
//
// With --prebuilt the exports come from `columba --export-web --prebuilt`: their runner has no compiled natives,
// so the page never prints "native fun '<name>': C++" and the two natives are checked to run as bytecode.
//
// Run it from a folder where playwright-core is installed (npm install playwright-core): it is looked for
// from the current folder. Each export is served on 127.0.0.1, the threaded one with the two cross-origin
// isolation headers, and each check prints one ok or FAIL line. Exit 0 when every check is ok.

import { createRequire } from 'node:module';
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';

const require = createRequire(path.join(process.cwd(), 'noop.js'));
const { chromium } = require('playwright-core');

const args = process.argv.slice(2);
const prebuilt = args.includes('--prebuilt');
const [threadedOut, plainOut] = args.filter((arg) => arg !== '--prebuilt');

if (!threadedOut || !plainOut) {
  console.error('usage: node check.mjs [--prebuilt] <threaded out> <no-threads out>');
  process.exit(2);
}

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm', '.data': 'application/octet-stream' };

// A static server of one folder; `isolated` sends the two headers a threaded page needs. `pages` adds
// pages of the test's own by path
function serve(folder, isolated, pages = {}) {
  const server = http.createServer((request, response) => {
    const url = new URL(request.url, 'http://127.0.0.1');
    const headers = isolated ? { 'Cross-Origin-Opener-Policy': 'same-origin', 'Cross-Origin-Embedder-Policy': 'require-corp' } : {};

    if (pages[url.pathname] !== undefined) {
      response.writeHead(200, { 'Content-Type': 'text/html', ...headers });
      response.end(pages[url.pathname]);
      return;
    }

    const file = path.join(folder || '.', url.pathname === '/' ? 'index.html' : decodeURIComponent(url.pathname));

    if (!folder || !fs.existsSync(file) || fs.statSync(file).isDirectory()) {
      response.writeHead(404);
      response.end();
      return;
    }

    response.writeHead(200, { 'Content-Type': TYPES[path.extname(file)] || 'application/octet-stream', ...headers });
    fs.createReadStream(file).pipe(response);
  });

  return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server)));
}

const address = (server) => `http://127.0.0.1:${server.address().port}`;

let failures = 0;

function check(name, ok, detail = '') {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}${ok || !detail ? '' : ': ' + detail}`);

  if (!ok)
    failures++;
}

const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// The share of the page's pixels that are not black, read from a screenshot drawn into a 2D canvas
async function litShare(context, page) {
  const png = (await page.screenshot()).toString('base64');
  const reader = await context.newPage();

  const share = await reader.evaluate(async (data) => {
    const image = new Image();
    image.src = 'data:image/png;base64,' + data;
    await image.decode();

    const canvas = document.createElement('canvas');
    canvas.width = image.width;
    canvas.height = image.height;

    const g = canvas.getContext('2d');
    g.drawImage(image, 0, 0);

    const pixels = g.getImageData(0, 0, canvas.width, canvas.height).data;
    let lit = 0;

    for (let i = 0; i < pixels.length; i += 4)
      if (pixels[i] + pixels[i + 1] + pixels[i + 2] > 60)
        lit++;

    return lit / (pixels.length / 4);
  }, png);

  await reader.close();
  return share;
}

// A page opened and left running, its console lines kept
async function open(context, url, ms) {
  const page = await context.newPage();
  const lines = [];

  page.on('console', (message) => lines.push(message.text()));
  await page.goto(url);
  await wait(ms);

  return { page, lines };
}

const passesIn = (lines) => {
  for (const line of lines) {
    const found = /natives sample: passes so far (\d+)/.exec(line);

    if (found)
      return Number(found[1]);
  }

  return -1;
};

async function checkExport(browser, label, out, isolated) {
  const server = await serve(out, isolated);
  const context = await browser.newContext({ viewport: { width: 1280, height: 720 } });

  const { page, lines } = await open(context, address(server) + '/?info', 6000);
  const text = lines.join('\n');

  check(`${label}: the canvas draws`, (await litShare(context, page)) > 0.05);
  // A prebuilt runner has an empty registry: both natives run as bytecode and the page never names them
  if (prebuilt) {
    check(`${label}: shade is not C++`, !text.includes("native fun 'shade': C++"), text.slice(-400));
    check(`${label}: pulse is not C++`, !text.includes("native fun 'pulse': C++"));
  } else {
    check(`${label}: shade runs as C++`, text.includes("native fun 'shade': C++"), text.slice(-400));
    check(`${label}: pulse runs as C++`, text.includes("native fun 'pulse': C++"));
  }
  // A native the C++ writer refuses is compiled as a plain function: the registry never sees it
  check(`${label}: named is not C++`, !text.includes("native fun 'named': C++"));
  check(`${label}: no native from another version`, !text.includes('another version of the script'));
  check(`${label}: the handler functions run (no source in the page)`, text.includes('natives sample: started') || passesIn(lines) >= 0);
  check(`${label}: the program did not stop`, !text.includes('failed to run') && !(await page.textContent('#line')).includes('stopped'));

  // The passes are saved: a reload goes on from them. The page is hidden first, as a tab left is: the engine
  // saves then, and the no-threads build's IndexedDB stores it before the reload (a write made while the page
  // unloads is not waited for)
  const before = passesIn(lines);

  await page.evaluate(() => {
    Object.defineProperty(document, 'hidden', { configurable: true, get: () => true });
    Object.defineProperty(document, 'visibilityState', { configurable: true, get: () => 'hidden' });
    document.dispatchEvent(new Event('visibilitychange'));
  });
  await wait(2000);

  lines.length = 0;
  await page.reload();
  await wait(5000);

  const after = passesIn(lines);
  check(`${label}: a reload goes on from the saved passes`, after > Math.max(before, 0), `before ${before}, after ${after}`);

  await context.close();
  server.close();
}

const browser = await chromium.launch({
  channel: 'chrome',
  headless: true,
  args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist'],
});

try {
  await checkExport(browser, 'threads', threadedOut, true);
  await checkExport(browser, 'no threads', plainOut, false);

  // Framed by a page that is not isolated: the no-threads export runs, the threaded one says why it cannot
  const threadedServer = await serve(threadedOut, true);
  const plainServer = await serve(plainOut, false);
  const article = await serve(null, false, {
    '/plain.html': `<iframe id="f" src="${address(plainServer)}/" width="800" height="450"></iframe>`,
    '/threaded.html': `<iframe id="f" src="${address(threadedServer)}/" width="800" height="450"></iframe>`,
  });

  const context = await browser.newContext({ viewport: { width: 1280, height: 720 } });

  const plain = await open(context, address(article) + '/plain.html', 6000);
  const plainFrame = plain.page.frames().find((frame) => frame !== plain.page.mainFrame());
  check('no threads in a frame: runs', !!plainFrame && (await plainFrame.$eval('#status', (e) => e.hidden)), plain.lines.join('\n').slice(-300));

  const framed = await open(context, address(article) + '/threaded.html', 3000);
  const framedFrame = framed.page.frames().find((frame) => frame !== framed.page.mainFrame());
  const said = framedFrame ? await framedFrame.textContent('#line') : '';
  check('threads in a frame: asks for its own tab', said.includes('cannot run inside this frame') &&
        (await framedFrame.$eval('#own-tab', (e) => !e.hidden)), said);

  await context.close();
  for (const server of [threadedServer, plainServer, article])
    server.close();
} finally {
  await browser.close();
}

process.exit(failures === 0 ? 0 : 1);
