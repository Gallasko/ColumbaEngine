import test from 'node:test';
import assert from 'node:assert/strict';
import { lineNumbers, isFrameMessage, canIsolateFrames, isHung, STORAGE_KEY } from './playground.js';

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
