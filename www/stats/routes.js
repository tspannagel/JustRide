// Routes: a GPX file or a way planned on the map (tours.js) becomes a .route file on the
// device (elevation every 10 m, coarser over 200 km, smoothed), which it rides in SIM mode:
// the trainer follows the gradient by distance. The device smooths and clamps again; this
// only makes the file small and clean.
// A tour (a tour= line with its start time) is ridden in stages of any length: device and
// app both add up the rider's rides with its name since then (summary.csv), nothing else
// is stored. Same rule as tour_ride_m() in the firmware (ghost.c).
import { $, $$, api, esc, fmt, icon, toast, tile, empty, dated } from './core.js';
import { openPlanner, closePlanner, trackMap } from './tours.js';

// Device limits (route.h): 20000 points, 5..100 m apart
const MAX_POINTS = 20000;
const STEPS = [10, 20, 50, 100];
const SMOOTH_M = 40;           // moving average over ±40 m, twice
const SMOOTH_MAP_M = 150;      // ways from the map: a height model puts a road on a hillside metres up or down
const GEO_POINTS = 800;        // the track for the map, evenly spaced (~20 bytes each)
const GRADE_WINDOW_M = 100;    // as on the device

// ---- GPX -> profile ---------------------------------------------------------------------

// [{lat, lon, ele|null}] from a GPX text (track points, else route points)
export function gpxPoints(text) {
  const doc = new DOMParser().parseFromString(text, 'application/xml');
  if (doc.querySelector('parsererror')) throw new Error('not a valid GPX file');
  let pts = [...doc.getElementsByTagNameNS('*', 'trkpt')];
  if (!pts.length) pts = [...doc.getElementsByTagNameNS('*', 'rtept')];
  const name = doc.getElementsByTagNameNS('*', 'name')[0]?.textContent?.trim() || '';
  return {
    name,
    points: pts.map((p) => {
      const e = p.getElementsByTagNameNS('*', 'ele')[0];
      const ele = e ? Number(e.textContent) : NaN;
      return { lat: Number(p.getAttribute('lat')), lon: Number(p.getAttribute('lon')), ele: Number.isFinite(ele) ? ele : null };
    }).filter((p) => Number.isFinite(p.lat) && Number.isFinite(p.lon)),
  };
}

export const haversine = (a, b) => {
  const r = 6371008.8, rad = Math.PI / 180;
  const dLat = (b.lat - a.lat) * rad, dLon = (b.lon - a.lon) * rad;
  const h = Math.sin(dLat / 2) ** 2 + Math.cos(a.lat * rad) * Math.cos(b.lat * rad) * Math.sin(dLon / 2) ** 2;
  return 2 * r * Math.asin(Math.min(1, Math.sqrt(h)));
};

const movingAvg = (v, r) => v.map((_, i) => {
  let s = 0, n = 0;
  for (let k = Math.max(0, i - r); k <= Math.min(v.length - 1, i + r); k++) { s += v[k]; n++; }
  return s / n;
});

// {ele, step, geo} from points with elevation: elevations (m) every step metres, the track
// at GEO_POINTS even distances. Throws with a reason the rider can act on
export function profileFromPoints(points, smooth = SMOOTH_M) {
  if (points.length < 2) throw new Error('it has no track');
  const withEle = points.filter((p) => p.ele != null).length;
  if (withEle < points.length * 0.9) throw new Error('it has no elevation data. Export the GPX from a route planner (Komoot, RideWithGPS, Strava) with elevation');
  // Cumulative distance; points without elevation take it from their neighbours
  const d = [0], e = [];
  for (let i = 1; i < points.length; i++) d.push(d[i - 1] + haversine(points[i - 1], points[i]));
  for (let i = 0; i < points.length; i++) {
    if (points[i].ele != null) { e.push(points[i].ele); continue; }
    let a = i - 1, b = i + 1;
    while (b < points.length && points[b].ele == null) b++;
    const ea = a >= 0 ? e[a] : null, eb = b < points.length ? points[b].ele : null;
    e.push(ea == null ? eb : eb == null ? ea : ea + (eb - ea) * (d[i] - d[a]) / ((d[b] - d[a]) || 1));
  }
  const total = d[d.length - 1];
  if (total < 200) throw new Error('the route is shorter than 200 m');
  const step = STEPS.find((m) => total / m < MAX_POINTS - 1);
  if (!step) throw new Error(`the route is ${fmt.num(total / 1000)} km; the device takes up to ${fmt.num(MAX_POINTS * STEPS.at(-1) / 1000)} km`);
  const n = Math.floor(total / step) + 1;
  const out = [];
  for (let k = 0, j = 0; k < n; k++) {
    const x = k * step;
    while (j < d.length - 2 && d[j + 1] < x) j++;
    const span = d[j + 1] - d[j];
    out.push(span > 0 ? e[j] + (e[j + 1] - e[j]) * Math.min(1, (x - d[j]) / span) : e[j]);
  }
  const geo = [], m = Math.min(GEO_POINTS, points.length);
  for (let k = 0, j = 0; k < m; k++) {
    const x = k * total / (m - 1);
    while (j < d.length - 2 && d[j + 1] < x) j++;
    const a = points[j], b = points[j + 1], span = d[j + 1] - d[j], f = span > 0 ? Math.min(1, (x - d[j]) / span) : 0;
    geo.push([a.lat + (b.lat - a.lat) * f, a.lon + (b.lon - a.lon) * f]);
  }
  const s = Math.max(1, Math.round(smooth / step));
  return { ele: movingAvg(movingAvg(out, s), s), step, geo };
}

// Length, ascent, highest and lowest point, steepest 100 m (%), as the device computes them
export function profileInfo({ ele, step }) {
  const w = GRADE_WINDOW_M / step;
  let climb = 0, maxGrade = 0;
  for (let i = 1; i < ele.length; i++) climb += Math.max(0, ele[i] - ele[i - 1]);
  for (let i = 0; i + w < ele.length; i++) maxGrade = Math.max(maxGrade, (ele[i + w] - ele[i]) / GRADE_WINDOW_M * 100);
  return { length: (ele.length - 1) * step, climb, max: Math.max(...ele), maxGrade };
}

// r: {name, ele, step, geo, tour: Date|null}
export const routeText = (r) => ['JustRide route 1', `name=${r.name.replace(/[\x00-\x1f]/g, ' ').slice(0, 47)}`, `step_m=${r.step}`,
  ...(r.tour ? [`tour=${utc(r.tour)}`] : []), ...r.geo.map(([a, b]) => `geo=${a.toFixed(5)},${b.toFixed(5)}`),
  ...r.ele.map((m) => Math.round(m * 100))].join('\n') + '\n';

const utc = (d) => `${d.toISOString().slice(0, 19)}Z`;

// The device parses this back (route_parse_line): elevations in m
export function parseRouteText(text) {
  const lines = (text || '').split(/\r?\n/);
  if (lines[0] !== 'JustRide route 1') return null;
  const r = { name: '', ele: [], step: 0, geo: [], tour: null };
  for (const l of lines.slice(1)) {
    if (l.startsWith('name=')) r.name = l.slice(5);
    else if (l.startsWith('step_m=')) r.step = Number(l.slice(7));
    else if (/^tour=\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$/.test(l)) r.tour = new Date(l.slice(5));
    else if (l.startsWith('geo=')) r.geo.push(l.slice(4).split(',').map(Number));
    else if (/^-?\d+$/.test(l)) r.ele.push(Number(l) / 100);
  }
  if (r.geo.some((p) => p.length !== 2 || !p.every(Number.isFinite))) r.geo = [];
  if (r.tour && Number.isNaN(r.tour.getTime())) r.tour = null;
  return r.step >= 5 && r.step <= 100 && r.ele.length >= 2 ? r : null;
}

// Metres ridden on a tour so far, and in how many rides
export function tourProgress(r, rides) {
  const mine = rides.filter((x) => x.workout === r.name && (!dated(x) || x.start_utc >= r.tour));
  return { done: mine.reduce((m, x) => m + Math.round((x.distance_km || 0) * 1000), 0), rides: mine.length };
}

// A tour's name comes back in summary.csv and has to match: plain ASCII (47 characters are
// 47 bytes on the device, which has no other letters anyway), no quotes
const LETTERS = { ä: 'ae', ö: 'oe', ü: 'ue', Ä: 'Ae', Ö: 'Oe', Ü: 'Ue', ß: 'ss', ø: 'o', Ø: 'O', æ: 'ae', Æ: 'Ae', œ: 'oe', ł: 'l', Ł: 'L', đ: 'd', ı: 'i' };
export const plainName = (name) => name.normalize('NFC').replace(/[^\x00-\x7f]/g, (c) => LETTERS[c] || c).normalize('NFD')
  .replace(/[\u0300-\u036f]/g, '').replace(/[–—]/g, '-').replace(/"/g, "'").replace(/[^\x20-\x7e]+/g, '-').replace(/\s+/g, ' ').slice(0, 47).trim();

const fileName = (name) => `${name.replace(/[^A-Za-z0-9 ._-]/g, '-').replace(/\.{2,}/g, '.').replace(/\s+/g, ' ').trim().slice(0, 54) || 'Route'}.route`;

// ---- Drawing ----------------------------------------------------------------------------

// Elevation profile as SVG, coloured by gradient (easy -> steep, the zone ramp); the part up
// to done (m) dimmed
export function profileSvg({ ele, step }, h = 120, done = 0) {
  const W = 1000, n = ele.length, lo = Math.min(...ele), hi = Math.max(...ele);
  const range = Math.max(hi - lo, 50);  // flat routes don't fill the box with noise
  const y = (m) => h - 4 - (m - lo) / range * (h - 12);
  const cols = Math.min(200, n - 1), w = GRADE_WINDOW_M / step;
  let bars = '';
  for (let c = 0; c < cols; c++) {
    const i = Math.floor(c * (n - 1) / cols), j = Math.floor((c + 1) * (n - 1) / cols);
    const a = Math.max(0, i - w / 2), b = Math.min(n - 1, a + w);
    const g = (ele[b] - ele[a]) / ((b - a) * step) * 100;
    const z = g < 2 ? 2 : g < 4 ? 3 : g < 6 ? 4 : g < 8 ? 5 : g < 10 ? 6 : 7;
    const x1 = i / (n - 1) * W, x2 = j / (n - 1) * W + 1;  // overlap: no seams between columns
    bars += `<path d="M${x1} ${h}L${x1} ${y(ele[i])}L${x2} ${y(ele[j])}L${x2} ${h}Z" fill="var(--z${z})"${j * step <= done ? ' opacity=".25"' : ''}/>`;
  }
  return `<svg class="route-profile" viewBox="0 0 ${W} ${h}" preserveAspectRatio="none" role="img" aria-label="Elevation profile">${bars}${
    done ? `<rect x="${Math.min(W - 3, done / ((n - 1) * step) * W)}" width="3" height="${h}" fill="var(--text)"/>` : ''}</svg>`;
}

const stats = (i) => [
  tile('Distance', fmt.num(i.length / 1000, 1), 'km', '', 'distance'),
  tile('Climbing', fmt.num(i.climb), 'm', '', 'trending'),
  tile('Highest', fmt.num(i.max), 'm', '', 'up'),
  tile('Steepest', fmt.num(i.maxGrade, 1), '%', '', 'bars'),
].join('');

// ---- View ---------------------------------------------------------------------------------

let pending = null;  // imported or planned, not saved yet: { name, ele, step, geo, tour }
let rides = [];      // the shown rider's

export function initRoutes() {
  $('#rt-import-btn').onclick = () => $('#rt-import').click();
  $('#rt-import').onchange = async (e) => {
    const f = e.target.files[0];
    e.target.value = '';
    if (!f) return;
    try {
      const { name, points } = gpxPoints(await f.text());
      pending = { name: (name || f.name.replace(/\.gpx$/i, '')).slice(0, 47), ...profileFromPoints(points), tour: null };
      renderPending();
    } catch (err) {
      toast(`Can't use this file: ${err.message}`, 'bad');
    }
  };
  $('#rt-plan-btn').onclick = () => {
    let keep = null;  // a name the rider typed and the switch, while the map looks for another way
    openPlanner((name, points) => {
      if (pending?.planned) keep = { typed: pending.name !== pending.planned ? pending.name : null, tour: pending.tour };
      if (points) {
        const planned = plainName(name);
        pending = { ...profileFromPoints(points, SMOOTH_MAP_M), name: keep?.typed || planned, planned, tour: keep ? keep.tour : new Date() };
      } else if (pending?.planned) {
        pending = null;
      }
      renderPending();
    }).catch((err) => toast(`The map didn't open: ${err.message}`, 'bad'));
  };
  $('#tp-close').onclick = () => { closePlanner(); if (pending?.planned) { pending = null; renderPending(); } };
}

function renderPending() {
  const el = $('#rt-new');
  if (!pending) { el.innerHTML = ''; return; }
  el.innerHTML = `<div class="card">
    <input id="rt-name" class="title-input" maxlength="47" aria-label="Route name" value="${esc(pending.name)}">
    ${profileSvg(pending, 160)}
    <div class="tiles compact">${stats(profileInfo(pending))}</div>
    <label class="switch"><input type="checkbox" id="rt-tour"${pending.tour ? ' checked' : ''}><span></span><div><b>Ride it in stages</b>
      <small>Ride as far as you like each time, 30 km today, 50 tomorrow: the device goes on where you stopped, until you arrive.
        Off: every ride starts at the beginning, and you race your best time.</small></div></label>
    <p class="caption">Steepest = the steepest 100 m. Smoothed, so errors in the heights don't turn into sudden walls. On the device the trainer
      follows the gradient by distance (−10 to +20 %); your virtual gears still work.</p>
    <div class="actions"><button class="btn ghost" id="rt-cancel">Cancel</button>
      <button class="btn primary" id="rt-save">${icon('save')}Save to device</button></div></div>`;
  $('#rt-name').oninput = (e) => { pending.name = e.target.value; };
  $('#rt-tour').onchange = (e) => { pending.tour = e.target.checked ? new Date() : null; };
  $('#rt-cancel').onclick = () => { if (pending.planned) closePlanner(); pending = null; renderPending(); };
  $('#rt-save').onclick = async () => {
    const r = { ...pending, name: pending.name.trim() || 'Route', tour: pending.tour && new Date() };
    if (r.tour) r.name = plainName(r.name) || 'Tour';
    const file = fileName(r.name);
    try {
      const list = await api.workouts();
      if (list.some((f) => f.name.toLowerCase() === file.toLowerCase())
        && !confirm(`Replace "${file}" on the device?${r.tour ? ' The tour starts again at 0 km.' : ''}`)) return;
      await api.saveWorkout(file, routeText(r));
      toast(`Saved: on the device under Workouts → ${file.replace(/\.route$/, '')}`);
      if (pending?.planned) closePlanner();
      pending = null;
      showRoutes(rides);
    } catch (err) {
      toast(`Not saved: ${err.message}`, 'bad');
    }
  };
}

function cardBody(r) {
  const info = profileInfo(r);
  const buttons = (more) => `<div class="actions rt-actions">${r.geo.length > 1 ? `<button class="btn ghost" data-map>${icon('map')}Show on the map</button>` : ''}${more}</div>`;
  if (!r.tour) return `${profileSvg(r)}<div class="tiles compact">${stats(info)}</div>${buttons('')}`;
  const p = tourProgress(r, rides), arrived = p.done >= info.length, km = (m) => fmt.num(m / 1000, 1);
  return `${profileSvg(r, 120, Math.min(p.done, info.length))}
    <div class="progress tour" style="--p:${Math.min(100, p.done / info.length * 100)}%"><span></span></div>
    <p class="small">${arrived ? `<b>You have arrived!</b> ${km(info.length)} km in ${p.rides} ${p.rides === 1 ? 'ride' : 'rides'}.`
      : p.done ? `<b>${km(p.done)} km ridden, ${km(info.length - p.done)} km to go</b> · ${p.rides} ${p.rides === 1 ? 'ride' : 'rides'} so far. The next one goes on from here.`
        : 'Not started. On the device: Workouts, then this tour. Stop whenever you like, the next ride goes on from there.'}</p>
    <div class="tiles compact">${stats(info)}</div>
    ${buttons(p.done ? `<button class="btn ghost" data-restart>${icon('cadence')}Start again</button>` : '')}`;
}

export async function showRoutes(riderRides) {
  rides = riderRides;
  renderPending();
  const el = $('#rt-list');
  let files = [];
  try {
    files = (await api.workouts()).filter((f) => /\.route$/i.test(f.name)).sort((a, b) => a.name.localeCompare(b.name));
  } catch (err) {
    el.innerHTML = empty('Can\'t reach the device', esc(err.message), 'alert');
    return;
  }
  if (!files.length) {
    el.innerHTML = empty('No routes yet', 'Choose a start and a destination on the map and ride there in stages, or import a GPX file with elevation (from Komoot, RideWithGPS, Strava routes or a bike computer).', 'map');
    return;
  }
  el.innerHTML = files.map((f) => `<div class="card"><div class="card-head"><h2>${esc(f.name.replace(/\.route$/i, ''))}</h2>
    <button class="btn ghost icon-btn" data-del="${esc(f.name)}" aria-label="Delete">${icon('trash')}</button></div>
    <div class="rt-body muted small">Loading…</div></div>`).join('');
  const cards = $$('.card', el);  // these elements: the list may be drawn again while files load
  el.onclick = async (e) => {
    const b = e.target.closest('[data-del]');
    if (!b || !confirm(`Delete "${b.dataset.del}" from the device?`)) return;
    try { await api.deleteWorkout(b.dataset.del); toast('Deleted'); showRoutes(rides); } catch (err) { toast(err.message, 'bad'); }
  };
  for (const [i, f] of files.entries()) {
    const body = $('.rt-body', cards[i]);
    const r = parseRouteText(await api.workout(f.name).catch(() => null));
    if (!r) { body.textContent = 'Not a route file this app can read.'; continue; }
    body.className = 'rt-body';
    body.innerHTML = cardBody(r);
    const map = $('[data-map]', body), restart = $('[data-restart]', body);
    if (map) {
      map.onclick = () => {
        const box = document.createElement('div');
        box.className = 'map small-map';
        map.parentElement.before(box);
        map.remove();
        trackMap(box, r.geo, r.tour ? tourProgress(r, rides).done / profileInfo(r).length : 0)
          .catch((err) => toast(`The map didn't open: ${err.message}`, 'bad'));
      };
    }
    if (restart) {
      restart.onclick = async () => {
        if (!confirm(`Start "${r.name}" again at 0 km, for all riders? Your rides stay.`)) return;
        try {
          await api.saveWorkout(f.name, routeText({ ...r, tour: new Date() }));
          showRoutes(rides);
        } catch (err) { toast(err.message, 'bad'); }
      };
    }
  }
}
