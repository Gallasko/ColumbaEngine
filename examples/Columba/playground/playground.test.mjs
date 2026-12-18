import test from 'node:test';
import assert from 'node:assert/strict';
import { parseCheatSheet, SAMPLES, lineNumbers, isFrameMessage, canIsolateFrames, isHung, STORAGE_KEY, codeFromHash, usesScene } from './playground.js';

test('lineNumbers counts lines, at least one', () => {
  assert.equal(lineNumbers(''), '1');
  assert.equal(lineNumbers('a\nb'), '1\n2');
  assert.equal(lineNumbers('a\nb\nc\n'), '1\n2\n3\n4');
});

test('ignores lines from a previous frame', () => {
  const oldWin = {};
  const newWin = {};
  assert.equal(isFrameMessage({ source: oldWin }, { contentWindow: newWin }), false);
  assert.equal(isFrameMessage({ source: newWin }, { contentWindow: newWin }), true);
  assert.equal(isFrameMessage({ source: null }, { contentWindow: null }), false);
});

test('canIsolateFrames reads the Chromium brand', () => {
  assert.equal(canIsolateFrames({ userAgentData: { brands: [{ brand: 'Chromium' }], mobile: false } }), true);
  assert.equal(canIsolateFrames({ userAgentData: { brands: [{ brand: 'Chromium' }], mobile: true } }), false);
  assert.equal(canIsolateFrames({ userAgentData: { brands: [{ brand: 'Chromium' }] } }), false);
  assert.equal(canIsolateFrames({ userAgentData: { brands: [{ brand: 'Not A Brand' }], mobile: false } }), false);
  assert.equal(canIsolateFrames({}), false);
});

test('storage key', () => {
  assert.equal(STORAGE_KEY, 'pg-playground-source');
});

test('isHung needs a started run and a silence past 4 s', () => {
  assert.equal(isHung(0, 1000, true), false);
  assert.equal(isHung(0, 4500, true), true);
  assert.equal(isHung(0, 4500, false), false);
});

test('parseCheatSheet reads groups, titles, descriptions and examples', () => {
  const text = ['// header one', '// header two', '', '//// Screen | Canvas size', '// first line', '// second line',
    'import "ecs"', '', 'print("a")', '', '', '//// Time | Clock', '// says the time', 'print("b")', ''].join('\n');
  const entries = parseCheatSheet(text);
  assert.equal(entries.length, 2);
  assert.deepEqual(entries[0], { group: 'Screen', title: 'Canvas size', description: 'first line\nsecond line', example: 'import "ecs"\n\nprint("a")' });
  assert.deepEqual(entries[1], { group: 'Time', title: 'Clock', description: 'says the time', example: 'print("b")' });
});

test('parseCheatSheet gives nothing without a marker', () => {
  assert.deepEqual(parseCheatSheet(''), []);
  assert.deepEqual(parseCheatSheet('// header\nprint("x")\n'), []);
});

test('an entry with no description line has an empty description', () => {
  const entries = parseCheatSheet('//// Output | Print\nprint("hi")\n');
  assert.equal(entries[0].description, '');
  assert.equal(entries[0].example, 'print("hi")');
});

test('SAMPLES has three entries, the third fits', () => {
  assert.equal(SAMPLES.length, 3);
  assert.equal(SAMPLES[2].id, 'fits');
  assert.equal(SAMPLES[2].file, 'samples/fits.pg');
});

test('codeFromHash reads a docs link', () => {
  assert.equal(codeFromHash('#code=print(%22hi%22)%0Aprint(1)'), 'print("hi")\nprint(1)');
  assert.equal(codeFromHash('code=x'), 'x');
  assert.equal(codeFromHash(''), null);
  assert.equal(codeFromHash('#other=1'), null);
  assert.equal(codeFromHash('#code=%E0%A4%A'), null);
});

test('usesScene is true only for a program that imports ecs', () => {
  assert.equal(usesScene('import "ecs"\nvar e = createEntity()'), true);
  assert.equal(usesScene('import "string"\n  import "ecs"\n'), true);
  assert.equal(usesScene('import "algorithm"\nprint(contain("ab", "a"))'), false);
  assert.equal(usesScene('// import "ecs" comes later\nprint(1)'), false);
  assert.equal(usesScene(''), false);
});
