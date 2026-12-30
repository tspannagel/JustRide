// The map: plan a way from a start to a destination, and show a saved route's track.
// The only part of the app that needs internet, and only once a map is opened: Leaflet
// comes from the SD card, map tiles and place search from OpenStreetMap, the way by bike
// from FOSSGIS (OpenStreetMap Germany). The browser asks them, never the head unit. All are
// free public services: one search per Find, one routing request at a time, parts reused.
import { $, esc, fmt } from './core.js';

const LEAFLET = './vendor/leaflet-1.9.4/';
const TILES = 'https://tile.openstreetmap.org/{z}/{x}/{y}.png';
const PLACES = 'https://nominatim.openstreetmap.org/';
// Valhalla: the way with elevation, up to 150 km per request. OSRM: any distance in a second,
// no elevation; only used to find the points where a longer way is cut into parts.
const VALHALLA = 'https://valhalla1.openstreetmap.de/route';
const OSRM = 'https://routing.openstreetmap.de/routed-bike/route/v1/driving/';
const ATTRIBUTION = '&copy; <a href="https://www.openstreetmap.org/copyright" target="_blank" rel="noopener">OpenStreetMap</a> contributors, routes: <a href="https://www.fossgis.de" target="_blank" rel="noopener">FOSSGIS</a> (Valhalla, OSRM)';

let L = null;

async function newMap(el) {
  if (!L) {
    const lib = await import(`${LEAFLET}leaflet.js`);
    await new Promise((ok, bad) => {  // before the first map: Leaflet measures itself
      const css = Object.assign(document.createElement('link'), { rel: 'stylesheet', href: `${LEAFLET}leaflet.css`, onload: ok,
        onerror: () => bad(new Error('leaflet.css is missing on the device')) });
      document.head.prepend(css);  // style.css wins
    });
    L = lib;
  }
  const map = L.map(el, { worldCopyJump: true });
  L.tileLayer(TILES, { maxZoom: 19, attribution: ATTRIBUTION }).addTo(map);
  return map;
}

const pin = (cls, text = '') => L.divIcon({ className: '', html: `<span class="pin ${cls}">${text}</span>`, iconSize: [26, 26] });

// ---- A saved track ------------------------------------------------------------------------

// geo: [lat, lon] at even distances; frac: the part ridden (0..1)
export async function trackMap(el, geo, frac) {
  const map = await newMap(el);
  const at = Math.min(1, frac) * (geo.length - 1), i = Math.floor(at), a = geo[i], b = geo[Math.min(i + 1, geo.length - 1)];
  const here = [a[0] + (b[0] - a[0]) * (at - i), a[1] + (b[1] - a[1]) * (at - i)];
  L.polyline(geo, { className: 'track' }).addTo(map);
  if (frac > 0) L.polyline([...geo.slice(0, i + 1), here], { className: 'track done' }).addTo(map);
  L.marker(geo[0], { icon: pin('', 'A'), interactive: false }).addTo(map);
  L.marker(geo.at(-1), { icon: pin('', 'B'), interactive: false }).addTo(map);
  if (frac > 0 && frac < 1) L.marker(here, { icon: pin('here'), interactive: false, zIndexOffset: 1000 }).addTo(map);
  map.fitBounds(L.latLngBounds(geo), { padding: [24, 24] });
}

// ---- Planner ------------------------------------------------------------------------------

let map = null, line = null, onRoute = null;
let from = null, to = null, via = [];  // { lat, lon, name, marker }
let run = 0, timer = 0, ctl = null;
let fit = true;                        // zoom to the next way found (not after moving a stop)
const parts = new Map();               // "profile a b" -> [{lat, lon, ele}]
const PART_M = 80000;                  // a longer leg is planned in parts of this length
const ELE_M = 30;                      // elevation this often
const TRIES = 4;
const PROFILES = { quiet: { bicycle_type: 'Hybrid', use_roads: 0.2 }, road: { bicycle_type: 'Road', use_roads: 0.6 } };

const status = (msg, tone = 'muted') => { const el = $('#tp-status'); el.textContent = msg; el.className = `small ${tone}`; };
const stops = () => [from, ...via, to].filter(Boolean);

// cb(name, points): the planned way, or (null, null) while there is none
export async function openPlanner(cb) {
  onRoute = cb;
  $('#rt-plan').hidden = false;
  if (map) { map.invalidateSize(); return; }
  $('#tp-map').textContent = '';
  map = await newMap($('#tp-map'));
  map.setView([48, 10], 5);
  map.on('click', (e) => {
    const p = e.latlng.wrap();
    if (!from) place('from', p.lat, p.lng);
    else if (!to) place('to', p.lat, p.lng);
    else addVia(p.lat, p.lng);
  });
  for (const which of ['from', 'to']) $(`#tp-${which}-form`).onsubmit = (e) => { e.preventDefault(); search(which); };
  $('#tp-profile').onchange = $('#tp-retry').onclick = reroute;
  status('Where do you start?');
}

export function closePlanner() {
  $('#rt-plan').hidden = true;
  if (!map) return;
  run++;
  ctl?.abort();
  clearTimeout(timer);
  map.remove();
  map = line = from = to = null;
  via = [];
  $('#tp-from').value = $('#tp-to').value = '';
  $('#tp-found').innerHTML = '';
  $('#tp-retry').hidden = true;
}

function marker(p, icon) {
  p.marker = L.marker([p.lat, p.lon], { icon, draggable: true }).addTo(map);
  p.marker.on('dragend', () => {
    const q = p.marker.getLatLng().wrap();
    Object.assign(p, { lat: q.lat, lon: q.lng });
    if (p === from || p === to) setName(p, coords(p));
    reroute();
  });
}

const coords = (p) => `${p.lat.toFixed(3)}, ${p.lon.toFixed(3)}`;
function setName(p, name) { p.name = name; $(p === from ? '#tp-from' : '#tp-to').value = name; }

function place(which, lat, lon, name) {
  const p = { lat, lon };
  (which === 'from' ? from : to)?.marker.remove();
  if (which === 'from') from = p; else to = p;
  marker(p, pin('', which === 'from' ? 'A' : 'B'));
  setName(p, name || coords(p));
  fit = true;
  if (!from) status('Where do you start?');
  else if (!to) status('Where do you want to go?');
  reroute();
}

// Into the leg where it adds the least distance
function addVia(lat, lon) {
  const p = { lat, lon }, s = stops();
  const extra = (i) => map.distance(xy(s[i]), xy(p)) + map.distance(xy(p), xy(s[i + 1])) - map.distance(xy(s[i]), xy(s[i + 1]));
  let best = 0;
  for (let i = 1; i < s.length - 1; i++) if (extra(i) < extra(best)) best = i;
  via.splice(best, 0, p);
  marker(p, pin('via'));
  p.marker.on('click', () => { p.marker.remove(); via = via.filter((v) => v !== p); reroute(); });
  reroute();
}
const xy = (p) => [p.lat, p.lon];

async function search(which) {
  const q = $(`#tp-${which}`).value.trim(), el = $('#tp-found');
  if (!q) return;
  status('Searching…');
  let hits;
  try {
    const r = await fetch(`${PLACES}search?format=jsonv2&limit=5&q=${encodeURIComponent(q)}`);
    if (!r.ok) throw new Error(r.status);
    hits = await r.json();
  } catch {
    status('The place search doesn\'t answer. Is this phone or computer on the internet? You can still tap the map.', 'bad');
    return;
  }
  if (!map) return;
  if (!hits.length) { el.innerHTML = ''; status(`Nothing found for "${q}"`, 'bad'); return; }
  const take = (h) => {
    el.innerHTML = '';
    place(which, Number(h.lat), Number(h.lon), h.name || h.display_name.split(',')[0]);
    if (!(from && to)) map.setView([Number(h.lat), Number(h.lon)], 10);
  };
  if (hits.length === 1) { take(hits[0]); return; }
  status(which === 'from' ? 'Which start?' : 'Which destination?');
  el.innerHTML = hits.map((h, i) => `<button class="btn ghost" data-i="${i}">${esc(h.display_name)}</button>`).join('');
  el.onclick = (e) => { const b = e.target.closest('[data-i]'); if (b) take(hits[b.dataset.i]); };
}

// ---- Routing --------------------------------------------------------------------------------

function reroute() {
  run++;
  ctl?.abort();
  $('#tp-retry').hidden = true;
  line?.remove();
  line = null;
  onRoute(null, null);
  clearTimeout(timer);
  if (!from || !to) return;
  status('Looking for the way…');
  timer = setTimeout(route, 500);  // several quick changes: one request
}

async function route() {
  const id = run, s = stops(), profile = $('#tp-profile').value, points = [];
  ctl = new AbortController();
  try {
    for (let i = 0; i + 1 < s.length; i++) {
      const leg = await fetchLeg(s[i], s[i + 1], profile, ctl.signal, s.length > 2 ? ` to stop ${i + 1} of ${s.length - 1}` : '');
      if (id !== run) return;
      points.push(...(i ? leg.slice(1) : leg));
    }
    onRoute(`${from.name} - ${to.name}`, points);
  } catch (err) {
    if (id === run) { status(err.message, 'bad'); $('#tp-retry').hidden = false; }
    return;
  }
  line = L.polyline(points.map(xy), { className: 'track', interactive: false }).addTo(map);
  if (fit) map.fitBounds(line.getBounds(), { padding: [24, 24] });
  fit = false;
  let m = 0;
  for (let i = 1; i < points.length; i++) m += map.distance(xy(points[i - 1]), xy(points[i]));
  status(`${fmt.num(m / 1000, 1)} km by bike. Check the name below and save it to the device.`, '');
}

const ll = (p) => `${p.lon.toFixed(6)},${p.lat.toFixed(6)}`;
const pause = (ms, signal) => new Promise((ok) => setTimeout(ok, ms)).then(() => signal.throwIfAborted());
const NO_WAY = 'No way by bike between these points. Move them closer to a road, or add a place on the way.';

// The way from a to b; parts already found are kept, so trying again goes on there
async function fetchLeg(a, b, profile, signal, label) {
  status(`Looking for the way${label}…`);
  const s = await cuts(a, b, signal), out = [];
  for (let i = 0; i + 1 < s.length; i++) {
    if (s.length > 2) status(`Looking for the way${label}, part ${i + 1} of ${s.length - 1}…`);
    const part = await fetchPart(s[i], s[i + 1], profile, signal);
    out.push(...(i ? part.slice(1) : part));
  }
  return out;
}

// a, points on the way every PART_M or so, b
async function cuts(a, b, signal) {
  if (map.distance(xy(a), xy(b)) < 1.2 * PART_M) return [a, b];
  const d = await ask(`${OSRM}${ll(a)};${ll(b)}?overview=simplified&geometries=geojson`, signal);
  if (d.code !== 'Ok') throw new Error(NO_WAY);
  const way = d.routes[0].geometry.coordinates.map(([lon, lat]) => ({ lat, lon })), at = [0];
  for (let i = 1; i < way.length; i++) at.push(at[i - 1] + map.distance(xy(way[i - 1]), xy(way[i])));
  const n = Math.max(2, Math.round(at.at(-1) / PART_M)), out = [a];
  for (let k = 1; k < n; k++) out.push(way[at.findIndex((m) => m >= k * at.at(-1) / n)]);
  return [...out, b];
}

async function fetchPart(a, b, profile, signal) {
  const key = `${profile} ${ll(a)} ${ll(b)}`;
  if (parts.has(key)) return parts.get(key);
  const q = { locations: [a, b].map(({ lat, lon }) => ({ lat, lon })), costing: 'bicycle', costing_options: { bicycle: PROFILES[profile] },
    elevation_interval: ELE_M, directions_type: 'none', units: 'km' };
  const d = await ask(`${VALHALLA}?json=${encodeURIComponent(JSON.stringify(q))}`, signal);
  if (!d.trip) throw new Error([171, 442].includes(d.error_code) ? NO_WAY : `No route found: ${String(d.error || 'unknown answer').slice(0, 120)}`);
  const part = d.trip.legs.flatMap(legPoints);
  parts.set(key, part);
  await pause(1000, signal);  // fair use: about one request a second
  return part;
}

// One point per elevation value, evenly spaced along the shape
function legPoints(leg) {
  const way = polyline6(leg.shape), ele = leg.elevation || [], at = [0];
  for (let i = 1; i < way.length; i++) at.push(at[i - 1] + map.distance(xy(way[i - 1]), xy(way[i])));
  if (ele.length < 2) return way;  // profileFromPoints() says that the elevation is missing
  return ele.map((e, k) => {
    const x = k * at.at(-1) / (ele.length - 1);
    let lo = 0, hi = way.length - 1;
    while (hi - lo > 1) { const m = (lo + hi) >> 1; if (at[m] <= x) lo = m; else hi = m; }
    const f = at[hi] > at[lo] ? (x - at[lo]) / (at[hi] - at[lo]) : 0, a = way[lo], b = way[hi];
    return { lat: a.lat + (b.lat - a.lat) * f, lon: a.lon + (b.lon - a.lon) * f, ele: Number.isFinite(e) && e > -500 && e < 9000 ? e : null };
  });
}

// Google's polyline format with 6 decimals
function polyline6(str) {
  const out = [], v = [0, 0];
  for (let i = 0, k = 0; i < str.length; k ^= 1) {
    let n = 0, shift = 0, c;
    do { c = str.charCodeAt(i++) - 63; n |= (c & 31) << shift; shift += 5; } while (c >= 32);
    v[k] += n & 1 ? ~(n >> 1) : n >> 1;
    if (k) out.push({ lat: v[0] / 1e6, lon: v[1] / 1e6 });
  }
  return out;
}

// JSON, also of an error answer; again after a pause if the server is busy
async function ask(url, signal) {
  for (let t = 1; ; t++) {
    let r = null;
    try {
      r = await fetch(url, { signal });
      if (r.status !== 429 && r.status < 500) return await r.json();
    } catch { signal.throwIfAborted(); }
    if (t >= TRIES) {
      throw new Error(r ? 'The route planner is busy. Try again in a minute; what it found so far is kept.'
        : 'The route planner doesn\'t answer. Is this phone or computer on the internet?');
    }
    await pause(1500 * t, signal);
  }
}
