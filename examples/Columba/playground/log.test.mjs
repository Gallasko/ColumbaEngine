import test from 'node:test';
import assert from 'node:assert/strict';
import { createLog } from './log.js';

function started() {
  const log = createLog();
  log.push('out', '@pg:run');
  return log;
}

test('out before run is dropped', () => {
  const log = createLog();
  log.push('out', 'Engine initialized successfully');
  log.push('out', 'hello');
  assert.deepEqual(log.entries(), []);
  assert.equal(log.started(), false);
});

test('bc lines go to the bytecode, no entry', () => {
  const log = createLog();
  log.push('out', '@pg:bc a');
  log.push('out', '@pg:bc b');
  assert.equal(log.bytecode(), 'a\nb');
  assert.deepEqual(log.entries(), []);
});

test('run sets started, no entry', () => {
  const log = started();
  assert.equal(log.started(), true);
  assert.deepEqual(log.entries(), []);
});

test('out after run is a print', () => {
  const log = started();
  log.push('out', 'hi there');
  assert.deepEqual(log.entries(), [{ kind: 'print', text: 'hi there' }]);
});

test('an engine line after run is dropped, a visitor print is kept', () => {
  const log = started();
  log.push('out', 'Engine initialized successfully');
  log.push('out', 'Resizing window to 960x540...');
  log.push('out', 'Window resize completed');
  log.push('out', 'Full initialization complete - entering main loop');
  log.push('out', 'Quit requested, cancelling main loop');
  log.push('out', 'Starting my game');
  assert.deepEqual(log.entries(), [{ kind: 'print', text: 'Starting my game' }]);
});

test('syntax error, older wording', () => {
  const log = started();
  log.push('err', '@pg:error Syntax Error: Unexpected token at line 4, column 2, in file: main.pg.');
  log.push('err', '@pg:error Syntax Error: Bad thing at line 5, column 2.');
  assert.deepEqual(log.entries(), [
    { kind: 'error', text: 'line 4: Unexpected token' },
    { kind: 'error', text: 'line 5: Bad thing' },
  ]);
});

test('parser error, live wording, and the abort line is dropped', () => {
  const log = started();
  log.push('err', '@pg:error Parser Error: Expected expression at line 1, column 9');
  log.push('err', '@pg:error AST parsing failed, aborting compilation');
  assert.deepEqual(log.entries(), [{ kind: 'error', text: 'line 1: Expected expression' }]);
});

test('where lines', () => {
  const log = started();
  log.push('err', '@pg:error [line 2] in <script #0>');
  log.push('err', '@pg:error [line 3] in script');
  log.push('err', '@pg:error [line 1] in f');
  log.push('err', '@pg:error [line ?] in whatever');
  assert.deepEqual(log.entries(), [
    { kind: 'where', text: 'at line 2' },
    { kind: 'where', text: 'at line 3' },
    { kind: 'where', text: 'at line 1, in f' },
  ]);
});

test('noise errors are dropped', () => {
  const log = started();
  log.push('err', '@pg:error StandardSystemImpl something');
  log.push('err', '@pg:error Interpret result: 1');
  log.push('err', '@pg:error Check VM error messages for more');
  assert.deepEqual(log.entries(), []);
});

test('any other error is kept as is', () => {
  const log = started();
  log.push('err', "@pg:error Undefined variable 'y'.");
  assert.deepEqual(log.entries(), [{ kind: 'error', text: "Undefined variable 'y'." }]);
});

test('stopped', () => {
  const log = started();
  log.push('err', '@pg:stopped');
  assert.deepEqual(log.entries(), [{ kind: 'stopped', text: 'The program stopped.' }]);
});

test('failed to run and other err lines are dropped', () => {
  const log = started();
  log.push('err', '/program/main.pg failed to run, closing');
  log.push('err', 'some random stderr');
  assert.deepEqual(log.entries(), []);
});

test('note entries', () => {
  const log = createLog();
  log.note('Run again to see it.');
  assert.deepEqual(log.entries(), [{ kind: 'note', text: 'Run again to see it.' }]);
});

test('keeps the last 500 entries', () => {
  const log = started();
  for (let i = 1; i <= 600; i++) log.push('out', 'line ' + i);
  const e = log.entries();
  assert.equal(e.length, 500);
  assert.equal(e[0].text, 'line 101');
  assert.equal(e[499].text, 'line 600');
});

test('a runtime error and where it stopped', () => {
  const log = started();
  log.push('err', "@pg:error Undefined variable 'y'.");
  log.push('err', '@pg:error [line 3] in step');
  log.push('err', '@pg:error [line 7] in script');
  assert.deepEqual(log.entries(), [
    { kind: 'error', text: "Undefined variable 'y'." },
    { kind: 'where', text: 'at line 3, in step' },
    { kind: 'where', text: 'at line 7' },
  ]);
});
