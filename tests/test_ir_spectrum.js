// Exercise the standalone spectrum component with the scripts loaded by the viewer.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const toolsDir = path.join(__dirname, '../tools');
const html = fs.readFileSync(path.join(toolsDir, 'ppg_viewer.html'), 'utf8');
const asset = html.match(/<script\b[^>]*\bsrc="([^"]*ir_spectrum\.js)"/);
assert.ok(asset, 'the viewer must load the external spectrum script');
const mount = html.match(/<ir-spectrum\b[^>]*\bid="([^"]+)"/);
assert.ok(mount, 'the viewer must mount the chart');
const plotContext = new Proxy({}, {get: () => () => {}});
function control() {
  return {
    textContent: '', style: {}, value: '',
    getBoundingClientRect: () => ({width: 800, height: 205}),
    getContext: () => plotContext,
  };
}
class HTMLElement {
  constructor() {
    this.childrenBySelector = new Map([['canvas', control()], ['[data-status]', control()]]);
  }
  querySelector(selector) { return this.childrenBySelector.get(selector); }
}
const elements = new Map();
function element(id) {
  if (!elements.has(id)) elements.set(id, control());
  return elements.get(id);
}
const registered = new Map();
const context = vm.createContext({
  HTMLElement, customElements: {define: (name, ctor) => registered.set(name, ctor)},
  document: {getElementById: element},
  window: {devicePixelRatio: 1, addEventListener() {}},
  setInterval() {}, setTimeout() {}, clearTimeout() {}, AbortController,
  fetch: () => new Promise(() => {}),
});
const source = fs.readFileSync(path.join(toolsDir, asset[1]), 'utf8');
vm.runInContext(source, context);
const Spectrum = registered.get('ir-spectrum');
assert.ok(Spectrum);
const chart = new Spectrum();
elements.set(mount[1], chart);
chart.connectedCallback();

const points = Array.from({length: 2000}, (_, i) => {
  const seconds = i / 100;
  const red = 80000 + 5000 * Math.sin(2 * Math.PI * 3 * seconds);
  const ir = 160000 + 100 * Math.sin(2 * Math.PI * 1.5 * seconds);
  return [1, i, i * 10000, Math.round(red), Math.round(ir)];
});
function peakHz(result) {
  return result.power.indexOf(Math.max(...result.power)) * result.binHz;
}
for (const seconds of [5, 10, 20]) {
  const result = Spectrum.compute(points, seconds);
  assert.ok(result && result.binHz > 0);
  assert.ok(result.maxHz <= 10 && result.maxHz >= 9);
  assert.equal(result.power[0], 0);
  assert.ok(Math.abs(peakHz(result) - 1.5) <= result.binHz / 2 + 0.005);
  // The IR tone's mean-square power is amplitude²/2, independent of window length.
  const meanSquare = result.power.reduce((total, power) => total + power, 0) * result.binHz;
  assert.ok(Math.abs(meanSquare - 5000) < 150);
}
const flat = points.map(point => [...point.slice(0, 4), 160000]);
assert.ok(Spectrum.compute(flat, 10).power.every(power => power === 0));
assert.equal(Spectrum.compute(points.slice(-200), 5), null);
assert.equal(Spectrum.compute(points.filter(point => point[1] !== 1650), 5), null);
const slower = points.map(([session, seq, us, red, ir]) => [session, seq, 1.25 * us, red, ir]);
const stretched = Spectrum.compute(slower, 10);
assert.ok(Math.abs(peakHz(stretched) - 1.2) <= stretched.binHz / 2 + 0.005);

// Feed one 10 s window through the actual viewer, including its range selector and poll failure.
element('span').value = '10';
vm.runInContext(html.match(/<script>([\s\S]*?)<\/script>/)[1], context);
context.state = {
  received: 1000, fresh: true, connected: true, points: points.slice(-1000),
  bpm: {valid: false, reasons: []},
};
function showsTone() {
  return /\b1\.50\s*Hz\b/.test(chart.querySelector('[data-status]').textContent);
}
vm.runInContext('render(state)', context);
assert.ok(showsTone(), 'the chart should show IR even when BPM is unavailable');
element('span').value = '20';
element('span').onchange();
assert.ok(!showsTone(), 'a 20 s window cannot be filled by the last 10 s');
element('span').value = '10';
element('span').onchange();
assert.ok(showsTone());
context.state.fresh = false;
vm.runInContext('render(state)', context);
assert.ok(!showsTone());
context.state.fresh = true;
vm.runInContext('render(state)', context);
assert.ok(showsTone());
(async () => {
  await vm.runInContext('pending = false; fetch = async () => {throw Error("offline")}; poll()', context);
  assert.ok(!showsTone(), 'network failure must clear the old chart');
  console.log('PASS: external IR spectrum, correct frequency and power, gaps, range changes and stale clearing');
})().catch(error => {console.error(error); process.exitCode = 1;});
