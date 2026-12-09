// REQUIRES: node
// RUN: %node --experimental-default-type=module %s

import assert from 'node:assert/strict';

import { shareDesign } from '../../web/shared-design.mjs';
import { EXAMPLES } from '../../web/examples.js';
import {
  DEFAULTS, INPUT_FILE, buildArgs, formatCommand, loadState, saveState,
  splitFlags,
} from '../../web/options.js';
import { DEFAULT_STAGE, STAGES, findStage } from '../../web/stages.js';

assert.deepEqual(splitFlags(`-DFOO='a b' plain "two words" x=y`), [
  '-DFOO=a b', 'plain', 'two words', 'x=y',
]);
assert.deepEqual(splitFlags('  A=1   B="two words"  EMPTY="" '), [
  'A=1', 'B=two words', 'EMPTY=',
]);

assert.deepEqual(buildArgs(DEFAULTS), ['--std=1800-2023', '-O3']);
assert.deepEqual(buildArgs({
  ...DEFAULTS,
  stage: 'schedule',
  std: '1800-2017',
  opt: '-O0',
  top: ' chip ',
  timescale: '1ns/1ps',
  defines: 'WIDTH=8 NAME="a b"',
  extra: '--error-limit=2 "-Xslang=one two"',
}), [
  '-emit-schedule', '--mlir-print-debuginfo', '--std=1800-2017', '-O0', '--top=chip',
  '--timescale=1ns/1ps', '-DWIDTH=8', '-DNAME=a b', '--error-limit=2',
  '-Xslang=one two',
]);
assert.deepEqual(buildArgs({
  ...DEFAULTS,
  stage: 'run',
  tier: 'bytecode',
  scheduler: 'aot',
  specialization: 'off',
}), [
  '--std=1800-2023', '-O3', '--execution-tier=bytecode',
  '--native-scheduler=aot', '--static-specialization=off',
]);
// Driver-only execution options must not leak into an IR emission command.
assert.deepEqual(buildArgs({
  ...DEFAULTS, stage: 'sim', tier: 'bytecode', scheduler: 'aot',
}), ['-emit-sim', '--std=1800-2023', '-O3']);
assert.equal(formatCommand({ ...DEFAULTS, stage: 'run', extra: '"a b"' }),
  `talos --std=1800-2023 -O3 'a b' ${INPUT_FILE}`);

assert.equal(DEFAULT_STAGE, 'run');
assert.equal(findStage('missing').id, DEFAULT_STAGE);
assert.deepEqual(STAGES.map((stage) => stage.id), [
  'preprocess', 'slang', 'talos', 'sim', 'schedule', 'llvm', 'run', 'waveform',
  'coverage',
]);
assert.equal(findStage('schedule').language, 'mlir');
assert.equal(findStage('preprocess').language, 'systemverilog');
assert.equal(findStage('llvm').language, 'llvm');
assert.equal(findStage('waveform').kind, 'waveform');
assert.equal(findStage('coverage').kind, 'coverage');
// Coverage instruments every stage, so the IR shown is what the run executes.
assert.deepEqual(buildArgs({ ...DEFAULTS, coverage: 'on' }), ['--std=1800-2023', '-O3', '--coverage']);
assert.deepEqual(buildArgs({ ...DEFAULTS, stage: 'sim', coverage: 'on' }),
  ['-emit-sim', '--std=1800-2023', '-O3', '--coverage']);

const storage = new Map();
globalThis.localStorage = {
  getItem: (key) => storage.get(key) ?? null,
  setItem: (key, value) => storage.set(key, value),
};
globalThis.window = { location: new URL('https://example.test/playground/') };

const sharedOptions = { ...DEFAULTS, stage: 'schedule', top: 'μ_top' };
// Existing source-in-fragment links still take precedence over local storage.
window.location.hash = Buffer.from(JSON.stringify({
  v: 1, source: 'module μ; endmodule', options: sharedOptions,
})).toString('base64url');
assert.deepEqual(await loadState(), {
  source: 'module μ; endmodule',
  options: sharedOptions,
});

window.location = new URL('https://example.test/playground/');
saveState('module saved; endmodule', { ...DEFAULTS, stage: 'sim' });
assert.deepEqual(await loadState(), {
  source: 'module saved; endmodule',
  options: { ...DEFAULTS, stage: 'sim' },
});
assert.equal(await loadState({ restoreDraft: false }), null);
window.location.hash = '#not-valid-base64';
assert.equal((await loadState()).source, 'module saved; endmodule');

const source = 'module μ; endmodule';
const id = 'YPhcaaKGe7Qm';
const link = `https://example.test/z/${id}`;
let writes = 0;
let status = 503;
globalThis.fetch = async (path, request) => {
  if (request?.method === 'POST') {
    assert.equal(path, '/api/shares');
    writes++;
    assert.deepEqual(JSON.parse(request.body), { v: 1, source, options: sharedOptions });
    return Response.json({ id }, { status });
  }
  assert.equal(path, `/api/shares/${id}`);
  return Response.json({ v: 1, source, options: sharedOptions }, { status });
};
await assert.rejects(shareDesign(source, sharedOptions), /save the design/);
status = 201;
assert.deepEqual(await Promise.all([
  shareDesign(source, sharedOptions), shareDesign(source, sharedOptions),
]), [link, link]);
assert.equal(writes, 2);
window.location = new URL(link);
status = 200;
assert.deepEqual(await loadState(), { source, options: sharedOptions });
window.location.pathname = `/e/${id}`;
assert.deepEqual(await loadState({ restoreDraft: false }), { source, options: sharedOptions });
assert.equal(await shareDesign(source, sharedOptions), link);
assert.equal(writes, 2);
status = 404;
await assert.rejects(loadState(), /not found/);
window.location.pathname = '/z/invalid';
await assert.rejects(loadState(), /Invalid share link/);

assert.ok(EXAMPLES.length >= 4);
assert.equal(new Set(EXAMPLES.map((example) => example.name)).size, EXAMPLES.length);
for (const example of EXAMPLES) {
  assert.ok(example.name);
  assert.match(example.source, /\bmodule\b/);
  assert.match(example.source, /\bendmodule\b/);
  assert.doesNotMatch(example.source, /Talos compiles|ahead of time to WebAssembly/i);
}
const rv32im = EXAMPLES.find((example) => example.name === 'RV32IM core');
assert.ok(rv32im);
for (const instruction of [
  'LUI', 'AUIPC', 'JAL', 'JALR', 'BEQ', 'BNE', 'BLT', 'BGE', 'BLTU', 'BGEU',
  'LB', 'LH', 'LW', 'LBU', 'LHU', 'SB', 'SH', 'SW',
  'ADDI', 'SLTI', 'SLTIU', 'XORI', 'ORI', 'ANDI', 'SLLI', 'SRLI', 'SRAI',
  'ADD', 'SUB', 'SLL', 'SLT', 'SLTU', 'XOR', 'SRL', 'SRA', 'OR', 'AND',
  'MUL', 'MULH', 'MULHSU', 'MULHU', 'DIV', 'DIVU', 'REM', 'REMU',
]) assert.match(rv32im.source, new RegExp(`\\b${instruction}\\b`));
assert.match(rv32im.source, /result\s*==\s*1\s*&&\s*memory\[32\]\s*==\s*40/);
assert.ok(EXAMPLES.some((example) => example.name === 'UART transmitter'));
for (const name of [
  'Streaming FIFO', 'CRC-32 packets', 'Open-drain arbitration',
  'Switch-level charge', 'Class-based scoreboard', 'Constrained-random packets',
]) assert.ok(EXAMPLES.some((example) => example.name === name), name);
const randomization = EXAMPLES.find((example) => example.name === 'Constrained-random packets');
assert.doesNotMatch(randomization.source, /Packet\s+p\s*=\s*new/);

console.log('web options, stages, persistence, and examples OK');
