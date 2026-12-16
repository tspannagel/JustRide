// Workouts: model, .zwo read/write, load estimate, profile drawing, the generator and
// the editor view. Targets are fractions of FTP, as in .zwo, so a workout scales with
// whoever rides it. Only the elements the device's parser knows are written.
import { $, $$, api, esc, fmt, icon, toast, tile, zoneOf, zoneColor, ZONES, HR_ZONES, hrOfPct } from './core.js';

// ---- Model ------------------------------------------------------------------------
// Block: {type, dur, p, lo, hi, reps, on, off, onP, offP, cad, cadRest}
// Adaptive block: {type: 'adaptive', dur, p, avg, hrLo, hrHi, cadLo, cadHi, min, max}: the device
// steers the power (start p, or hold p on average) within min..max to meet the goals. hrLo/hrHi
// <= 1 are fractions of max HR (an HR zone, turned into bpm for the rider on the device), else bpm.

export const BLOCK_TYPES = {
  warmup: { label: 'Warm-up', fields: ['dur', 'lo', 'hi'] },
  steady: { label: 'Steady', fields: ['dur', 'p', 'cad'] },
  intervals: { label: 'Intervals', fields: ['reps', 'on', 'onP', 'off', 'offP', 'cad'] },
  ramp: { label: 'Ramp', fields: ['dur', 'lo', 'hi'] },
  free: { label: 'Free ride', fields: ['dur'] },
  cooldown: { label: 'Cool-down', fields: ['dur', 'hi', 'lo'] },
  adaptive: { label: 'Adaptive', fields: ['dur', 'p', 'avg', 'hr', 'cadR', 'bounds'] },
};
export const MAX_ADAPTIVE = 16;  // WORKOUT_MAX_GOALS on the device
// Default bounds as on the device (workout_add_goal): -30 % / +15 %, at least 30 % FTP
export const adaptMin = (b) => b.min || Math.max(0.3, b.p * 0.7);
export const adaptMax = (b) => Math.max(adaptMin(b), b.max || b.p * 1.15);
const NEW_BLOCK = {
  warmup: { dur: 300, lo: 0.45, hi: 0.75 }, steady: { dur: 600, p: 0.75 },
  intervals: { reps: 4, on: 240, onP: 1.1, off: 240, offP: 0.5 }, ramp: { dur: 300, lo: 0.6, hi: 0.9 },
  free: { dur: 600 }, cooldown: { dur: 300, hi: 0.65, lo: 0.4 },
  adaptive: { dur: 1800, p: 0.65, avg: false, hrLo: HR_ZONES[1].lo, hrHi: HR_ZONES[1].hi },
};

export const blockDur = (b) => (b.type === 'intervals' ? b.reps * (b.on + b.off) : b.dur);
export const totalDur = (w) => w.blocks.reduce((a, b) => a + blockDur(b), 0);
const segments = (w) => w.blocks.reduce((a, b) => a + (b.type === 'intervals' ? 2 * b.reps : 1), 0);  // the device keeps 200

// Per-second target as a fraction of FTP (free ride: null)
function expand(w) {
  const out = [];
  for (const b of w.blocks) {
    if (b.type === 'intervals') {
      for (let r = 0; r < b.reps; r++) {
        for (let i = 0; i < b.on; i++) out.push(b.onP);
        for (let i = 0; i < b.off; i++) out.push(b.offP);
      }
    } else if (b.type === 'free') {
      for (let i = 0; i < b.dur; i++) out.push(null);
    } else if (b.type === 'steady' || b.type === 'adaptive') {
      for (let i = 0; i < b.dur; i++) out.push(b.p);
    } else {
      // Warm-up and ramp climb from lo to hi; a cool-down starts at hi and ends at lo
      const [from, to] = b.type === 'cooldown' ? [b.hi, b.lo] : [b.lo, b.hi];
      for (let i = 0; i < b.dur; i++) out.push(from + ((to - from) * i) / Math.max(1, b.dur - 1));
    }
  }
  return out;
}

// Estimated load. Free-ride time counts as easy endurance (60 % FTP).
export function load(w, ftp) {
  const s = expand(w).map((v) => (v == null ? 0.6 : v));
  if (!s.length) return { secs: 0, tss: 0, if: 0, avgW: 0, kj: 0 };
  let sum = 0, sum4 = 0, roll = 0;
  const win = [];
  for (const v of s) {
    sum += v;
    win.push(v); roll += v;
    if (win.length > 30) roll -= win.shift();
    sum4 += (roll / win.length) ** 4;
  }
  const IF = (sum4 / s.length) ** 0.25;
  return { secs: s.length, if: IF, tss: (s.length / 3600) * IF * IF * 100, avgW: (sum / s.length) * ftp, kj: (sum * ftp) / 1000 };
}

// ---- .zwo ---------------------------------------------------------------------------

const xmlEsc = (v) => String(v).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const p3 = (v) => (Math.round(v * 1000) / 1000).toFixed(3).replace(/0+$/, '').replace(/\.$/, '.0');

const hrAttr = (v) => (v <= 1 ? p3(v) : Math.round(v));

// HR goal of an adaptive block: 'off', a zone index, 'pct' (other % of max HR) or 'bpm'
export function hrMode(b) {
  if (!b.hrLo || !b.hrHi) return 'off';
  if (b.hrHi > 1) return 'bpm';
  const z = HR_ZONES.findIndex((h) => Math.abs(h.lo - b.hrLo) < 0.001 && Math.abs(h.hi - b.hrHi) < 0.001);
  return z >= 0 ? z : 'pct';
}

export function toZwo(w) {
  const cad = (b) => (b.cad ? ` Cadence="${Math.round(b.cad)}"` : '');
  const el = (b) => {
    switch (b.type) {
      case 'warmup': return `<Warmup Duration="${b.dur}" PowerLow="${p3(b.lo)}" PowerHigh="${p3(b.hi)}"${cad(b)}/>`;
      case 'cooldown': return `<Cooldown Duration="${b.dur}" PowerLow="${p3(b.hi)}" PowerHigh="${p3(b.lo)}"${cad(b)}/>`;
      case 'ramp': return `<Ramp Duration="${b.dur}" PowerLow="${p3(b.lo)}" PowerHigh="${p3(b.hi)}"${cad(b)}/>`;
      case 'steady': return `<SteadyState Duration="${b.dur}" Power="${p3(b.p)}"${cad(b)}/>`;
      case 'adaptive': return `<SteadyState Duration="${b.dur}" Power="${p3(b.p)}"${b.avg ? ' JrAvg="1"' : ''}${
        b.hrLo && b.hrHi ? ` JrHrLow="${hrAttr(b.hrLo)}" JrHrHigh="${hrAttr(b.hrHi)}"` : ''}${b.cadLo && b.cadHi ? ` JrCadLow="${b.cadLo}" JrCadHigh="${b.cadHi}"` : ''}${
        b.min ? ` JrMin="${p3(b.min)}"` : ''}${b.max ? ` JrMax="${p3(b.max)}"` : ''}/>`;
      case 'free': return `<FreeRide Duration="${b.dur}"/>`;
      case 'intervals': return `<IntervalsT Repeat="${b.reps}" OnDuration="${b.on}" OffDuration="${b.off}" ` +
        `OnPower="${p3(b.onP)}" OffPower="${p3(b.offP)}"${cad(b)}${b.cadRest ? ` CadenceResting="${Math.round(b.cadRest)}"` : ''}/>`;
      default: return '';
    }
  };
  return `<?xml version="1.0" encoding="UTF-8"?>
<workout_file>
    <author>JustRide</author>
    <name>${xmlEsc(w.name)}</name>
    <description>${xmlEsc(w.description || '')}</description>
    <sportType>bike</sportType>
    <workout${w.rampTest ? ' JrRampTest="1"' : ''}>
${w.blocks.map((b) => `        ${el(b)}`).join('\n')}
    </workout>
</workout_file>
`;
}

// Zwift writes a cool-down as PowerLow (start) > PowerHigh (end); our model keeps hi = start
export function fromZwo(xml, fallbackName = 'Workout') {
  const doc = new DOMParser().parseFromString(xml, 'application/xml');
  if (doc.querySelector('parsererror')) throw new Error('not a valid .zwo file');
  const n = (el, a, d = 0) => (el.hasAttribute(a) ? Number(el.getAttribute(a)) : d);
  const blocks = [];
  for (const el of doc.querySelectorAll('workout > *')) {
    const cad = n(el, 'Cadence') || undefined;
    switch (el.tagName) {
      case 'Warmup': blocks.push({ type: 'warmup', dur: n(el, 'Duration'), lo: n(el, 'PowerLow'), hi: n(el, 'PowerHigh'), cad }); break;
      case 'Cooldown': blocks.push({ type: 'cooldown', dur: n(el, 'Duration'), hi: n(el, 'PowerLow'), lo: n(el, 'PowerHigh'), cad }); break;
      case 'Ramp': blocks.push({ type: 'ramp', dur: n(el, 'Duration'), lo: n(el, 'PowerLow'), hi: n(el, 'PowerHigh'), cad }); break;
      case 'SteadyState': {
        const g = { avg: n(el, 'JrAvg') >= 0.5, hrLo: n(el, 'JrHrLow'), hrHi: n(el, 'JrHrHigh'), cadLo: n(el, 'JrCadLow'), cadHi: n(el, 'JrCadHigh') };
        const adaptive = g.avg || (g.hrLo && g.hrHi) || (g.cadLo && g.cadHi);
        blocks.push(adaptive ? { type: 'adaptive', dur: n(el, 'Duration'), p: n(el, 'Power'), ...g, min: n(el, 'JrMin') || undefined, max: n(el, 'JrMax') || undefined }
          : { type: 'steady', dur: n(el, 'Duration'), p: n(el, 'Power'), cad });
        break;
      }
      case 'FreeRide': blocks.push({ type: 'free', dur: n(el, 'Duration') }); break;
      case 'IntervalsT': blocks.push({ type: 'intervals', reps: n(el, 'Repeat', 1), on: n(el, 'OnDuration'), off: n(el, 'OffDuration'),
        onP: n(el, 'OnPower'), offP: n(el, 'OffPower'), cad, cadRest: n(el, 'CadenceResting') || undefined }); break;
      default: break;  // the device skips unknown elements too
    }
  }
  return {
    rampTest: Number(doc.querySelector('workout_file > workout')?.getAttribute('JrRampTest')) >= 0.5,
    name: doc.querySelector('workout_file > name')?.textContent.trim() || fallbackName,
    description: doc.querySelector('workout_file > description')?.textContent.trim() || '',
    blocks,
  };
}

// Device file names: letters, digits, space . _ - only; ≤ 60 characters with ".zwo"
export const fileName = (name) => `${name.replace(/[^A-Za-z0-9 ._-]/g, '-').replace(/\s+/g, ' ').trim().slice(0, 56) || 'Workout'}.zwo`;

// ---- Profile drawing ------------------------------------------------------------------

// One continuous curve: the power target per pixel, softened at steps so intervals
// flow into each other; the colour follows the zone along the curve and blends at
// zone changes; a crisp line along the top. Drawn at the element's pixel width (drawProfile).
let gradId = 0;
export function profileSvg(w, { height = 180, width = 1000, compact = false } = {}) {
  const total = totalDur(w);
  if (!total) return `<svg class="profile" viewBox="0 0 100 ${height}" preserveAspectRatio="none"></svg>`;
  const s = expand(w);
  const top = Math.max(1.3, ...s.filter((v) => v != null).map((v) => v + 0.1));
  const W = Math.max(20, Math.round(width)), H = height, y = (f) => H - 2 - (f / top) * (H - 8);
  // Target per pixel column (free ride: 60 % FTP, drawn grey)
  const raw = [], free = [];
  for (let x = 0; x < W; x++) {
    const v = s[Math.min(s.length - 1, Math.floor(((x + 0.5) / W) * total))];
    raw.push(v == null ? 0.6 : v);
    free.push(v == null);
  }
  // Two box blurs ≈ a smooth S-curve at every step; ramps stay straight
  const blur = (a, r) => a.map((_, x) => { let sum = 0, n = 0; for (let k = x - r; k <= x + r; k++) { sum += a[Math.max(0, Math.min(W - 1, k))]; n++; } return sum / n; });
  const r = compact ? 1 : Math.max(2, Math.round(W / 200));
  const v = blur(blur(raw, r), r);
  const pts = v.map((f, x) => `${x + 0.5} ${y(f).toFixed(1)}`);
  const line = `M0 ${y(v[0]).toFixed(1)}L${pts.join('L')}L${W} ${y(v[W - 1]).toFixed(1)}`;
  // Horizontal colour: a stop pair around every zone change
  const color = (x) => (free[x] ? 'var(--text-3)' : `var(--z${zoneOf(raw[x]) + 1})`);
  const blend = compact ? 2 : 6;
  const stops = [[0, color(0)]];
  for (let x = 1; x < W; x++) {
    if (color(x) === color(x - 1)) continue;
    const a = Math.max(stops[stops.length - 1][0], x - blend), b = Math.min(W, x + blend);
    stops.push([a, color(x - 1)], [b, color(x)]);
  }
  stops.push([W, color(W - 1)]);
  const id = `pg${++gradId}`;
  const grad = `<linearGradient id="${id}" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="${W}" y2="0">${
    stops.map(([x, c]) => `<stop offset="${(x / W).toFixed(4)}" style="stop-color:${c}"/>`).join('')}</linearGradient>`;
  // Adaptive blocks: a band where the device may steer the power
  let t0 = 0;
  const bands = [];
  for (const b of w.blocks) {
    const d = blockDur(b);
    if (b.type === 'adaptive') {
      const xa = (t0 / total) * W, xb = ((t0 + d) / total) * W, ya = y(adaptMax(b)), yb = y(adaptMin(b));
      bands.push(`<rect x="${xa}" y="${ya}" width="${xb - xa}" height="${yb - ya}" rx="${compact ? 1 : 4}" class="adapt-band"/>`);
    }
    t0 += d;
  }
  const ftp = y(1);
  return `<svg class="profile${compact ? ' compact' : ''}" viewBox="0 0 ${W} ${H}" preserveAspectRatio="none" role="img"
    aria-label="Workout profile, ${fmt.hm(total)}"><defs>${grad}</defs>
    <path d="${line}L${W} ${H}L0 ${H}Z" class="area" fill="url(#${id})" mask="url(#pg-fade)"/>${bands.join('')}
    <path d="${line}" class="line" style="stroke:url(#${id})"/>
    ${compact ? '' : `<path d="${line}" class="shine"/><line x1="0" x2="${W}" y1="${ftp}" y2="${ftp}" class="ftp-line"/>`}</svg>`;
}

// Draws into el at its current width and again whenever el is resized
const profileRedraw = new Map();
let profileObserver = null;
export function drawProfile(el, w, opts = {}) {
  const render = () => { el.innerHTML = profileSvg(w, { ...opts, width: el.clientWidth || 1000 }); };
  profileObserver ??= new ResizeObserver((entries) => entries.forEach((e) => profileRedraw.get(e.target)?.()));
  if (!profileRedraw.has(el)) profileObserver.observe(el);
  profileRedraw.set(el, render);
  render();
}

// ---- Generator ------------------------------------------------------------------------
// ctx: {ftp, tsb, best: {60, 300, 1200}} from the rider's history (all optional).

export const GEN_TYPES = {
  recovery: { label: 'Recovery', zone: 0, about: 'Very easy spinning to absorb training.' },
  endurance: { label: 'Endurance', zone: 1, about: 'Steady aerobic base, the bulk of any plan.' },
  tempo: { label: 'Tempo', zone: 2, about: 'Long, moderately hard blocks.' },
  sweetspot: { label: 'Sweet spot', zone: 3, about: 'Just under threshold: lots of training per hour of fatigue.' },
  threshold: { label: 'Threshold', zone: 3, about: 'At FTP, to push it up.' },
  vo2: { label: 'VO2max', zone: 4, about: 'Hard 2–5 minute efforts for top-end aerobic power.' },
  anaerobic: { label: 'Sprints', zone: 5, about: 'Short all-out efforts with long recovery.' },
  ramptest: { label: 'FTP ramp test', zone: 6, about: 'From 1.5 W/kg, +0.25 W/kg every minute until you can\'t hold it; the device ends the test then. FTP = 75 % of your best minute.' },
  hrsteady: { label: 'HR zone 2', zone: 1, about: 'Endurance in heart-rate zone 2 (60–70 % of your max HR): the power follows your heart rate.' },
  holdavg: { label: 'Steady average', zone: 2, about: 'Holds an average power; an HR ceiling and a cadence range keep it honest.' },
};

export function adaptation(ctx) {
  const notes = [];
  let factor = 1;
  const tsb = ctx?.tsb;
  if (tsb != null) {
    if (tsb < -30) { factor = 0.94; notes.push(`Form ${Math.round(tsb)} (very tired): targets 6 % lower`); }
    else if (tsb < -15) { factor = 0.97; notes.push(`Form ${Math.round(tsb)} (tired): targets 3 % lower`); }
    else if (tsb > 15) { factor = 1.02; notes.push(`Form +${Math.round(tsb)} (fresh): targets 2 % higher`); }
    else notes.push(`Form ${Math.round(tsb)}: normal targets`);
  }
  const ftp = ctx?.ftp, b = ctx?.best || {};
  const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
  let vo2 = 1.12, an = 1.5;
  if (ftp && b[300]) { vo2 = clamp((0.95 * b[300]) / ftp, 1.06, 1.25); notes.push(`VO2max at ${Math.round(vo2 * 100)} % from your 5-min best (${b[300]} W)`); }
  if (ftp && b[60]) { an = clamp((0.85 * b[60]) / ftp, 1.25, 1.8); }
  if (ftp && b[1200] && b[1200] * 0.95 > ftp * 1.03) notes.push(`Your 20-min best suggests an FTP of ${Math.round(b[1200] * 0.95)} W (now ${ftp} W)`);
  return { factor, vo2, an, notes };
}

// ---- Formats ------------------------------------------------------------------------
// The same training aim in different shapes, so a plan doesn't ride the same session every week.
// A plan rotates through a type's formats (plan.js: sessionWorkout), the generator lets you pick.
// build(m, x) adds the main set through the builder m (see mainSet) and returns the name;
// x = {d: difficulty 1–5, k: intensity shift for d, a: adaptation}. Only elements the device
// parses: SteadyState, Ramp, IntervalsT, FreeRide.
const mins = (s) => (s >= 60 ? `${Math.round(s / 60)}min` : `${s}s`);
const pick = (arr, d) => arr[d - 1];
// Most hard work in one session (seconds); a long day fills the rest with easy riding
const TEMPO_MAX = 7200, SS_MAX = 5400, TH_MAX = 3600, VO2_MAX = 1800;
const FORMATS = {
  endurance: [
    { label: 'Steady', about: 'One long, even block.', build: (m, { d, k }) => {
      if (d >= 4) {  // with tempo bursts
        const burst = 300, reps = Math.max(1, Math.floor(m.left / 1200));
        const easy = Math.floor((m.left - reps * burst) / (reps + 1));
        for (let r = 0; r < reps; r++) { m.steady(easy, 0.66 + k); m.steady(burst, 0.82); }
      }
      m.fill(0.65 + k); return 'Endurance';
    } },
    { label: 'Cadence drills', about: 'A minute of fast pedalling (110 rpm) every 10 minutes.', build: (m, { k }) => {
      m.iv(Math.max(1, Math.floor(m.left / 600)), 540, 60, 0.65 + k, 0.68 + k, { cadRest: 110 });
      m.fill(0.65 + k); return 'Endurance cadence drills';
    } },
    { label: 'Surges', about: '20 seconds hard every 10 minutes: wakes the legs up without tiring them.', build: (m, { d, k }) => {
      m.iv(Math.max(1, Math.floor(m.left / 600)), 580, 20, 0.65 + k, pick([1.1, 1.2, 1.3, 1.4, 1.5], d), { cadRest: 100 });
      m.fill(0.65 + k); return 'Endurance with surges';
    } },
    { label: 'Free ride', about: 'Free riding in the middle: ride as you like, shift with your controller, attack when you feel like it.', build: (m, { d, k }) => {
      const free = pick([300, 420, 600, 720, 900], d), two = m.left >= 5400;
      const easy = Math.floor((m.left - free * (two ? 2 : 1)) / (two ? 3 : 2));
      m.steady(easy, 0.65 + k); m.free(free);
      if (two) { m.steady(easy, 0.65 + k); m.free(free); }
      m.fill(0.65 + k); return 'Endurance with free ride';
    } },
    { label: 'Tempo finish', about: 'Easy most of the way, then tempo to the end.', build: (m, { d, k }) => {
      const fin = Math.min(Math.floor(m.left / 3 / 60) * 60, pick([600, 720, 900, 1200, 1500], d));
      m.steady(m.left - fin, 0.65 + k); m.steady(fin, 0.8 + k); return `Endurance, ${mins(fin)} tempo finish`;
    } },
  ],
  tempo: [
    { label: 'Long blocks', about: 'Long tempo blocks with 5 min easy between.', build: (m, { d, k }) =>
      `Tempo ${m.sets(pick([600, 900, 900, 1200, 1200], d), 300, 0.8 + k, 0.6, undefined, TEMPO_MAX)}` },
    { label: 'Surges', about: 'Tempo with a 20-second surge every 3 minutes.', build: (m, { d, k }) => {
      const reps = pick([4, 5, 5, 6, 6], d);
      const n = m.repeat(reps * 180, 300, () => m.iv(reps, 160, 20, 0.8 + k, 1.2), Math.floor(TEMPO_MAX / (reps * 180)));
      return `Tempo with surges ${n}x${mins(reps * 180)}`;
    } },
    { label: 'Torque and spin', about: 'Tempo alternating between a big gear (65 rpm) and fast legs (100 rpm).', build: (m, { k }) => {
      const n = m.repeat(1200, 300, () => { m.steady(300, 0.8 + k, 65); m.steady(300, 0.8 + k, 100); m.steady(300, 0.8 + k, 65); m.steady(300, 0.8 + k, 100); },
        TEMPO_MAX / 1200);
      return `Tempo torque and spin ${n}x20min`;
    } },
  ],
  sweetspot: [
    { label: 'Long blocks', about: 'Long steady blocks with 5 min easy between.', build: (m, { d, k }) => {
      const on = pick([480, 600, 720, 900, 1200], d);
      return `Sweet spot ${m.sets(on, 300, 0.9 + k / 2, 0.55, undefined, SS_MAX)}`;
    } },
    { label: 'Over-unders', about: 'A minute just over FTP every 3 minutes: you learn to recover while still working.', build: (m, { d, k }) => {
      const reps = pick([3, 3, 4, 4, 5], d);
      const n = m.repeat(reps * 180, 300, () => m.iv(reps, 120, 60, 0.88 + k / 2, 1.04 + k / 2), Math.floor(SS_MAX / (reps * 180)));
      return `Over-unders ${n}x${mins(reps * 180)}`;
    } },
    { label: 'Pyramid', about: 'Efforts that get longer, then shorter again, 3 min easy between.', build: (m, { d, k }) => {
      const base = pick([480, 540, 600, 720, 840], d);
      m.pyramid([0.6, 0.8, 1, 0.8, 0.6].map((f) => f * base), 180, 0.9 + k / 2); return 'Sweet spot pyramid';
    } },
    { label: 'Builders', about: 'Each block steps up: tempo, sweet spot, then just under FTP.', build: (m, { d, k }) => {
      const st = pick([240, 270, 300, 330, 360], d), blk = st * 2 + Math.round(st * 0.6 / 30) * 30;
      const n = m.repeat(blk, 300, () => { m.steady(st, 0.85 + k / 2); m.steady(st, 0.92 + k / 2); m.steady(blk - 2 * st, 0.97 + k / 2); },
        Math.floor(SS_MAX / blk));
      return `Sweet spot builders ${n}x${mins(blk)}`;
    } },
  ],
  threshold: [
    { label: 'Long efforts', about: 'Efforts at FTP, half as long easy between.', build: (m, { d, k }) => {
      const on = pick([360, 480, 600, 720, 900], d);
      return `Threshold ${m.sets(on, Math.round(on / 2), 0.98 + k / 2, 0.55, undefined, TH_MAX)}`;
    } },
    { label: 'Over-unders', about: 'Three minutes just under FTP, one just over, without a break.', build: (m, { d, k }) => {
      const reps = pick([2, 3, 3, 4, 4], d);
      const n = m.repeat(reps * 240, 300, () => m.iv(reps, 180, 60, 0.95 + k / 2, 1.06 + k / 2), Math.floor(TH_MAX / (reps * 240)));
      return `Threshold over-unders ${n}x${mins(reps * 240)}`;
    } },
    { label: 'Ladders', about: 'Each effort climbs from below to above FTP.', build: (m, { d, k }) => {
      const len = pick([480, 600, 720, 840, 960], d);
      const n = m.repeat(len, 300, () => m.ramp(len, 0.9 + k / 2, 1.05 + k / 2), pick([2, 2, 3, 3, 3], d));
      return `Threshold ladders ${n}x${mins(len)}`;
    } },
    { label: 'Cruise intervals', about: 'Shorter efforts at FTP with only 2 min easy between.', build: (m, { d, k }) => {
      const on = pick([240, 300, 360, 360, 420], d);
      return `Cruise intervals ${m.sets(on, 120, 0.98 + k / 2, 0.6, undefined, Math.min(TH_MAX, on * pick([5, 6, 6, 7, 8], d)))}`;
    } },
  ],
  vo2: [
    { label: 'Long efforts', about: 'Efforts of 2–5 minutes, as long easy between.', build: (m, { d, k, a }) => {
      const on = pick([120, 180, 180, 240, 300], d);
      return `VO2max ${m.sets(on, on, a.vo2 + k / 2, 0.5, 100, VO2_MAX)}`;
    } },
    { label: '30/30s', about: 'Sets of 30 seconds hard, 30 seconds easy.', build: (m, { d, k, a }) => {
      const reps = pick([6, 8, 8, 10, 12], d);
      const n = m.repeat(reps * 60, 300, () => m.iv(reps, 30, 30, a.vo2 + 0.15 + k / 2, 0.5, { cad: 100 }), pick([2, 3, 3, 4, 4], d));
      return `VO2max 30/30s ${n}x${reps}`;
    } },
    { label: '40/20s', about: 'Sets of 40 seconds hard with only 20 seconds easy.', build: (m, { d, k, a }) => {
      const reps = pick([6, 7, 8, 9, 10], d);
      const n = m.repeat(reps * 60, 300, () => m.iv(reps, 40, 20, a.vo2 + 0.08 + k / 2, 0.5, { cad: 100 }), pick([2, 3, 3, 3, 4], d));
      return `VO2max 40/20s ${n}x${reps}`;
    } },
    { label: 'Descending', about: '4, 3, 2 and 1 minute, each a bit harder than the one before.', build: (m, { d, k, a }) => {
      const n = m.repeat(960, 300, () => {
        [240, 180, 120, 60].forEach((on, i) => { m.steady(on, a.vo2 + 0.04 * i + k / 2, 100); if (i < 3) m.steady(120, 0.5); });
      }, pick([1, 2, 2, 3, 3], d));
      return `VO2max 4-3-2-1 x${n}`;
    } },
  ],
  anaerobic: [
    { label: '30 s sprints', about: '30 seconds all-out with long recovery.', build: (m, { d, k, a }) =>
      `Sprints ${m.sets(30, pick([210, 180, 150, 120, 90], d), a.an + k, 0.5, 110, 30 * pick([10, 12, 15, 18, 20], d))}` },
    { label: 'Short sprints', about: '15-second sprints in sets of five.', build: (m, { d, k, a }) => {
      const n = m.repeat(5 * 180, 300, () => m.iv(5, 15, 165, a.an + 0.25 + k, 0.5, { cad: 110 }), pick([2, 2, 3, 3, 4], d));
      return `Short sprints ${n}x5`;
    } },
    { label: 'Attacks', about: 'Tempo, then a minute hard and a sprint, like a race finale.', build: (m, { d, k, a }) => {
      const n = m.repeat(560, 240, () => { m.steady(480, 0.78 + k); m.steady(60, 1.15 + k); m.steady(20, a.an + k, 110); }, pick([3, 4, 5, 6, 6], d));
      return `Attacks x${n}`;
    } },
  ],
};

// Format labels for a type ([] when it has only one shape)
export const formats = (type) => (FORMATS[type] || []).map((f) => f.label);

// Builder for the main set: blocks go in order, m.left is the time still free.
function mainSet(main, P) {
  const blocks = [];
  let used = 0;
  const add = (b) => { blocks.push(b); used += blockDur(b); };
  const m = {
    blocks,
    get left() { return main - used; },
    steady: (dur, p, cad) => { if (dur > 0) add({ type: 'steady', dur: Math.round(dur), p: P(p), cad }); },
    ramp: (dur, lo, hi) => add({ type: 'ramp', dur, lo: P(lo), hi: P(hi) }),
    free: (dur) => add({ type: 'free', dur }),
    iv: (reps, on, off, onP, offP, { cad, cadRest } = {}) => add({ type: 'intervals', reps, on, off, onP: P(onP), offP: P(offP), cad, cadRest }),
    // The rest of the main set easy (60 % FTP unless given)
    fill: (p = 0.6) => { if (m.left >= 20) m.steady(m.left, p); },
    // Equal intervals filling the main set, at most `work` seconds hard, the rest easy; an
    // effort that doesn't fit once gets shorter. Returns "4x10min"
    sets: (on, off, onP, offP, cad, work = Infinity) => {
      if (on + off > m.left) on = Math.max(Math.min(on, 60), Math.floor((m.left - off) / 60) * 60);
      const reps = Math.max(1, Math.min(Math.floor(work / on), Math.floor(m.left / (on + off))));
      m.iv(reps, on, off, onP, offP, { cad });
      m.fill(); return `${reps}x${mins(on)}`;
    },
    // Sets of len seconds (each added by fn) with rest easy between, as many as fit (at most max)
    repeat: (len, rest, fn, max = Infinity) => {
      const n = Math.max(1, Math.min(max, Math.floor((m.left + rest) / (len + rest))));
      for (let i = 0; i < n; i++) { fn(); if (i < n - 1) m.steady(rest, 0.55); }
      m.fill(); return n;
    },
    // Efforts (seconds) with rest between, shrunk to fit; 30-second steps
    pyramid: (efforts, rest, p) => {
      const work = efforts.reduce((a, b) => a + b, 0), restAll = rest * (efforts.length - 1);
      const f = Math.min(1, Math.max(0, (m.left - restAll) / work));
      efforts.forEach((e, i) => { m.steady(Math.max(60, Math.round((e * f) / 30) * 30), p); if (i < efforts.length - 1) m.steady(rest, 0.55); });
      m.fill();
    },
  };
  return m;
}

// minutes: total length; difficulty 1–5; adapt: use ctx; variant: which format (any number,
// taken modulo the type's formats)
export function generate(type, minutes, difficulty, ctx, adapt = true, variant = 0) {
  const a = adapt ? adaptation(ctx) : { factor: 1, vo2: 1.12, an: 1.5, notes: [] };
  const d = Math.min(5, Math.max(1, difficulty));
  const k = (d - 3) * 0.02;            // intensity shift per difficulty step
  const P = (v) => Math.round(v * a.factor * 1000) / 1000;
  const total = minutes * 60;
  if (type === 'ramptest') return rampTest(ctx);
  if (!GEN_TYPES[type]) throw new Error(`unknown type ${type}`);
  const wu = 300, cd = 300;  // 5 min warm-up and cool-down for every type
  const main = Math.max(300, total - wu - cd);
  const m = mainSet(main, P);
  const list = FORMATS[type], v = list ? ((Math.floor(variant) % list.length) + list.length) % list.length : 0;
  let name;
  switch (type) {
    case 'recovery':
      m.steady(main, 0.5, 90); name = `Recovery ${minutes}min`; break;
    case 'hrsteady':  // HR ranges as fractions of max HR: the device uses the rider's max HR on the day
      m.blocks.push({ type: 'adaptive', dur: main, p: P(0.65 + k), avg: false, hrLo: HR_ZONES[1].lo, hrHi: HR_ZONES[1].hi });
      name = `HR zone 2 ${minutes}min`; break;
    case 'holdavg':
      m.blocks.push({ type: 'adaptive', dur: main, p: P(0.75 + k), avg: true, hrLo: 0.72, hrHi: Math.round((0.85 + k) * 100) / 100, cadLo: 85, cadHi: 95 });
      name = `Steady average ${minutes}min`; break;
    default:
      name = list[v].build(m, { d, k, a });
      if (type === 'endurance') name += ` ${minutes}min`;
  }
  const blocks = [{ type: 'warmup', dur: wu, lo: 0.45, hi: type === 'recovery' ? 0.5 : 0.72 }, ...m.blocks,
    { type: 'cooldown', dur: cd, hi: type === 'recovery' ? 0.5 : 0.6, lo: 0.4 }];
  const notes = a.notes.filter((n) => type === 'vo2' || !n.startsWith('VO2max'));
  const about = GEN_TYPES[type].about + (list ? ` ${list[v].label}: ${list[v].about}` : '') +
    (notes.length ? ` Adapted: ${notes.join('; ')}.` : '');
  return { name, description: about, blocks, format: list ? list[v].label : null, generated: { type, minutes, difficulty: d, variant: v } };
}

// Same steps as the device (workout_ramp_test in workout.c), from body weight so a first test
// needs no FTP. The device rebuilds them for the rider and Max ERG at the start (JrRampTest).
export function rampSteps(kg) {
  return { start: Math.round(kg * 0.3) * 5, step: Math.max(10, Math.floor((kg + 10) / 20) * 5) };
}

function rampTest(ctx) {
  const kg = ctx?.weight || 75, ftp = ctx?.ftp || 200;
  const { start, step } = rampSteps(kg);
  const top = Math.max(7 * kg, 2 * ftp);
  const f = (w) => Math.round((w / ftp) * 1000) / 1000;
  const blocks = [{ type: 'warmup', dur: 300, lo: f(Math.floor(start / 2)), hi: f(start) }];
  for (let w = start; w <= top; w += step) blocks.push({ type: 'steady', dur: 60, p: f(w) });
  blocks.push({ type: 'cooldown', dur: 300, hi: f(start), lo: f(Math.floor(start / 2)) });
  return { name: 'FTP ramp test', description: GEN_TYPES.ramptest.about, blocks, rampTest: true,
    generated: { type: 'ramptest', minutes: 30, difficulty: 3 } };
}

// ---- Editor view ------------------------------------------------------------------------

const state = { w: null, file: null, dirty: false, list: [], ctx: null, ftp: 200 };
const pct = (v) => Math.round((v || 0) * 100);
const mmss = (s) => `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`;
const parseMmss = (t) => {
  const m = String(t).trim().match(/^(\d+)(?::(\d{1,2}))?$/);
  return m ? Number(m[1]) * 60 + Number(m[2] || 0) : null;
};

export function initWorkouts(ctxFn) {
  state.ctxFn = ctxFn;
  const root = $('#workouts');
  root.addEventListener('input', onInput);
  root.addEventListener('click', onClick);
  $('#wo-import').addEventListener('change', onImport);
  window.addEventListener('beforeunload', (e) => { if (state.dirty) e.preventDefault(); });
}

export async function showWorkouts() {
  state.ctx = state.ctxFn();
  state.ftp = state.ctx.ftp || 200;
  $('#wo-ftp').value = state.ftp;
  await refreshList();
  if (!state.w) newWorkout(generate('sweetspot', 60, 3, state.ctx), null);
  render();
}

async function refreshList() {
  try {
    state.list = (await api.workouts()).filter((f) => /\.zwo$/i.test(f.name)).sort((a, b) => a.name.localeCompare(b.name));
  } catch {
    state.list = [];
  }
  const el = $('#wo-list');
  el.innerHTML = state.list.length ? state.list.map((f) => `<button class="lib-item${f.name === state.file ? ' active' : ''}"
      data-open="${esc(f.name)}">${icon(f.name.startsWith('Plan ') ? 'calendar' : 'file')}<span>${esc(f.name.replace(/\.zwo$/i, ''))}</span></button>`).join('')
    : `<p class="muted small">No workouts on the device yet.</p>`;
}

function newWorkout(w, file) {
  state.w = structuredClone(w);
  state.file = file;
  state.dirty = false;
}

function render() {
  const w = state.w;
  $('#wo-name').value = w.name;
  $('#wo-desc').value = w.description;
  renderStats();
  $('#wo-blocks').innerHTML = w.blocks.map(blockRow).join('') ||
    `<p class="muted small">Add blocks with the buttons below, or let the generator build one.</p>`;
  $('#wo-delete').hidden = !state.file;
  $$('#wo-list .lib-item').forEach((b) => b.classList.toggle('active', b.dataset.open === state.file));
}

function renderStats() {
  const w = state.w, L = load(w, state.ftp);
  drawProfile($('#wo-profile'), w, { height: 200 });
  $('#wo-stats').innerHTML = [
    tile('Duration', fmt.dur(L.secs), '', '', 'clock'),
    tile('Load', fmt.num(L.tss), 'TSS', 'load', 'bars'),
    tile('Intensity', fmt.num(L.if, 2), 'IF', 'load', 'target'),
    tile('Average', fmt.num(L.avgW), 'W', 'power', 'zap'),
    tile('Work', fmt.num(L.kj), 'kJ', 'power', 'energy'),
  ].join('') + (segments(w) > 200 ? '<p class="error wide">Too long for the device: it runs the first 200 steps only (an interval repeat counts as two).</p>' : '')
    + (w.blocks.filter((b) => b.type === 'adaptive').length > MAX_ADAPTIVE ? `<p class="error wide">The device steers at most ${MAX_ADAPTIVE} adaptive blocks; the others run at their fixed power.</p>` : '');
  $('#wo-save').classList.toggle('pulse', state.dirty);
}

function blockRow(b, i) {
  const T = BLOCK_TYPES[b.type];
  const f = (key) => {
    const watts = (v) => `<span class="watts">${Math.round((v || 0) * state.ftp)} W</span>`;
    switch (key) {
      case 'dur': return field('Time', `<input data-k="dur" value="${mmss(b.dur)}" inputmode="numeric" class="t">`);
      case 'on': return field('On', `<input data-k="on" value="${mmss(b.on)}" inputmode="numeric" class="t">`);
      case 'off': return field('Off', `<input data-k="off" value="${mmss(b.off)}" inputmode="numeric" class="t">`);
      case 'reps': return field('Repeats', `<input data-k="reps" type="number" min="1" max="50" value="${b.reps}" class="n">`);
      case 'cad': return field('Cadence', `<input data-k="cad" type="number" min="0" max="150" placeholder="any" value="${b.cad || ''}" class="n">`);
      case 'avg': return `<label class="field check"><span>Power is</span><div><input data-k="avg" type="checkbox"${b.avg ? ' checked' : ''}><i>an average to hold</i></div></label>`;
      case 'hr': {
        const m = hrMode(b), maxHr = state.ctx?.maxHr || 185;
        const opt = (v, t) => `<option value="${v}"${String(m) === String(v) ? ' selected' : ''}>${t}</option>`;
        const sel = `<select data-k="hrMode">${opt('off', 'Off')}${HR_ZONES.map((h, i) => opt(i, `Zone ${i + 1} · ${h.name}`)).join('')}${
          opt('pct', '% of max HR')}${opt('bpm', 'bpm')}</select>`;
        const bpm = m === 'off' || m === 'bpm' ? '' : `<span class="bpm" title="For a max HR of ${maxHr} bpm">${hrOfPct(b.hrLo, maxHr)}–${hrOfPct(b.hrHi, maxHr)} bpm</span>`;
        const range = (k, v, max) => `<input data-k="${k}" type="number" min="0" max="${max}" value="${v}" class="n">`;
        const inputs = m === 'pct' ? `${range('hrLoPct', Math.round(b.hrLo * 100), 100)}<i>–</i>${range('hrHiPct', Math.round(b.hrHi * 100), 100)}<i>%</i>`
          : m === 'bpm' ? `${range('hrLo', b.hrLo, 230)}<i>–</i>${range('hrHi', b.hrHi, 230)}<i>bpm</i>` : '';
        return field('Heart rate', `${sel}${inputs}${bpm}`);
      }
      case 'cadR': return field('Cadence cue', `<input data-k="cadLo" type="number" min="0" max="150" placeholder="off" value="${b.cadLo || ''}" class="n"><i>–</i>
        <input data-k="cadHi" type="number" min="0" max="150" placeholder="off" value="${b.cadHi || ''}" class="n"><i>rpm</i>`);
      case 'bounds': return field('Steer between', `<input data-k="min" type="number" min="30" max="300" placeholder="${pct(adaptMin(b))}" value="${b.min ? pct(b.min) : ''}" class="n"><i>–</i>
        <input data-k="max" type="number" min="30" max="300" placeholder="${pct(adaptMax(b))}" value="${b.max ? pct(b.max) : ''}" class="n"><i>%</i>`);
      default: {
        const label = { p: 'Power', lo: b.type === 'cooldown' ? 'End' : 'From', hi: b.type === 'cooldown' ? 'Start' : 'To', onP: 'On power', offP: 'Off power' }[key];
        return field(label, `<input data-k="${key}" type="number" min="0" max="300" step="1" value="${pct(b[key])}" class="n"><i>%</i>${watts(b[key])}`);
      }
    }
  };
  const z = b.type === 'free' ? -1 : zoneOf(b.type === 'intervals' ? b.onP : b.type === 'steady' || b.type === 'adaptive' ? b.p : Math.max(b.lo, b.hi));
  return `<div class="block" data-i="${i}" style="--zc:${z < 0 ? 'var(--text-3)' : zoneColor(z)}">
    <div class="block-head"><span class="chip">${esc(T.label)}</span><span class="block-dur">${fmt.dur(blockDur(b))}${z >= 0 ? ` · ${ZONES[z].name}` : ''}</span>
      <span class="block-tools">
        <button class="icon-btn" data-act="up" title="Move up" aria-label="Move up">${icon('up')}</button>
        <button class="icon-btn" data-act="down" title="Move down" aria-label="Move down">${icon('down')}</button>
        <button class="icon-btn" data-act="dup" title="Duplicate" aria-label="Duplicate">${icon('copy')}</button>
        <button class="icon-btn danger" data-act="del" title="Remove" aria-label="Remove">${icon('trash')}</button>
      </span></div>
    <div class="block-fields">${T.fields.map(f).join('')}</div></div>`;
}
const field = (label, input) => `<label class="field"><span>${label}</span><div>${input}</div></label>`;

function onInput(e) {
  const t = e.target;
  if (t.id === 'wo-name') { state.w.name = t.value; state.dirty = true; return renderStats(); }
  if (t.id === 'wo-desc') { state.w.description = t.value; state.dirty = true; return; }
  if (t.id === 'wo-ftp') { state.ftp = Math.max(50, Number(t.value) || 200); return refreshRows(); }
  const row = t.closest('.block');
  if (!row || !t.dataset.k) return;
  const b = state.w.blocks[row.dataset.i], k = t.dataset.k;
  if (['dur', 'on', 'off'].includes(k)) {
    const s = parseMmss(t.value);
    t.classList.toggle('bad', s == null || s < 1);
    if (s == null || s < 1) return;
    b[k] = Math.min(s, 4 * 3600);
  } else if (k === 'reps') b.reps = Math.min(50, Math.max(1, Math.round(Number(t.value) || 1)));
  else if (k === 'cad') b.cad = Number(t.value) || undefined;
  else if (k === 'avg') b.avg = t.checked;
  else if (k === 'hrMode') return setHrMode(b, t.value);
  else if (k === 'hrLoPct' || k === 'hrHiPct') b[k.slice(0, 4)] = Math.min(1, Math.max(0.3, (Number(t.value) || 0) / 100));
  else if (['hrLo', 'hrHi', 'cadLo', 'cadHi'].includes(k)) b[k] = Math.max(0, Math.round(Number(t.value) || 0));
  else if (k === 'min' || k === 'max') b[k] = t.value === '' ? undefined : Math.min(3, Math.max(0.3, Number(t.value) / 100));
  else b[k] = Math.min(3, Math.max(0, (Number(t.value) || 0) / 100));
  state.dirty = true;
  renderStats();
  const hb = row.querySelector('.bpm');
  if (hb && b.hrHi <= 1) { const mh = state.ctx?.maxHr || 185; hb.textContent = `${hrOfPct(b.hrLo, mh)}–${hrOfPct(b.hrHi, mh)} bpm`; }
  const w = row.querySelector(`[data-k="${k}"] ~ .watts`);
  if (w) w.textContent = `${Math.round(b[k] * state.ftp)} W`;
  row.querySelector('.block-dur').textContent = fmt.dur(blockDur(b));
}

// Switching modes converts the range with the rider's max HR, so it stays about the same
function setHrMode(b, mode) {
  const maxHr = state.ctx?.maxHr || 185, was = hrMode(b);
  if (mode === 'off') { b.hrLo = 0; b.hrHi = 0; }
  else if (mode === 'bpm') {
    if (was !== 'bpm') {
      const f = was === 'off' ? HR_ZONES[1] : { lo: b.hrLo, hi: b.hrHi };
      b.hrLo = hrOfPct(f.lo, maxHr); b.hrHi = hrOfPct(f.hi, maxHr);
    }
  } else if (mode === 'pct') {
    if (was === 'bpm') { b.hrLo = Math.round((b.hrLo / maxHr) * 100) / 100; b.hrHi = Math.min(1, Math.round((b.hrHi / maxHr) * 100) / 100); }
    else if (was === 'off') { b.hrLo = HR_ZONES[1].lo; b.hrHi = HR_ZONES[1].hi; }
    if (hrMode(b) !== 'pct') {  // still a zone: widen it a bit so it shows as a custom range
      if (b.hrHi < 1) b.hrHi = Math.round((b.hrHi + 0.05) * 100) / 100; else b.hrLo = Math.round((b.hrLo - 0.05) * 100) / 100;
    }
  } else { const z = HR_ZONES[Number(mode)]; b.hrLo = z.lo; b.hrHi = z.hi; }
  state.dirty = true;
  refreshRows();
}

function refreshRows() { renderStats(); $('#wo-blocks').innerHTML = state.w.blocks.map(blockRow).join(''); }

async function onClick(e) {
  const b = e.target.closest('button');
  if (!b) return;
  const blocks = state.w?.blocks;
  if (b.dataset.open) return openFile(b.dataset.open);
  if (b.dataset.add) {
    const nb = { type: b.dataset.add, ...NEW_BLOCK[b.dataset.add] };
    blocks.push(nb); state.dirty = true; return refreshRows();
  }
  if (b.dataset.act) {
    const i = Number(b.closest('.block').dataset.i);
    if (b.dataset.act === 'del') blocks.splice(i, 1);
    if (b.dataset.act === 'dup') blocks.splice(i + 1, 0, structuredClone(blocks[i]));
    if (b.dataset.act === 'up' && i > 0) [blocks[i - 1], blocks[i]] = [blocks[i], blocks[i - 1]];
    if (b.dataset.act === 'down' && i < blocks.length - 1) [blocks[i + 1], blocks[i]] = [blocks[i], blocks[i + 1]];
    state.dirty = true;
    return refreshRows();
  }
  switch (b.id) {
    case 'wo-new': if (confirmDiscard()) { newWorkout({ name: 'My workout', description: '', blocks: [{ type: 'warmup', ...NEW_BLOCK.warmup }, { type: 'cooldown', ...NEW_BLOCK.cooldown }] }, null); render(); } break;
    case 'wo-gen-open': openGenerator(); break;
    case 'wo-gen-close': $('#wo-gen').close(); break;
    case 'wo-gen-apply': applyGenerator(); break;
    case 'wo-save': await save(); break;
    case 'wo-download': download(); break;
    case 'wo-cal-open': openCalendar(); break;
    case 'wo-cal-close': $('#wo-cal').close(); break;
    case 'wo-cal-add': addToCalendar(); break;
    case 'wo-delete': await remove(); break;
    case 'wo-import-btn': $('#wo-import').click(); break;
    default: break;
  }
}

const confirmDiscard = () => !state.dirty || confirm('Discard the changes to this workout?');

async function openFile(name) {
  if (!confirmDiscard()) return;
  try {
    const xml = await api.workout(name);
    if (!xml) throw new Error('not found');
    newWorkout(fromZwo(xml, name.replace(/\.zwo$/i, '')), name);
    render();
  } catch (err) { toast(`Could not open ${name}: ${err.message}`, 'bad'); }
}

async function onImport(e) {
  const f = e.target.files[0];
  e.target.value = '';
  if (!f || !confirmDiscard()) return;
  try {
    newWorkout(fromZwo(await f.text(), f.name.replace(/\.zwo$/i, '')), null);
    state.dirty = true;
    render();
    toast(`Imported ${f.name}: save it to put it on the device`);
  } catch (err) { toast(err.message, 'bad'); }
}

async function save() {
  const w = state.w;
  if (!w.name.trim()) return toast('Give the workout a name first', 'bad');
  if (!w.blocks.length) return toast('The workout has no blocks', 'bad');
  const name = fileName(w.name);
  try {
    if (name !== state.file && state.list.some((f) => f.name === name) && !confirm(`Replace "${name}" on the device?`)) return;
    await api.saveWorkout(name, toZwo(w));
    if (state.file && state.file !== name && confirm(`Saved as "${name}". Delete the old "${state.file}"?`)) await api.deleteWorkout(state.file);
    state.file = name;
    state.dirty = false;
    await refreshList();
    render();
    toast(`Saved to the device: ${name}`);
  } catch (err) { toast(`Save failed: ${err.message}`, 'bad'); }
}

function download() {
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([toZwo(state.w)], { type: 'application/xml' }));
  a.download = fileName(state.w.name);
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}

async function remove() {
  if (!state.file || !confirm(`Delete "${state.file}" from the device?`)) return;
  try {
    await api.deleteWorkout(state.file);
    toast(`Deleted ${state.file}`);
    state.file = null;
    state.dirty = true;
    await refreshList();
    render();
  } catch (err) { toast(`Delete failed: ${err.message}`, 'bad'); }
}

// ---- Add to calendar ------------------------------------------------------------------------
// The device builds the event (GET /api/workout.ics) and serves it as text/calendar, so
// phones open the calendar's add sheet and computers download an .ics.

const TIME_KEY = 'justride.trainingTime';

function openCalendar() {
  if (!state.file || state.dirty) return toast('Save the workout to the device first', 'bad');
  let time = '18:00';
  try { time = localStorage.getItem(TIME_KEY) || time; } catch { /* private mode */ }
  const d = new Date();
  if (d.getHours() >= 20) d.setDate(d.getDate() + 1);  // late: suggest tomorrow
  const L = load(state.w, state.ftp);
  $('#cal-title').textContent = state.w.name;
  $('#cal-info').textContent = `${fmt.dur(L.secs)} · TSS ${fmt.num(L.tss)} · IF ${fmt.num(L.if, 2)} · ` +
    `on the device: Workouts → ${state.file.replace(/\.zwo$/i, '').replace(/_/g, ' ')}`;
  $('#cal-date').value = `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
  $('#cal-time').value = time;
  $('#wo-cal').showModal();
}

function addToCalendar() {
  const day = $('#cal-date').value, time = $('#cal-time').value;
  if (!day || !time) return toast('Pick a day and a time', 'bad');
  try { localStorage.setItem(TIME_KEY, time); } catch { /* private mode: just don't remember */ }
  const start = Math.round(new Date(`${day}T${time}`).getTime() / 1000);  // the browser's local time
  $('#wo-cal').close();
  // encodeURIComponent, not URLSearchParams: the device decodes %20, not "+"
  location.href = `/api/workout.ics?file=${encodeURIComponent(state.file)}&start=${start}` +
    (state.ctx?.userId ? `&user=${encodeURIComponent(state.ctx.userId)}` : '');
}

// ---- Generator dialog ---------------------------------------------------------------------

const gen = { type: 'sweetspot', minutes: 60, difficulty: 3, adapt: true, variant: 0 };

function openGenerator() {
  $('#gen-types').innerHTML = Object.entries(GEN_TYPES).map(([k, t]) => `<button class="gen-type${k === gen.type ? ' active' : ''}"
    data-type="${k}" style="--zc:${zoneColor(t.zone)}"><b>${esc(t.label)}</b><span>${esc(t.about)}</span></button>`).join('');
  $('#gen-min').value = gen.minutes;
  $('#gen-diff').value = gen.difficulty;
  $('#gen-adapt').checked = gen.adapt;
  const ctx = state.ctx;
  $('#gen-adapt-note').textContent = ctx.ftp ? `Uses your FTP (${ctx.ftp} W), form and power bests from your rides.`
    : 'Ride a few times first: then targets follow your form and power bests.';
  genFormats();
  previewGen();
  const dlg = $('#wo-gen');
  dlg.onclick = (e) => {
    const t = e.target.closest('[data-type]');
    if (t) { gen.type = t.dataset.type; gen.variant = 0; $$('.gen-type', dlg).forEach((x) => x.classList.toggle('active', x === t)); genFormats(); previewGen(); }
  };
  dlg.oninput = () => {
    gen.minutes = Number($('#gen-min').value); gen.difficulty = Number($('#gen-diff').value); gen.adapt = $('#gen-adapt').checked;
    gen.variant = Number($('#gen-format').value) || 0; previewGen();
  };
  dlg.showModal();
}

function genFormats() {
  const f = formats(gen.type);
  $('#gen-format-f').hidden = f.length < 2;
  $('#gen-format').innerHTML = f.map((l, i) => `<option value="${i}"${i === gen.variant ? ' selected' : ''}>${esc(l)}</option>`).join('');
}

function previewGen() {
  $('#gen-min-v').textContent = `${gen.minutes} min`;
  $('#gen-diff-v').textContent = ['Easy', 'Moderate', 'Standard', 'Hard', 'Very hard'][gen.difficulty - 1];
  $('#gen-min').disabled = gen.type === 'ramptest';
  const w = generate(gen.type, gen.minutes, gen.difficulty, state.ctx, gen.adapt, gen.variant);
  const L = load(w, state.ftp);
  drawProfile($('#gen-prof'), w, { height: 120 });
  $('#gen-sum').innerHTML = `<b>${esc(w.name)}</b>
    <span>${fmt.dur(L.secs)} · TSS ${fmt.num(L.tss)} · IF ${fmt.num(L.if, 2)}</span><p>${esc(w.description)}</p>`;
}

function applyGenerator() {
  if (!confirmDiscard()) return;
  newWorkout(generate(gen.type, gen.minutes, gen.difficulty, state.ctx, gen.adapt, gen.variant), null);
  state.dirty = true;
  $('#wo-gen').close();
  render();
}

