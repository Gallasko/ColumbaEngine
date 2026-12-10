import test from 'node:test';
import assert from 'node:assert/strict';
import { lineNumbers, isFrameMessage, canIsolateFrames, STORAGE_KEY } from './playground.js';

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
  assert.equal(canIsolateFrames({ userAgentData: { brands: [{ brand: 'Chromium' }] } }), true);
  assert.equal(canIsolateFrames({ userAgentData: { brands: [{ brand: 'Not A Brand' }] } }), false);
  assert.equal(canIsolateFrames({}), false);
});

test('storage key', () => {
  assert.equal(STORAGE_KEY, 'pg-playground-source');
});
