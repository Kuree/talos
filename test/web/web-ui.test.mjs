// REQUIRES: node
// RUN: %node --experimental-default-type=module %s

import assert from 'node:assert/strict';
import { access, readFile } from 'node:fs/promises';

const web = new URL('../../web/', import.meta.url);
const read = (name) => readFile(new URL(name, web), 'utf8');
const [app, html, style, surfer] = await Promise.all([
  read('app.js'), read('index.html'), read('style.css'), read('surfer.html'),
]);

const ids = new Set([...html.matchAll(/\bid="([^"]+)"/g)].map((match) => match[1]));
for (const match of app.matchAll(/\bel\('([^']+)'\)/g)) {
  assert.ok(ids.has(match[1]), `app.js references missing #${match[1]}`);
}

for (const match of app.matchAll(/from\s+'(\.\/[^']+)'/g)) {
  await access(new URL(match[1], web));
}
assert.match(html, /<script\s+type="module"\s+src="\.\/app\.js"><\/script>/);
assert.match(html, /<title>talos: SystemVerilog simulator in the browser<\/title>/);
assert.doesNotMatch(html, /<title>[^<]*—[^<]*<\/title>/);
assert.match(html, /<option\s+value="">Custom design<\/option>/);
assert.match(html, /<iframe[^>]+id="surfer"[^>]+sandbox="allow-scripts"/s);
assert.match(html, /<iframe[^>]+id="coverageFrame"[^>]+sandbox="allow-scripts"/s);
assert.doesNotMatch(html, /sandbox="[^"]*allow-same-origin/);

assert.match(style, /\.panelTools\s*>\s*\[hidden\]\s*{\s*display:\s*none;/);
assert.match(style, /\.irEditor\s+\.cursor\s*{\s*display:\s*none\s*!important;/);
assert.match(style, /#examples\s+option\s*{[^}]*background:\s*var\(--panel\);[^}]*color:\s*var\(--fg\);/s);
assert.match(style, /\.scheduleCanvas\s*{\s*overflow-x:\s*hidden;/);
assert.match(style, /\.scheduleCanvas\s+svg\s*{[^}]*max-width:\s*600px;/s);
assert.match(style, /\.pipeline\s*{[^}]*overflow-x:\s*auto;[^}]*touch-action:\s*pan-x;/s);
assert.match(style, /\.pipeline\s+ol\s*{[^}]*width:\s*max-content;[^}]*min-width:\s*100%;/s);
assert.match(style, /\.pipeline\s+li\s*{[^}]*flex:\s*none;[^}]*padding:\s*0\s+13px;/s);
assert.match(style, /\.stage\s*{[^}]*padding:\s*0;/s);
assert.match(style, /\.pipeline\.canDrag,\s*\.pipeline\.canDrag\s+\.stage\s*{\s*cursor:\s*grab;/);
assert.match(style, /@media\s*\(max-width:\s*860px\)[\s\S]*grid-template-columns:\s*1fr;[\s\S]*grid-template-rows:[^;]*8px/s);
assert.match(style, /@media\s*\(max-width:\s*600px\)[\s\S]*--masthead:\s*94px;[\s\S]*grid-template-columns:\s*repeat\(4,\s*minmax\(0,\s*1fr\)\)/s);
assert.match(style, /height:\s*calc\(100dvh\s*-\s*var\(--masthead\)\)/);
assert.match(style, /\.waveform\s*{[^}]*overflow:\s*auto;/s);
assert.match(style, /\.waveform iframe\s*{[^}]*min-width:\s*600px;/s);

assert.doesNotMatch(surfer, /linear-gradient|body::before/);
assert.match(surfer, /SetMenuVisible:\s*false/);
assert.match(surfer, /SetToolbarGroupEnabled:\s*\['menu',\s*false\]/);
assert.match(surfer, /SetToolbarGroupEnabled:\s*\['files',\s*false\]/);
assert.match(surfer, /event\.source\s*!==\s*parent\s*\|\|\s*event\.origin\s*!==\s*parentOrigin/);
assert.match(surfer, /SelectTheme:\s*'dark\+'/);
assert.match(surfer, /firstDesignScope\(bytes\)/);
assert.match(surfer, /return \[rootScope,\s*name\]/);
assert.match(surfer, /const generation\s*=\s*\+\+waveformGeneration/);
assert.match(surfer, /generation\s*!==\s*waveformGeneration/);
assert.match(surfer, /SetActiveScope:\s*\{\s*WaveScope:\s*scope\s*\}/);
assert.match(surfer, /AddScope:\s*\[scope,\s*false\]/);
assert.match(surfer, /ZoomToFit:\s*\{\s*viewport_idx:\s*0\s*\}/);
assert.doesNotMatch(surfer, /LoadCommandFromData/);
assert.doesNotMatch(surfer, /scope_add_recursive/);

assert.match(app, /`\$\{note\}compile \$\{compileMs\} ms · run \$\{runMs\} ms\$\{simulated\}`/);
assert.match(app, /const\s+initialSource\s*=\s*saved\?\.source\s*\?\?\s*EXAMPLES\[0\]\.source/);
assert.match(app, /initialExampleIndex\s*=\s*EXAMPLES\.findIndex/);
assert.match(app, /if\s*\(ui\.examples\.value\s*===\s*''\)\s*return;/);
assert.doesNotMatch(app, /ui\.examples\.value\s*=\s*'';/);
assert.match(app, /setStatus\('running',\s*'busy'\)/);
assert.match(app, /finishRecording\(\s*`\$\{note\}compile[^;]+code === 0 \? 'ok' : 'err',?\s*\)/s);
assert.match(app, /saveWaveform\(latestWaveform\)/);
assert.match(app, /showSchedule\(text\)/);
assert.match(app, /const\s+request\s*=\s*\+\+waveformRequest/);
assert.match(app, /request\s*!==\s*waveformRequest\s*\|\|\s*activeStage\s*!==\s*'waveform'/);
assert.match(app, /onDidChangeModelContent\(\(\)\s*=>\s*{[\s\S]*if\s*\(activeStage\s*===\s*'waveform'\s*\|\|\s*activeStage\s*===\s*'coverage'\)[\s\S]*activeStage\s*=\s*'run';[\s\S]*showConsole\(\);/s);
// coverage-view.js shows talos-cov's page; the app hands it each run's report.
assert.match(app, /coverage\.update\(result\.coverage\)/);
assert.match(app, /coverage\.show\(options\.coverage === 'on'\)/);
assert.match(app, /ui\.downloadCoverage\.addEventListener\('click',\s*\(\)\s*=>\s*coverage\.save\(document\)\)/);
// Runs ask for their report; a pending one keeps the run busy until it
// arrives, and stopping then keeps the finished run and loses only the report.
assert.match(app, /coverageReport:\s*stage\.kind === 'binary'/);
assert.match(app, /if \(message\.coveragePending\) \{[\s\S]*?setStatus\('building coverage report', 'busy'\);\s*break;/);
assert.match(app, /case 'coverage':\s*noteCoverage\(message\);[\s\S]*?finishRun\(true\);/);
assert.match(app, /if \(coveragePending\) \{[\s\S]*?noteCoverage\(\{ coverageError: 'stopped before the report was ready' \}\)/);
assert.match(app, /coverage\.fail\(result\.coverageError\)/);
assert.match(app, /case 'failed':\s*diagnosticText = '';\s*if \(coveragePending\) \{[\s\S]*?noteCoverage\(\{ coverageError: message\.message \}\)[\s\S]*?coveragePending = null;/);
assert.match(app, /setModelLanguage\(irModel,\s*language\)/);
assert.match(html, /id="irEditor"[^>]+aria-label="Read-only compiler output"/);
assert.match(app, /onSourceLocation:\s*revealScheduleSource/);
assert.match(app, /onSourceDeselected:\s*\(\)\s*=>\s*scheduleSourceHighlight\?\.clear\(\)/);
assert.match(app, /editor\.setPosition\(\{[\s\S]*lineNumber:[\s\S]*column:/);
assert.match(app, /createDecorationsCollection\(\)/);
assert.match(app, /isWholeLine:\s*true[\s\S]*className:\s*'scheduleSourceLine'/);
assert.match(style, /\.scheduleSourceLine\s*{[^}]*background:\s*#bd93f91f/s);
assert.match(app, /stackedMedia\.addEventListener\('change',\s*syncOrientation\)/);
assert.match(app, /if\s*\(stacked\(\)\)\s*ui\.workbench\.style\.gridTemplateColumns\s*=\s*''/);
assert.match(app, /ui\.handle\.setAttribute\('aria-orientation',\s*stacked\(\)\s*\?\s*'horizontal'\s*:\s*'vertical'\)/);
assert.match(app, /function\s+initPipelineScroll\(\)/);
assert.match(app, /pipeline\.classList\.toggle\(\s*'canDrag',\s*pipeline\.scrollWidth\s*>\s*pipeline\.clientWidth\s*\+\s*1/);
assert.match(app, /resizeObserver\.observe\(pipeline\);[\s\S]*resizeObserver\.observe\(ui\.stages\);/s);
assert.match(app, /if\s*\(!pipeline\.classList\.contains\('canDrag'\)/);
assert.match(app, /event\.pointerType\s*!==\s*'mouse'/);
assert.match(app, /dragged\s*=\s*true;\s*pipeline\.setPointerCapture\(pointerId\)/);
assert.doesNotMatch(app, /dragged\s*=\s*false;\s*pipeline\.setPointerCapture\(pointerId\)/);
assert.match(app, /pipeline\.scrollLeft\s*=\s*startScrollLeft\s*-\s*distance/);
assert.match(app, /if\s*\(!dragged\)\s*return;[\s\S]*event\.preventDefault\(\);[\s\S]*event\.stopPropagation\(\);/s);

console.log('web UI module, DOM, timing, schedule, and Surfer contracts OK');
