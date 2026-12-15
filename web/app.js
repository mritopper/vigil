// Vigil dashboard — streams from the gateway over Server-Sent Events.
'use strict';
const $ = (id) => document.getElementById(id);
const FS = 125;                 // samples/s delivered to the browser
const SWEEP_SECONDS = 6;

class Sweep {
  constructor(canvas, color, lo, hi) {
    this.c = canvas; this.color = color; this.lo = lo; this.hi = hi;
    this.x = 0; this.py = null; this.resize();
    new ResizeObserver(() => this.resize()).observe(canvas);
  }
  resize() {
    const r = this.c.getBoundingClientRect(), d = devicePixelRatio || 1;
    this.c.width = Math.max(1, r.width * d); this.c.height = Math.max(1, r.height * d);
    this.g = this.c.getContext('2d'); this.g.lineWidth = 2 * d; this.g.lineJoin = 'round';
    this.dx = this.c.width / (SWEEP_SECONDS * FS); this.x = 0; this.py = null;
    this.g.fillStyle = '#020405'; this.g.fillRect(0, 0, this.c.width, this.c.height);
  }
  push(v) {
    const g = this.g, H = this.c.height, pad = H * 0.12;
    const y = H - pad - (Math.min(Math.max(v, this.lo), this.hi) - this.lo) / (this.hi - this.lo) * (H - 2 * pad);
    const nx = this.x + this.dx;
    g.fillStyle = '#020405'; g.fillRect(this.x + 1, 0, this.dx + 14 * (devicePixelRatio || 1), H);
    if (this.py !== null) {
      g.strokeStyle = this.color; g.beginPath(); g.moveTo(this.x, this.py); g.lineTo(nx, y); g.stroke();
    }
    this.x = nx; this.py = y;
    if (this.x >= this.c.width) { this.x = 0; this.py = null; }
  }
}

const ecg = new Sweep($('c-ecg'), '#3ef07a', -0.9, 1.6);
const pleth = new Sweep($('c-pleth'), '#3fd3ff', 0.42, 0.98);
const resp = new Sweep($('c-resp'), '#ffd84a', -1.3, 1.3);
const queue = [];
let lastT = performance.now(), acc = 0;
const RHY = ['NSR', 'BRADY', 'TACHY', 'AFIB', 'VTACH', 'VFIB', 'ASYSTOLE', 'DETERIORATE'];

function frame(t) {
  acc += (t - lastT) / 1000 * FS; lastT = t;
  if (queue.length > FS * 0.6) acc += queue.length - FS * 0.3;   // catch up after a stall
  while (acc >= 1 && queue.length) {
    const s = queue.shift(); acc -= 1;
    ecg.push(s[0]); pleth.push(s[1]); resp.push(s[2]);
    $('truth').textContent = RHY[s[4]] || '-';
  }
  if (!queue.length) acc = Math.min(acc, 1);
  requestAnimationFrame(frame);
}
requestAnimationFrame(frame);

// ------------------------------------------------------------------ state
const PRIO_CLASS = { 3: 'high', 2: 'med', 1: 'low' };
let seenEvents = new Set();

function fmtNs(ns) {
  if (!ns) return '-';
  if (ns < 1e3) return ns + ' ns';
  if (ns < 1e6) return (ns / 1e3).toFixed(ns < 1e4 ? 1 : 0) + ' µs';
  return (ns / 1e6).toFixed(2) + ' ms';
}

function render(s) {
  $('platform').textContent = s.platform || s.os;
  const g = s.grd, c = s.cop;
  $('hr').textContent = g.hr > 0 ? Math.round(g.hr) : '--';
  $('spo2').textContent = g.spo2 > 0 ? g.spo2 : '--';
  $('rr').textContent = c.inferences && c.feat && c.feat[7] >= 4 && c.feat[7] <= 60 ? Math.round(c.feat[7]) : '--';

  // alarm banner: ONLY the Guardian drives alarms
  const act = (g.active || []).slice().sort((a, b) => b.prio - a.prio);
  const b = $('banner');
  if (s.sen.failsafe) { b.className = 'banner high'; $('banner-text').textContent = 'GUARDIAN WATCHDOG — FAILSAFE ALARM'; }
  else if (act.length) {
    b.className = 'banner ' + PRIO_CLASS[act[0].prio];
    $('banner-text').textContent = act.map(a => a.name).join('  ·  ');
  } else { b.className = 'banner quiet'; $('banner-text').textContent = 'No active alarms'; }
  const names = act.map(a => a.name);
  document.querySelector('.num.ecg').classList.toggle('alarm', names.some(n => /ASYSTOLE|VFIB|BRADY|TACHY/.test(n)));
  document.querySelector('.num.pleth').classList.toggle('alarm', names.some(n => /SPO2/.test(n)));

  // AI
  const cls = c.cls || '-';
  const ai = $('ai-class');
  ai.textContent = c.inferences ? (cls === 'STABLE' ? 'Stable' : cls === 'AFIB' ? 'Possible atrial fibrillation' : 'Early deterioration risk') : 'warming up…';
  ai.className = 'ai-class' + (cls !== 'STABLE' && c.inferences ? ' warn' : '');
  (c.p || []).forEach((p, i) => { $('p' + i).style.width = (p * 100).toFixed(0) + '%'; $('pv' + i).textContent = (p * 100).toFixed(0) + '%'; });
  $('ai-meta').innerHTML = `prio <b>${c.prio}</b> · inference ${c.infer_us.toFixed(0)} µs · ${c.inferences} runs` +
    (c.storm ? ` · <b style="color:var(--med)">${c.storm} runaway threads</b>` : '') +
    (c.mem_mb ? ` · ${c.mem_mb} MB` : '');

  // processes
  const prioOf = { 'vitals-drv': '60 / tick 72', guardian: g.prio, copilot: c.prio, gateway: 12 };
  const rows = s.sen.procs.map(p => {
    const pc = p.name === 'guardian' ? 'safety' : p.name === 'copilot' ? 'ai' : '';
    return `<tr id="pr-${p.name}"><td><span class="dot ${p.up ? '' : 'down'}"></span>${p.name}</td><td>${p.pid}</td>` +
      `<td class="prio ${pc}">${prioOf[p.name]}</td><td>${p.restarts}</td><td>${p.restarts ? p.restart_ms.toFixed(2) + ' ms' : '-'}</td></tr>`;
  }).join('');
  $('procs').innerHTML = '<tr><th>process</th><th>pid</th><th>priority</th><th>restarts</th><th>last restart</th></tr>' + rows;
  $('failsafe').classList.toggle('hidden', !s.sen.failsafe);

  // latency
  const L = g.lat;
  $('l50').textContent = fmtNs(L.p50); $('l99').textContent = fmtNs(L.p99);
  $('l999').textContent = fmtNs(L.p999); $('lmax').textContent = fmtNs(L.max);
  $('lover').textContent = L.over; $('lover').style.color = L.over ? 'var(--high)' : 'var(--ok)';
  $('lat-meta').innerHTML = `${L.n.toLocaleString()} samples · guardian prio <b>${g.prio}</b>${g.naive ? ' <b style="color:var(--med)">(ablation: demoted)</b>' : ''}` +
    ` · driver tick jitter p99 ${fmtNs(s.drv.jitter.p99)} · readers ${s.drv.readers}` +
    (g.outages ? ` · last sensor outage ${g.outage_ms.toFixed(1)} ms` : '');
  drawHist(L.b);

  // toggles
  $('b-storm').classList.toggle('on', c.chaos === 'storm' || s.sen.chaos === 'storm');
  $('b-naive').classList.toggle('on', !!s.sen.naive);

  // events (newest first)
  const ol = $('events');
  for (const e of s.events) {
    const key = e.t + e.text;
    if (seenEvents.has(key)) continue;
    seenEvents.add(key);
    const li = document.createElement('li');
    li.className = 'k' + e.k;
    li.innerHTML = `<span>${e.t.toFixed(1).padStart(7)}s</span> <b>${e.text}</b>` + (e.k === 1 && e.ms ? ` <span>(decided ${fmtNs(e.ms * 1e6)} after acquisition)</span>` : '');
    ol.prepend(li);
    while (ol.children.length > 60) ol.lastChild.remove();
    if (e.k === 4) { const r = document.getElementById('pr-' + ['vitals-drv', 'guardian', 'copilot', 'gateway'][e.a]); if (r) r.classList.add('flash-row'); }
  }
}

function drawHist(buckets) {
  const cv = $('c-hist'), d = devicePixelRatio || 1, r = cv.getBoundingClientRect();
  cv.width = r.width * d; cv.height = r.height * d;
  const g = cv.getContext('2d'), W = cv.width, H = cv.height, padB = 16 * d;
  g.clearRect(0, 0, W, H);
  const lo = Math.log10(1e3), hi = Math.log10(1e8);        // 1 µs .. 100 ms
  const xOf = ns => (Math.log10(Math.max(ns, 1e3)) - lo) / (hi - lo) * W;
  const maxC = Math.max(1, ...buckets.map(b => b[1]));
  g.font = `${10 * d}px ui-monospace, Menlo, monospace`; g.fillStyle = '#7d8b98';
  [[1e3, '1µs'], [1e4, '10µs'], [1e5, '100µs'], [1e6, '1ms'], [1e7, '10ms'], [1e8, '']].forEach(([v, t]) => {
    g.fillRect(xOf(v), 0, 1, H - padB); if (t) g.fillText(t, xOf(v) + 3 * d, H - 3 * d);
  });
  for (let i = 0; i < buckets.length; i++) {
    const [edge, cnt] = buckets[i];
    const next = edge ? edge * 1.25 : 1e3;
    const x0 = xOf(edge || 1e3), x1 = Math.max(x0 + 2 * d, xOf(next));
    const h = Math.log10(1 + cnt) / Math.log10(1 + maxC) * (H - padB - 4 * d);
    g.fillStyle = edge >= 2e6 ? '#ff3b3b' : '#3ef07a';
    g.fillRect(x0, H - padB - h, x1 - x0 - d, h);
  }
  g.fillStyle = '#ff3b3b'; g.fillRect(xOf(2e6), 0, 2 * d, H - padB);
  g.fillText('2 ms budget', xOf(2e6) + 4 * d, 12 * d);
}

// ------------------------------------------------------------------ stream
function connect() {
  const es = new EventSource('events');
  es.addEventListener('w', ev => { const m = JSON.parse(ev.data); for (const s of m.d) queue.push(s); });
  es.addEventListener('s', ev => { try { render(JSON.parse(ev.data)); } catch (e) { console.error(e); } });
  es.onerror = () => { $('platform').textContent = 'reconnecting…'; };
}
connect();
setInterval(() => { $('clock').textContent = new Date().toLocaleTimeString(); }, 500);

// ------------------------------------------------------------------ controls
const post = (path, v) => fetch(`api/${path}?v=${encodeURIComponent(v ?? '')}`, { method: 'POST' });
document.querySelectorAll('#scenarios button').forEach(b => b.onclick = () => {
  post('scenario', b.dataset.s);
  if (!b.dataset.s.startsWith('lead')) document.querySelectorAll('#scenarios button').forEach(x => x.classList.toggle('active', x === b));
});
document.querySelectorAll('.chaos button[data-c]').forEach(b => b.onclick = () => {
  const on = b.dataset.c === 'storm' ? !b.classList.contains('on') : true;
  post('chaos', on ? b.dataset.c : 'none');
});
$('b-kill').onclick = () => post('killdriver');
$('b-naive').onclick = () => post('naive', $('b-naive').classList.contains('on') ? 0 : 1);
$('b-reset').onclick = () => post('reset');
