// Turns the runner frame's lines into log entries for the page.

// The engine's own printf lines (src/Engine/engine.cpp). main.pg runs inside
// the engine's start-up, so some come after @pg:run. %s and %p are free text,
// %d is \d+, %.2f is a decimal. Whole-line match only.
const ENGINE_LINES = [
  'Error joining init thread: .*',
  'Setting up the IndexedDB save folder\\.\\.\\.',
  'Setting up WasmFS filesystem \\(OPFS mount will happen in init thread\\)\\.\\.\\.',
  'Creating window: .* \\(\\d+x\\d+\\)',
  'Window created successfully with save path: .*',
  'Failed to create window: .*',
  'Cannot initialize ECS without window',
  'Initializing engine\\.\\.\\.',
  'Major version bump: save wiped \\(.* -> .*\\)',
  'New install: version .*',
  'Version updated: .* -> .*',
  'Config: \\d+x\\d+',
  'Setting up systems\\.\\.\\.',
  'No initializer provided, using default systems\\.\\.\\.',
  'Starting ECS \\(auto-start enabled\\)\\.\\.\\.',
  'ECS auto-start disabled - call getECS\\(\\)->start\\(\\) manually when ready',
  'Registered browser save callbacks \\(visibilitychange \\+ beforeunload\\)',
  'Running post-init\\.\\.\\.',
  'No post-init provided, nothing to be done\\.\\.\\.',
  'Engine initialized successfully',
  'ECS initialization failed: .*',
  'Window not ready, returning early',
  'Starting initialization sequence\\.\\.\\.',
  'Initializing window with SDL context\\.\\.\\.',
  'Window SDL init completed',
  'Exception during window init: .*',
  'Cannot init window: mainWindow=.*, arg=.*',
  'Initializing ECS\\.\\.\\.',
  'ECS initialization completed',
  'Exception during ECS init: .*',
  'Resizing window to \\d+x\\d+\\.\\.\\.',
  'Window resize completed',
  'Exception during window resize: .*',
  'Full initialization complete - entering main loop',
  'Error: mainWindow is null in main loop',
  'Quit requested, cancelling main loop',
  'Starting engine with config - App: .*, Size: \\d+x\\d+, Save: .*',
  'Starting Emscripten build\\.\\.\\.',
  'Mounting IndexedDB at /.*\\.\\.\\.',
  'Mounting OPFS backend at /.*\\.\\.\\.',
  'Warning: OPFS directory creation returned -?\\d+ \\(errno=\\d+\\)',
  'OPFS backend mounted at .*',
  'Initializing SDL\\.\\.\\.',
  'SDL_Init failed: .*',
  'SDL initialized',
  'Display pixel ratio: [\\d.]+',
  'Creating SDL window\\.\\.\\.',
  'Failed to create SDL window for Emscripten',
  'SDL window created, the window is initialized by the frame callback\\.\\.\\.',
  'SDL window created, starting init thread\\.\\.\\.',
  'Window init thread started\\.\\.\\.',
  'Window init thread completed',
  'Starting desktop build\\.\\.\\.',
  'Failed to create window on desktop',
  'Display: \\d+x\\d+ units, pixel ratio [\\d.]+',
  'Failed to initialize the window on desktop',
  'Desktop initialization complete',
];
const ENGINE_LINE = new RegExp('^(?:' + ENGINE_LINES.join('|') + ')$');

const SYNTAX = /^Syntax Error: (.*) at line (\d+), column \d+(?:, in file: .*?)?\.?$/;
const PARSER = /^Parser Error: (.*) at line (\d+), column \d+$/;
const WHERE = /^\[line (\d+|\?)\] in (.+)$/;
const NOISE = /^(?:StandardSystemImpl|Interpret result|Check VM error messages|AST parsing failed)/;

export function createLog(limit = 500) {
  let list = [];
  let bc = [];
  let running = false;

  function add(kind, text) {
    list.push({ kind, text });
    if (list.length > limit) list = list.slice(list.length - limit);
  }

  function error(body) {
    let m = SYNTAX.exec(body) || PARSER.exec(body);
    if (m) return add('error', `line ${m[2]}: ${m[1]}`);
    m = WHERE.exec(body);
    if (m) {
      if (m[1] === '?') return;
      const name = m[2];
      const top = name === 'script' || /^<script #\d+>$/.test(name);
      return add('where', top ? `at line ${m[1]}` : `at line ${m[1]}, in ${name}`);
    }
    if (NOISE.test(body)) return;
    add('error', body);
  }

  return {
    push(stream, text) {
      if (stream === 'out') {
        if (text.startsWith('@pg:bc ')) bc.push(text.slice(7));
        else if (text === '@pg:run') running = true;
        else if (text.startsWith('@pg:')) return;
        else if (running && !ENGINE_LINE.test(text)) add('print', text);
      } else if (stream === 'err') {
        if (text === '@pg:stopped') add('stopped', 'The program stopped.');
        else if (text.startsWith('@pg:error ')) error(text.slice(10));
      }
    },
    note(text) { add('note', text); },
    entries() { return list.slice(); },
    bytecode() { return bc.join('\n'); },
    started() { return running; },
  };
}
