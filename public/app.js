/* OpenFlights front end: a small single-page app over the C++ JSON API. */
'use strict';

// ------------------------------------------------------------------ utils

const $ = (s, el = document) => el.querySelector(s);
const $$ = (s, el = document) => [...el.querySelectorAll(s)];
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const fmt = (n) => Number(n).toLocaleString('en-US');
const mi = (n) => fmt(Math.round(n));
const enc = encodeURIComponent;

async function api(path) {
  const res = await fetch(path);
  let data;
  try { data = await res.json(); } catch { throw new Error('Unexpected response from the server.'); }
  if (!res.ok) throw new Error(data.error || `Request failed (${res.status})`);
  return data;
}

function debounce(fn, ms) {
  let t;
  return (...args) => { clearTimeout(t); t = setTimeout(() => fn(...args), ms); };
}

let toastTimer;
function toast(msg) {
  const el = $('#toast');
  el.textContent = msg;
  el.classList.add('show');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => el.classList.remove('show'), 2600);
}

const go = (hash) => { location.hash = hash; };
const loadingHTML = '<div class="loading"><div class="spinner"></div></div>';
const errorHTML = (title, msg) => `<div class="card error-card fade-up"><h3>${esc(title)}</h3><p>${esc(msg)}</p></div>`;
const INK = '#1d1d1f';

const state = {
  stats: null,
  exploreKind: 'airline',
  exploreKey: null,
  catalogCache: {},
  catalogOrder: 'iata',  // 2.2: catalogue defaults to IATA order
  entityOrder: 'routes', // 2.1: per-entity tables default to route order
  hopKey: null,
  code: null,
  codeName: null,
  codeCache: {},
  id: null,
  maps: {},
};

// ------------------------------------------------------------- segmented

function segmented(el, onChange) {
  const thumb = $('.seg-thumb', el);
  const buttons = $$('button', el);
  function set(kind, fire) {
    const btn = buttons.find((b) => b.dataset.kind === kind) || buttons[0];
    buttons.forEach((b) => b.classList.toggle('active', b === btn));
    thumb.style.width = `${btn.offsetWidth}px`;
    thumb.style.transform = `translateX(${btn.offsetLeft - 3}px)`;
    if (fire) onChange(btn.dataset.kind);
  }
  buttons.forEach((b) => b.addEventListener('click', () => set(b.dataset.kind, true)));
  return {
    set: (kind) => set(kind, false),
    refresh: () => set((buttons.find((b) => b.classList.contains('active')) || buttons[0]).dataset.kind, false),
  };
}

// ---------------------------------------------------------- autocomplete

function resultItemHTML(it, i) {
  return `<div class="ac-item" data-i="${i}"><span class="code-pill">${esc(it.code || '↗')}</span>
    <div class="ac-main"><div class="ac-title">${esc(it.title)}</div><div class="ac-sub">${esc(it.sub)}</div></div></div>`;
}

function searchItems(data) {
  const groups = [];
  if (data.airports?.length) {
    groups.push(['Airports', data.airports.map((a) => ({
      kind: 'airport', code: a.iata, title: a.name,
      sub: `${a.city ? a.city + ', ' : ''}${a.country} · ${fmt(a.routes)} routes`,
    }))]);
  }
  if (data.airlines?.length) {
    groups.push(['Airlines', data.airlines.map((a) => ({
      kind: 'airline', code: a.iata, title: a.name,
      sub: `${a.country || 'Unknown country'} · ${a.active === 'Y' ? 'Active' : 'Inactive'} · ${fmt(a.routes)} routes`,
    }))]);
  }
  return groups;
}

function renderGroups(container, groups) {
  const items = [];
  container.innerHTML = groups.map(([label, list]) => `<div class="ac-group">${esc(label)}</div>` +
    list.map((it) => { items.push(it); return resultItemHTML(it, items.length - 1); }).join('')).join('');
  return items;
}

function autocomplete(input, { type = () => 'all', onPick }) {
  const shell = input.parentElement;
  let box = null; let items = []; let idx = -1; let seq = 0;

  const close = () => { box?.remove(); box = null; items = []; idx = -1; };
  const highlight = () => {
    $$('.ac-item', box).forEach((el, i) => el.classList.toggle('active', i === idx));
    $('.ac-item.active', box)?.scrollIntoView({ block: 'nearest' });
  };
  const pick = (it) => { close(); onPick(it); };

  const search = debounce(async () => {
    const q = input.value.trim();
    if (!q) { close(); return; }
    const my = ++seq;
    try {
      const data = await api(`/api/search?q=${enc(q)}&type=${type()}`);
      if (my !== seq || document.activeElement !== input) return;
      const groups = searchItems(data);
      close();
      if (!groups.length) return;
      box = document.createElement('div');
      box.className = 'ac';
      items = renderGroups(box, groups);
      box.addEventListener('mousedown', (e) => {
        const el = e.target.closest('.ac-item');
        if (el) { e.preventDefault(); pick(items[+el.dataset.i]); }
      });
      shell.appendChild(box);
    } catch { /* ignore network hiccups while typing */ }
  }, 120);

  input.addEventListener('input', search);
  input.addEventListener('keydown', (e) => {
    if (!box) return;
    if (e.key === 'ArrowDown') { idx = Math.min(items.length - 1, idx + 1); highlight(); e.preventDefault(); }
    else if (e.key === 'ArrowUp') { idx = Math.max(0, idx - 1); highlight(); e.preventDefault(); }
    else if (e.key === 'Enter' && idx >= 0) { e.preventDefault(); e.stopPropagation(); pick(items[idx]); }
    else if (e.key === 'Escape') close();
  });
  input.addEventListener('blur', () => setTimeout(close, 120));
  return { close, hasSelection: () => box && idx >= 0 };
}

// Resolve free text to an entity: exact code first, then best search hit.
async function resolveQuery(q, kind = 'all') {
  q = q.trim();
  if (!q) return null;
  const data = await api(`/api/search?q=${enc(q)}&type=${kind}`);
  const up = q.toUpperCase();
  const exactAirport = data.airports.find((a) => a.iata === up);
  const exactAirline = data.airlines.find((a) => a.iata === up);
  if (kind !== 'airport' && exactAirline && (up.length === 2 || !exactAirport)) return { kind: 'airline', code: exactAirline.iata };
  if (kind !== 'airline' && exactAirport) return { kind: 'airport', code: exactAirport.iata };
  if (kind !== 'airline' && data.airports[0]) return { kind: 'airport', code: data.airports[0].iata };
  if (kind !== 'airport' && data.airlines[0]) return { kind: 'airline', code: data.airlines[0].iata };
  return null;
}

// ------------------------------------------------------------------ maps

function makeMap(el, key) {
  if (state.maps[key]) { state.maps[key].remove(); delete state.maps[key]; }
  if (!window.L) { el.innerHTML = '<div class="empty-row">Map unavailable offline.</div>'; return null; }
  const map = L.map(el, { preferCanvas: true, zoomControl: false, scrollWheelZoom: false, worldCopyJump: false, minZoom: 1, zoomSnap: 0.25 });
  L.control.zoom({ position: 'bottomright' }).addTo(map);
  const esri = 'https://server.arcgisonline.com/ArcGIS/rest/services/Canvas';
  L.tileLayer(`${esri}/World_Light_Gray_Base/MapServer/tile/{z}/{y}/{x}`, {
    maxZoom: 16, attribution: 'Tiles &copy; Esri &mdash; Esri, HERE, Garmin, &copy; OpenStreetMap contributors',
  }).addTo(map);
  L.tileLayer(`${esri}/World_Light_Gray_Reference/MapServer/tile/{z}/{y}/{x}`, { maxZoom: 16, pane: 'shadowPane', opacity: 0.8 }).addTo(map);
  map.on('click focus', () => map.scrollWheelZoom.enable());
  map.on('mouseout', () => map.scrollWheelZoom.disable());
  state.maps[key] = map;
  return map;
}

// Shift `lon` by ±360 so it sits within 180° of `ref` (keeps Pacific arcs short).
const nearLon = (lon, ref) => lon + 360 * Math.round((ref - lon) / 360);

// Points along the great circle from a to b ([lat, lon]), longitudes kept continuous.
function greatCircle(a, b, n = 28) {
  const r = Math.PI / 180;
  const [p1, l1, p2, l2] = [a[0] * r, a[1] * r, b[0] * r, b[1] * r];
  const d = 2 * Math.asin(Math.sqrt(Math.sin((p2 - p1) / 2) ** 2 + Math.cos(p1) * Math.cos(p2) * Math.sin((l2 - l1) / 2) ** 2));
  if (!d) return [a, b];
  const pts = [];
  for (let i = 0; i <= n; i++) {
    const f = i / n;
    const A = Math.sin((1 - f) * d) / Math.sin(d);
    const B = Math.sin(f * d) / Math.sin(d);
    const x = A * Math.cos(p1) * Math.cos(l1) + B * Math.cos(p2) * Math.cos(l2);
    const y = A * Math.cos(p1) * Math.sin(l1) + B * Math.cos(p2) * Math.sin(l2);
    const z = A * Math.sin(p1) + B * Math.sin(p2);
    pts.push([Math.atan2(z, Math.hypot(x, y)) / r, Math.atan2(y, x) / r]);
  }
  pts[0][1] = a[1];
  for (let i = 1; i < pts.length; i++) pts[i][1] = nearLon(pts[i][1], pts[i - 1][1]);
  return pts;
}

const pinIcon = (html, cls = '') => L.divIcon({ className: '', html: `<div class="pin ${cls}">${html}</div>`, iconSize: null, iconAnchor: [13, 13] });

function airportPopup(a, extra = '') {
  return `<b>${esc(a.iata)}</b> · ${esc(a.name)}<br>${esc([a.city, a.country].filter(Boolean).join(', '))}${extra}
    <br><a href="#/explore/airport/${enc(a.iata)}">Open airport ›</a>`;
}

function drawAirlineMap(el, rep) {
  const map = makeMap(el, 'explore');
  if (!map) return;
  const max = Math.max(1, ...rep.airports.map((a) => a.routes));
  rep.segments.forEach(([la1, lo1, la2, lo2]) => {
    L.polyline(greatCircle([la1, lo1], [la2, nearLon(lo2, lo1)], 20), { color: INK, weight: 0.8, opacity: 0.22, interactive: false }).addTo(map);
  });
  const bounds = [];
  rep.airports.forEach((a) => {
    const r = 2.5 + 11 * Math.sqrt(a.routes / max);
    L.circleMarker([a.lat, a.lon], { radius: r, color: '#fff', weight: 1, fillColor: INK, fillOpacity: 0.9 })
      .bindPopup(airportPopup(a, `<br>${fmt(a.routes)} routes`)).addTo(map);
    bounds.push([a.lat, a.lon]);
  });
  if (bounds.length) map.fitBounds(bounds, { padding: [30, 30], maxZoom: 6 }); else map.setView([20, 0], 2);
}

function drawAirportMap(el, airport, dests) {
  const map = makeMap(el, 'explore');
  if (!map) return;
  const home = [airport.latitude, airport.longitude];
  const max = Math.max(1, ...dests.map((d) => d.routes));
  const bounds = [home];
  dests.forEach((d) => {
    const p = [d.lat, nearLon(d.lon, home[1])];
    L.polyline(greatCircle(home, p, 32), { color: INK, weight: 0.8 + 1.6 * (d.routes / max), opacity: 0.4, interactive: false }).addTo(map);
    L.circleMarker(p, { radius: 3.5, color: '#fff', weight: 1, fillColor: INK, fillOpacity: 1 })
      .bindPopup(airportPopup(d, `<br>${mi(d.miles)} mi · ${fmt(d.routes)} route${d.routes > 1 ? 's' : ''}`)).addTo(map);
    bounds.push(p);
  });
  L.marker(home, { icon: pinIcon(esc(airport.iata), 'end') }).addTo(map);
  if (bounds.length > 1) map.fitBounds(bounds, { padding: [30, 30], maxZoom: 7 }); else map.setView(home, 6);
}

function drawHopMap(el, d) {
  const map = makeMap(el, 'hop');
  if (!map) return;
  const S = [d.source.latitude, d.source.longitude];
  const D = [d.dest.latitude, nearLon(d.dest.longitude, S[1])];
  const bounds = [S, D];
  const path = (h) => {
    const X = [h.lat, nearLon(h.lon, S[1])];
    const a = greatCircle(S, X, 24);
    const b = greatCircle(X, [D[0], nearLon(D[1], X[1])], 24);
    return { X, pts: a.concat(b.slice(1)) };
  };
  d.hubs.slice(5, 80).forEach((h) => {
    L.polyline(path(h).pts, { color: '#8e8e93', weight: 0.8, opacity: 0.3, interactive: false }).addTo(map);
  });
  L.polyline(greatCircle(S, D, 40), { color: INK, weight: 1.2, opacity: 0.5, dashArray: '4 7', interactive: false }).addTo(map);
  d.hubs.slice(0, 5).reverse().forEach((h, i, arr) => {
    const rank = arr.length - i;
    const { X, pts } = path(h);
    L.polyline(pts, { color: INK, weight: rank === 1 ? 2.5 : 1.6, opacity: rank === 1 ? 0.95 : 0.7 }).addTo(map);
    L.marker(X, { icon: pinIcon(rank), zIndexOffset: 500 })
      .bindPopup(airportPopup(h, `<br>${fmt(h.routes)} routes (${h.inbound} in, ${h.outbound} out) · ${mi(h.miles)} mi total`))
      .addTo(map);
    bounds.push(X);
  });
  L.marker(S, { icon: pinIcon(esc(d.source.iata), 'end'), zIndexOffset: 1000 }).addTo(map);
  L.marker(D, { icon: pinIcon(esc(d.dest.iata), 'end'), zIndexOffset: 1000 }).addTo(map);
  map.fitBounds(bounds, { padding: [50, 50], maxZoom: 6 });
}

// ----------------------------------------------------------------- tables

// `orders` adds an "Order by" toggle: [{ key, label, compare(a, b), subtitle }].
// Each row gets `_rank`, its position in the chosen order.
// `detail(r)` makes rows expandable: a + button opens a panel under the row.
function dataTable(host, { title, subtitle, columns, rows, pageSize = 25, filterKeys = [], onRow, csvUrl, emptyText = 'Nothing matches that filter.', orders, order, onOrder, detail, footnote }) {
  let filtered = rows.slice(); let page = 0; let sortCol = null; let sortAsc = true;
  const open = new Set();
  if (detail) {
    columns = [{ label: '', nosort: true, cls: 'x-col', render: (r) => `<button type="button" class="expand${open.has(r) ? ' open' : ''}" aria-expanded="${open.has(r)}" aria-label="Show airlines"><i></i></button>` }, ...columns];
  }
  const orderHTML = orders ? `<div class="order-toggle"><span>Order by</span><div class="segmented small" role="tablist" aria-label="Order by">
      <span class="seg-thumb"></span>${orders.map((o) => `<button type="button" data-kind="${o.key}">${esc(o.label)}</button>`).join('')}</div></div>` : '';
  host.innerHTML = `<div class="card table-card fade-up">
    <div class="table-head"><div><h3>${title}</h3><p class="table-sub">${subtitle || ''}</p></div>
      <div class="table-tools">${orderHTML}<input class="filter" type="search" placeholder="Filter" aria-label="Filter rows">
      ${csvUrl ? `<a class="btn secondary small" href="${csvUrl}">Download CSV</a>` : ''}</div></div>
    <div class="table-scroll"><table class="data"><thead><tr>${columns.map((c, i) => (c.nosort ? `<th class="x-col"></th>` : `<th data-i="${i}" class="${c.num ? 'num' : ''}" title="Sort by ${esc(c.label)}">${esc(c.label)}</th>`)).join('')}</tr></thead><tbody></tbody></table></div>
    ${footnote ? `<p class="table-foot">${footnote}</p>` : ''}
    <div class="pager"><span class="pager-info"></span><div class="pager-buttons"><button type="button" data-p="-1" aria-label="Previous page">‹</button><button type="button" data-p="1" aria-label="Next page">›</button></div></div>
  </div>`;
  const tbody = $('tbody', host); const info = $('.pager-info', host);
  const [prev, next] = $$('.pager button', host); const filterInput = $('.filter', host);

  function draw() {
    const start = page * pageSize;
    const slice = filtered.slice(start, start + pageSize);
    tbody.innerHTML = slice.length
      ? slice.map((r, i) => `<tr class="${onRow || detail ? 'clickable' : ''}${open.has(r) ? ' is-open' : ''}" data-i="${start + i}">${columns.map((c) =>
          `<td class="${c.cls || ''}${c.num ? ' num' : ''}">${c.render ? c.render(r) : esc(r[c.key])}</td>`).join('')}</tr>` +
          (detail && open.has(r) ? `<tr class="detail-row"><td colspan="${columns.length}"><div class="detail">${detail(r)}</div></td></tr>` : '')).join('')
      : `<tr><td colspan="${columns.length}" class="empty-row">${esc(emptyText)}</td></tr>`;
    info.textContent = filtered.length ? `${fmt(start + 1)}–${fmt(start + slice.length)} of ${fmt(filtered.length)}` : 'No results';
    prev.disabled = page === 0;
    next.disabled = start + pageSize >= filtered.length;
  }
  function apply() {
    const q = filterInput.value.trim().toLowerCase();
    filtered = q ? rows.filter((r) => filterKeys.some((k) => String(r[k] ?? '').toLowerCase().includes(q))) : rows.slice();
    if (sortCol !== null) {
      const c = columns[sortCol];
      const get = c.sort || ((r) => r[c.key]);
      filtered.sort((a, b) => {
        const x = get(a); const y = get(b);
        const cmp = typeof x === 'number' && typeof y === 'number' ? x - y : String(x ?? '').localeCompare(String(y ?? ''));
        return sortAsc ? cmp : -cmp;
      });
    }
    page = 0;
    draw();
  }
  filterInput.addEventListener('input', debounce(apply, 120));
  $$('th[data-i]', host).forEach((th) => th.addEventListener('click', () => {
    const i = +th.dataset.i;
    if (sortCol === i) sortAsc = !sortAsc; else { sortCol = i; sortAsc = !columns[i].num; }
    $$('th', host).forEach((h) => h.classList.remove('sorted', 'asc'));
    th.classList.add('sorted'); if (sortAsc) th.classList.add('asc');
    apply();
  }));
  prev.addEventListener('click', () => { page--; draw(); });
  next.addEventListener('click', () => { page++; draw(); });
  if (detail) {
    tbody.addEventListener('click', (e) => {
      const tr = e.target.closest('tr[data-i]'); if (!tr) return;
      const r = filtered[+tr.dataset.i];
      if (open.has(r)) open.delete(r); else open.add(r);
      draw();
    });
  } else if (onRow) tbody.addEventListener('click', (e) => { const tr = e.target.closest('tr[data-i]'); if (tr) onRow(filtered[+tr.dataset.i]); });

  function setOrder(key) {
    const o = orders.find((x) => x.key === key) || orders[0];
    rows.sort(o.compare);
    rows.forEach((r, i) => { r._rank = i + 1; });
    if (o.subtitle) $('.table-sub', host).textContent = o.subtitle;
    sortCol = null;
    $$('th', host).forEach((h) => h.classList.remove('sorted', 'asc'));
  }
  if (orders) {
    const seg = segmented($('.segmented', host), (key) => { setOrder(key); apply(); onOrder?.(key); });
    seg.set(order || orders[0].key);
    document.fonts?.ready.then(seg.refresh);
    setOrder(order || orders[0].key);
    filtered = rows.slice();
  }
  draw();
  return {
    // Show every row again, turn to the page holding the first match, open it
    // and scroll to it. Nothing is filtered out.
    reveal(match) {
      if (filterInput.value) { filterInput.value = ''; apply(); }
      const idx = filtered.findIndex(match);
      if (idx < 0) return;
      page = Math.floor(idx / pageSize);
      if (detail) open.add(filtered[idx]);
      draw();
      const tr = $(`tr[data-i="${idx}"]`, tbody);
      tr.classList.add('flash');
      tr.scrollIntoView({ behavior: 'smooth', block: 'center' });
    },
  };
}

const pill = (code) => `<span class="code-pill">${esc(code || '—')}</span>`;
const bar = (value, max) => `<div class="bar-cell"><span class="bar"><i style="width:${Math.max(2, (100 * value) / max)}%"></i></span><b>${fmt(value)}</b></div>`;

function fieldsHTML(pairs) {
  return `<dl class="fields">${pairs.map(([k, v]) => {
    const empty = v === '' || v === null || v === undefined;
    return `<div><dt>${esc(k)}</dt><dd class="${empty ? 'empty' : ''}">${empty ? '—' : esc(v)}</dd></div>`;
  }).join('')}</dl>`;
}

// ------------------------------------------------------------------ hero

const hero = (() => {
  const canvas = $('#heroCanvas');
  const ctx = canvas.getContext('2d');
  const reduce = matchMedia('(prefers-reduced-motion: reduce)').matches;
  const colors = ['255,255,255', '210,210,215', '161,161,166'];
  let W = 0; let H = 0; let dpr = 1; let base = null; let geo = null;
  let arcs = []; let rings = []; let running = false; let onPage = false; let inView = true; let last = 0;

  function project(lat, lon) {
    const s = Math.max(W / 335, H / 190);
    return [(lon + 180) * s + (W - 360 * s) / 2, (80 - lat) * s + (H - 150 * s) / 2];
  }

  function buildBase() {
    if (!geo) return;
    dpr = Math.min(2, window.devicePixelRatio || 1);
    W = canvas.clientWidth; H = canvas.clientHeight;
    canvas.width = W * dpr; canvas.height = H * dpr;
    base = document.createElement('canvas');
    base.width = canvas.width; base.height = canvas.height;
    const b = base.getContext('2d');
    b.scale(dpr, dpr);
    for (const [lat, lon, routes] of geo.airports) {
      const [x, y] = project(lat, lon);
      if (x < -5 || x > W + 5 || y < -5 || y > H + 5) continue;
      const r = Math.min(2.6, 0.5 + Math.sqrt(routes) / 15);
      if (routes > 180) {
        const g = b.createRadialGradient(x, y, 0, x, y, r * 6);
        g.addColorStop(0, 'rgba(255,255,255,0.16)'); g.addColorStop(1, 'rgba(255,255,255,0)');
        b.fillStyle = g; b.beginPath(); b.arc(x, y, r * 6, 0, Math.PI * 2); b.fill();
      }
      b.fillStyle = `rgba(255,255,255,${Math.min(0.85, 0.16 + routes / 350)})`;
      b.beginPath(); b.arc(x, y, r, 0, Math.PI * 2); b.fill();
    }
    drawFrame(0);
  }

  function spawn() {
    const [la1, lo1, la2, lo2] = geo.arcs[(Math.random() * geo.arcs.length) | 0];
    const flip = Math.random() < 0.5;
    const p0 = project(flip ? la2 : la1, flip ? lo2 : lo1);
    const p1 = project(flip ? la1 : la2, flip ? lo1 : lo2);
    const dx = p1[0] - p0[0]; const dy = p1[1] - p0[1]; const len = Math.hypot(dx, dy);
    if (len < 40 || len > W * 0.6) return;
    let nx = -dy / len; let ny = dx / len;
    if (ny > 0) { nx = -nx; ny = -ny; }
    const c = [(p0[0] + p1[0]) / 2 + nx * len * 0.28, (p0[1] + p1[1]) / 2 + ny * len * 0.28];
    arcs.push({ p0, p1, c, t: 0, speed: 0.35 + Math.random() * 0.25, color: colors[(Math.random() * colors.length) | 0] });
  }

  const bez = (a, u) => {
    const v = 1 - u;
    return [v * v * a.p0[0] + 2 * v * u * a.c[0] + u * u * a.p1[0], v * v * a.p0[1] + 2 * v * u * a.c[1] + u * u * a.p1[1]];
  };
  const ease = (x) => (x <= 0 ? 0 : x >= 1 ? 1 : 1 - (1 - x) ** 3);

  function drawFrame(dt) {
    if (!base) return;
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.clearRect(0, 0, canvas.width, canvas.height);
    ctx.drawImage(base, 0, 0);
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    if (reduce || !geo?.arcs.length) return;

    while (arcs.length < 18) spawn();
    arcs.forEach((a) => { a.t += dt * a.speed; });
    for (const a of arcs) {
      const head = ease(a.t); const tail = ease(a.t - 0.45);
      if (head - tail < 0.002) continue;
      const hp = bez(a, head); const tp = bez(a, tail);
      const g = ctx.createLinearGradient(tp[0], tp[1], hp[0], hp[1]);
      g.addColorStop(0, `rgba(${a.color},0)`); g.addColorStop(1, `rgba(${a.color},0.95)`);
      ctx.strokeStyle = g; ctx.lineWidth = 1.6; ctx.lineCap = 'round';
      ctx.beginPath();
      for (let i = 0; i <= 26; i++) { const p = bez(a, tail + ((head - tail) * i) / 26); i ? ctx.lineTo(p[0], p[1]) : ctx.moveTo(p[0], p[1]); }
      ctx.stroke();
      if (a.t < 1) {
        const glow = ctx.createRadialGradient(hp[0], hp[1], 0, hp[0], hp[1], 7);
        glow.addColorStop(0, `rgba(${a.color},0.9)`); glow.addColorStop(1, `rgba(${a.color},0)`);
        ctx.fillStyle = glow; ctx.beginPath(); ctx.arc(hp[0], hp[1], 7, 0, Math.PI * 2); ctx.fill();
        ctx.fillStyle = '#fff'; ctx.beginPath(); ctx.arc(hp[0], hp[1], 1.6, 0, Math.PI * 2); ctx.fill();
      } else if (!a.landed) {
        a.landed = true; rings.push({ x: a.p1[0], y: a.p1[1], t: 0, color: a.color });
      }
    }
    arcs = arcs.filter((a) => a.t < 1.45);
    rings.forEach((r) => { r.t += dt; });
    rings = rings.filter((r) => r.t < 1.2);
    for (const r of rings) {
      ctx.strokeStyle = `rgba(${r.color},${0.7 * (1 - r.t / 1.2)})`; ctx.lineWidth = 1.2;
      ctx.beginPath(); ctx.arc(r.x, r.y, 2 + r.t * 16, 0, Math.PI * 2); ctx.stroke();
    }
  }

  function loop(now) {
    if (!running) return;
    const dt = Math.min(0.05, (now - last) / 1000 || 0);
    last = now;
    drawFrame(dt);
    requestAnimationFrame(loop);
  }

  function update() {
    const should = onPage && inView && !document.hidden && !!geo;
    if (should && !running) { running = true; last = performance.now(); requestAnimationFrame(loop); }
    if (!should) running = false;
  }

  new IntersectionObserver(([e]) => { inView = e.isIntersecting; update(); }).observe(canvas);
  document.addEventListener('visibilitychange', update);
  window.addEventListener('resize', debounce(() => { if (onPage) buildBase(); }, 150));

  return {
    async setActive(active) {
      onPage = active;
      if (active && !geo) {
        try { geo = await api('/api/geo'); } catch { return; }
      }
      if (active && (!base || canvas.clientWidth !== W)) buildBase();
      update();
    },
  };
})();

// ------------------------------------------------------------------ home

async function showHome() {
  if (state.stats) return;
  try {
    const s = await api('/api/stats');
    state.stats = s;
    $$('[data-stat]').forEach((el) => { el.textContent = fmt(s[el.dataset.stat]); });
    $$('[data-count]').forEach((el) => { el.dataset.target = s[el.dataset.count]; });
    countObserver();
    const maxAp = s.topAirports[0]?.routes || 1;
    $('#topAirports').innerHTML = s.topAirports.map((a, i) => `<a class="rank-row" href="#/explore/airport/${enc(a.iata)}">
      <span class="rank-n">${i + 1}</span>${pill(a.iata)}<span class="rank-name">${esc(a.name)}<small>${esc(a.city)}, ${esc(a.country)}</small></span>
      <span class="rank-val"><span class="bar"><i style="width:${(100 * a.routes) / maxAp}%"></i></span>${fmt(a.routes)}</span></a>`).join('');
    const maxAl = s.topAirlines[0]?.routes || 1;
    $('#topAirlines').innerHTML = s.topAirlines.map((a, i) => `<a class="rank-row" href="#/explore/airline/${enc(a.iata)}">
      <span class="rank-n">${i + 1}</span>${pill(a.iata)}<span class="rank-name">${esc(a.name)}<small>${esc(a.country)}</small></span>
      <span class="rank-val"><span class="bar"><i style="width:${(100 * a.routes) / maxAl}%"></i></span>${fmt(a.routes)}</span></a>`).join('');
  } catch (e) {
    toast(e.message);
  }
}

function countObserver() {
  const io = new IntersectionObserver((entries) => {
    entries.forEach((e) => {
      if (!e.isIntersecting || !e.target.dataset.target) return;
      io.unobserve(e.target);
      const el = e.target; const target = +el.dataset.target; const t0 = performance.now(); const dur = 1600;
      const step = (now) => {
        const p = Math.min(1, (now - t0) / dur);
        el.textContent = fmt(Math.round(target * (1 - 2 ** (-10 * p))));
        if (p < 1) requestAnimationFrame(step); else el.textContent = fmt(target);
      };
      requestAnimationFrame(step);
    });
  }, { threshold: 0.4 });
  $$('[data-count]').forEach((el) => io.observe(el));
}

const heroInput = $('#heroSearch');
const heroAc = autocomplete(heroInput, { onPick: (it) => go(`#/explore/${it.kind}/${enc(it.code)}`) });
heroInput.addEventListener('keydown', async (e) => {
  if (e.key !== 'Enter' || heroAc.hasSelection()) return;
  heroAc.close();
  const hit = await resolveQuery(heroInput.value).catch(() => null);
  if (hit) go(`#/explore/${hit.kind}/${enc(hit.code)}`); else toast('No airport or airline matches that search.');
});

// --------------------------------------------------------------- explore

const EXAMPLES = {
  airline: ['AA', 'UA', 'DL', 'LH', 'BA', 'EK', 'FR', 'SQ'],
  airport: ['SFO', 'JFK', 'LHR', 'HND', 'DXB', 'SJC', 'CDG', 'SYD'],
};
const exploreSeg = segmented($('#exploreSeg'), (kind) => { setExploreKind(kind, true); go(`#/explore/${kind}`); });

// Orderings for the "Order by" toggle. Empty codes sort last; ties break by name.
const byCode = (k) => (a, b) => {
  const x = a[k] || '￿'; const y = b[k] || '￿';
  return x < y ? -1 : x > y ? 1 : String(a.name).localeCompare(String(b.name));
};
const byRoutes = (k) => (a, b) => (b[k] - a[k]) || byCode('iata')(a, b);
const ORDER_KEYS = { iata: 'IATA code', routes: 'Routes' };
function orderList(routesKey, subtitles) {
  return [
    { key: 'iata', label: ORDER_KEYS.iata, compare: byCode('iata'), subtitle: subtitles.iata },
    { key: 'routes', label: ORDER_KEYS.routes, compare: byRoutes(routesKey), subtitle: subtitles.routes },
  ];
}
const exploreInput = $('#exploreInput');
autocomplete(exploreInput, { type: () => state.exploreKind, onPick: (it) => go(`#/explore/${it.kind}/${enc(it.code)}`) });

function setExploreKind(kind, userAction) {
  state.exploreKind = kind;
  exploreSeg.set(kind);
  exploreInput.placeholder = kind === 'airline' ? 'Airline IATA code (e.g. AA) or name' : 'Airport IATA code (e.g. SFO), name or city';
  $('#exploreChips').innerHTML = '<span class="chips-label">Try</span>' +
    EXAMPLES[kind].map((c) => `<button type="button" class="chip" data-code="${c}">${c}</button>`).join('');
  if (userAction) { exploreInput.value = ''; exploreInput.focus(); }
}
$('#exploreChips').addEventListener('click', (e) => {
  const b = e.target.closest('.chip');
  if (b) go(`#/explore/${state.exploreKind}/${b.dataset.code}`);
});
$('#exploreForm').addEventListener('submit', async (e) => {
  e.preventDefault();
  const q = exploreInput.value.trim();
  if (!q) return;
  const hit = await resolveQuery(q, state.exploreKind).catch(() => null);
  if (hit) go(`#/explore/${hit.kind}/${enc(hit.code)}`);
  else showExploreError(`No ${state.exploreKind} matches “${q}”.`);
});

function showExploreError(msg) {
  state.exploreKey = null;
  $('#exploreResult').innerHTML = errorHTML(msg, state.exploreKind === 'airline'
    ? 'Airline IATA codes are two characters, like AA, LH or 9W.'
    : 'Airport IATA codes are three letters, like SFO, LHR or NRT.');
}

async function showExplore(args) {
  const kind = args[0] === 'airport' ? 'airport' : 'airline';
  if (kind !== state.exploreKind || !$('#exploreChips').innerHTML) setExploreKind(kind, false);
  exploreSeg.refresh();
  const code = (args[1] || '').toUpperCase();
  if (!code) { exploreInput.value = ''; showCatalogue(kind); return; }
  const key = `${kind}:${code}`;
  if (state.exploreKey === key) return;
  state.exploreKey = key;
  exploreInput.value = code;
  const out = $('#exploreResult');
  out.innerHTML = loadingHTML;
  try {
    if (kind === 'airline') {
      const [ent, rep] = await Promise.all([api(`/api/airline?iata=${enc(code)}`), api(`/api/report/airline?iata=${enc(code)}`)]);
      if (state.exploreKey === key) renderAirline(ent, rep);
    } else {
      const [ent, rep] = await Promise.all([api(`/api/airport?iata=${enc(code)}`), api(`/api/report/airport?iata=${enc(code)}`)]);
      if (state.exploreKey === key) renderAirport(ent, rep);
    }
  } catch (e) {
    if (state.exploreKey === key) showExploreError(e.message);
  }
}

function renderAirline(ent, rep) {
  const a = ent.airline;
  const out = $('#exploreResult');
  const shared = ent.sharesCode.length
    ? `<div class="card note fade-up"><div>The code <b>${esc(a.iata)}</b> is also used by ${ent.sharesCode.map((s) => `<b>${esc(s.name)}</b> (${s.active === 'Y' ? 'active' : 'inactive'}, ${fmt(s.routeCount)} routes)`).join(', ')}. Showing the airline with the most routes.</div></div>`
    : '';
  out.innerHTML = `
    <div class="card entity-head fade-up">
      <div class="monogram">${esc(a.iata)}</div>
      <div class="entity-title">
        <h2>${esc(a.name)}</h2>
        <p>${esc([a.country, a.callsign && `Callsign “${a.callsign}”`].filter(Boolean).join(' · '))}</p>
        <div class="pills">
          ${a.active === 'Y' ? '<span class="pill green"><span class="dot"></span>Active</span>' : '<span class="pill gray">Inactive</span>'}
          <span class="pill blue">${fmt(rep.totalRoutes)} routes</span>
          <span class="pill">${fmt(rep.airports.length)} airports</span>
        </div>
      </div>
    </div>
    ${shared}
    <div class="entity-grid fade-up">
      <div class="card"><h3 class="card-title">Airline details</h3>${fieldsHTML([
        ['Name', a.name], ['IATA code', a.iata], ['ICAO code', a.icao], ['Callsign', a.callsign],
        ['Alias', a.alias], ['Country', a.country], ['Active', a.active === 'Y' ? 'Yes (Y)' : a.active === 'N' ? 'No (N)' : a.active],
        ['OpenFlights ID', a.id], ['Routes in database', fmt(a.routeCount)],
      ])}</div>
      <div class="card map-card"><div class="map" id="exploreMap"></div><div class="map-legend">Route network · ${fmt(rep.segments.length)} city pairs</div></div>
    </div>
    <div id="exploreTable"></div>`;
  drawAirlineMap($('#exploreMap'), rep);
  const max = Math.max(1, ...rep.airports.map((r) => r.routes));
  dataTable($('#exploreTable'), {
    title: `Airports reached by ${esc(a.name)}`,
    orders: orderList('routes', {
      iata: 'Ordered by airport IATA code.',
      routes: 'Ordered by the number of this airline’s routes to or from each airport.',
    }),
    order: state.entityOrder,
    onOrder: (k) => { state.entityOrder = k; },
    rows: rep.airports,
    filterKeys: ['iata', 'name', 'city', 'country'],
    csvUrl: `/api/report/airline?iata=${enc(a.iata)}&format=csv`,
    onRow: (r) => go(`#/explore/airport/${enc(r.iata)}`),
    columns: [
      { label: '#', key: '_rank', cls: 'rank', num: true },
      { label: 'Airport', key: 'iata', render: (r) => pill(r.iata) },
      { label: 'Name', key: 'name', cls: 'strong' },
      { label: 'City', key: 'city', cls: 'muted' },
      { label: 'Country', key: 'country', cls: 'muted' },
      { label: '# Routes', key: 'routes', num: true, render: (r) => bar(r.routes, max) },
      { label: 'Departures', key: 'departures', num: true },
      { label: 'Arrivals', key: 'arrivals', num: true },
    ],
  });
}

const DST = { E: 'Europe', A: 'US/Canada', S: 'South America', O: 'Australia', Z: 'New Zealand', N: 'None', U: 'Unknown' };
function localTime(tz) {
  try { return new Intl.DateTimeFormat('en-US', { timeZone: tz, weekday: 'short', hour: 'numeric', minute: '2-digit' }).format(new Date()); } catch { return ''; }
}

function renderAirport(ent, rep) {
  const a = ent.airport;
  const out = $('#exploreResult');
  const time = a.tz ? localTime(a.tz) : '';
  const tzNum = a.timezone === '' ? '' : `UTC${+a.timezone >= 0 ? '+' : ''}${a.timezone}`;
  out.innerHTML = `
    <div class="card entity-head fade-up">
      <div class="monogram airport">${esc(a.iata)}</div>
      <div class="entity-title">
        <h2>${esc(a.name)}</h2>
        <p>${esc([a.city, a.country].filter(Boolean).join(', '))}</p>
        <div class="pills">
          <span class="pill blue">${fmt(rep.totalRoutes)} routes</span>
          <span class="pill">${fmt(rep.airlines.length)} airlines</span>
          <span class="pill">${fmt(rep.destinations.length)} nonstop destinations</span>
          ${time ? `<span class="pill gray">Local time ${esc(time)}</span>` : ''}
        </div>
      </div>
    </div>
    <div class="entity-grid fade-up">
      <div class="card"><h3 class="card-title">Airport details</h3>${fieldsHTML([
        ['Name', a.name], ['City', a.city], ['Country', a.country], ['IATA code', a.iata], ['ICAO code', a.icao],
        ['Latitude', `${a.latitude.toFixed(6)}°`], ['Longitude', `${a.longitude.toFixed(6)}°`], ['Altitude', `${fmt(a.altitude)} ft`],
        ['Timezone', tzNum], ['DST', a.dst ? `${a.dst} · ${DST[a.dst] || ''}` : ''], ['Tz database', a.tz],
        ['Type', a.type], ['Source', a.source], ['OpenFlights ID', a.id], ['Routes in database', fmt(a.routeCount)],
      ])}</div>
      <div class="card map-card"><div class="map" id="exploreMap"></div><div class="map-legend">${fmt(rep.destinations.length)} nonstop destinations</div></div>
    </div>
    <div id="exploreTable"></div>`;
  drawAirportMap($('#exploreMap'), a, rep.destinations);
  const max = Math.max(1, ...rep.airlines.map((r) => r.routes));
  dataTable($('#exploreTable'), {
    title: `Airlines serving ${esc(a.iata)}`,
    orders: orderList('routes', {
      iata: 'Ordered by airline IATA code.',
      routes: 'Ordered by the number of each airline’s routes to or from this airport.',
    }),
    order: state.entityOrder,
    onOrder: (k) => { state.entityOrder = k; },
    rows: rep.airlines,
    filterKeys: ['iata', 'icao', 'name', 'country'],
    csvUrl: `/api/report/airport?iata=${enc(a.iata)}&format=csv`,
    onRow: (r) => r.iata && go(`#/explore/airline/${enc(r.iata)}`),
    columns: [
      { label: '#', key: '_rank', cls: 'rank', num: true },
      { label: 'Airline', key: 'iata', render: (r) => pill(r.iata || r.icao) },
      { label: 'Name', key: 'name', cls: 'strong' },
      { label: 'Country', key: 'country', cls: 'muted' },
      { label: 'Active', key: 'active', render: (r) => (r.active === 'Y' ? '<span class="pill green">Yes</span>' : '<span class="pill gray">No</span>') },
      { label: '# Routes', key: 'routes', num: true, render: (r) => bar(r.routes, max) },
      { label: 'Departures', key: 'departures', num: true },
      { label: 'Arrivals', key: 'arrivals', num: true },
    ],
  });
}

// ------------------------------------------------- catalogue (2.2a / 2.2b)
// Explore with no code selected lists every airline or airport, ordered by
// IATA code (the report) or by number of routes.

async function showCatalogue(kind) {
  const key = `all:${kind}`;
  if (state.exploreKey === key) return;
  state.exploreKey = key;
  const host = $('#exploreResult');
  host.innerHTML = loadingHTML;
  const plural = kind === 'airline' ? 'airlines' : 'airports';
  try {
    const data = state.catalogCache[plural] || (state.catalogCache[plural] = await api(`/api/report/${plural}`));
    if (state.exploreKey !== key) return;
    const rows = data[plural];
    const max = Math.max(1, ...rows.map((r) => r.routeCount));
    const common = {
      rows, pageSize: 50,
      order: state.catalogOrder,
      onOrder: (k) => { state.catalogOrder = k; },
      onRow: (r) => go(`#/explore/${kind}/${enc(r.iata)}`),
    };
    if (kind === 'airline') {
      dataTable(host, {
        ...common,
        title: `All ${fmt(data.count)} airlines`,
        orders: orderList('routeCount', {
          iata: 'Ordered by IATA code. Codes shared by several airlines list each of them.',
          routes: 'Ordered by the number of routes each airline flies.',
        }),
        filterKeys: ['iata', 'icao', 'name', 'callsign', 'country', 'alias'],
        csvUrl: '/api/report/airlines?format=csv',
        columns: [
          { label: '#', key: '_rank', cls: 'rank', num: true },
          { label: 'IATA', key: 'iata', render: (r) => pill(r.iata) },
          { label: 'Name', key: 'name', cls: 'strong' },
          { label: 'ICAO', key: 'icao', cls: 'mono' },
          { label: 'Callsign', key: 'callsign', cls: 'muted' },
          { label: 'Country', key: 'country', cls: 'muted' },
          { label: 'Routes', key: 'routeCount', num: true, render: (r) => bar(r.routeCount, max) },
          { label: 'Alias', key: 'alias', cls: 'muted' },
          { label: 'Active', key: 'active', render: (r) => (r.active === 'Y' ? '<span class="pill green">Y</span>' : `<span class="pill gray">${esc(r.active || '—')}</span>`) },
          { label: 'OpenFlights ID', key: 'id', num: true },
        ],
      });
    } else {
      dataTable(host, {
        ...common,
        title: `All ${fmt(data.count)} airports`,
        orders: orderList('routeCount', {
          iata: 'Ordered by IATA code. Every field of every airport.',
          routes: 'Ordered by the number of routes to or from each airport.',
        }),
        filterKeys: ['iata', 'icao', 'name', 'city', 'country', 'tz'],
        csvUrl: '/api/report/airports?format=csv',
        columns: [
          { label: '#', key: '_rank', cls: 'rank', num: true },
          { label: 'IATA', key: 'iata', render: (r) => pill(r.iata) },
          { label: 'Name', key: 'name', cls: 'strong' },
          { label: 'City', key: 'city' },
          { label: 'Country', key: 'country', cls: 'muted' },
          { label: 'Routes', key: 'routeCount', num: true, render: (r) => bar(r.routeCount, max) },
          { label: 'ICAO', key: 'icao', cls: 'mono' },
          { label: 'Latitude', key: 'latitude', num: true, render: (r) => r.latitude.toFixed(4) },
          { label: 'Longitude', key: 'longitude', num: true, render: (r) => r.longitude.toFixed(4) },
          { label: 'Altitude ft', key: 'altitude', num: true, render: (r) => fmt(r.altitude) },
          { label: 'Timezone', key: 'timezone', cls: 'nowrap', sort: (r) => +r.timezone || 0 },
          { label: 'DST', key: 'dst' },
          { label: 'Tz database', key: 'tz', cls: 'muted nowrap' },
          { label: 'Type', key: 'type', cls: 'muted' },
          { label: 'Source', key: 'source', cls: 'muted' },
          { label: 'OpenFlights ID', key: 'id', num: true },
        ],
      });
    }
  } catch (e) {
    if (state.exploreKey === key) { state.exploreKey = null; host.innerHTML = errorHTML('Could not load the list', e.message); }
  }
}

// --------------------------------------------------------------- one hop

const HOP_EXAMPLES = [['SFO', 'JFK'], ['SJC', 'BOS'], ['LAX', 'LHR'], ['SEA', 'MIA'], ['SFO', 'DXB']];
const hopSrc = $('#hopSrc'); const hopDst = $('#hopDst');
autocomplete(hopSrc, { type: () => 'airport', onPick: (it) => { hopSrc.value = it.code; hopDst.focus(); } });
autocomplete(hopDst, { type: () => 'airport', onPick: (it) => { hopDst.value = it.code; } });
$('#hopChips').innerHTML = '<span class="chips-label">Try</span>' +
  HOP_EXAMPLES.map(([s, d]) => `<button type="button" class="chip" data-s="${s}" data-d="${d}">${s} → ${d}</button>`).join('');
$('#hopChips').addEventListener('click', (e) => {
  const b = e.target.closest('.chip');
  if (b) go(`#/onehop/${b.dataset.s}/${b.dataset.d}`);
});
$('#hopSwap').addEventListener('click', () => { [hopSrc.value, hopDst.value] = [hopDst.value, hopSrc.value]; });
$('#hopForm').addEventListener('submit', async (e) => {
  e.preventDefault();
  const [s, d] = await Promise.all([resolveQuery(hopSrc.value, 'airport'), resolveQuery(hopDst.value, 'airport')].map((p) => p.catch(() => null)));
  if (!s || !d) { toast('Enter two airports, for example SFO and JFK.'); return; }
  go(`#/onehop/${s.code}/${d.code}`);
});

async function showOneHop(args) {
  const [s, d] = [(args[0] || '').toUpperCase(), (args[1] || '').toUpperCase()];
  if (!s || !d) return;
  hopSrc.value = s; hopDst.value = d;
  const key = `${s}-${d}`;
  if (state.hopKey === key) return;
  state.hopKey = key;
  const out = $('#hopResult');
  out.innerHTML = loadingHTML;
  try {
    const data = await api(`/api/onehop?src=${enc(s)}&dst=${enc(d)}`);
    if (state.hopKey === key) renderHop(data);
  } catch (e) {
    if (state.hopKey === key) { state.hopKey = null; out.innerHTML = errorHTML('No route search possible', e.message); }
  }
}

function renderHop(d) {
  const out = $('#hopResult');
  const S = d.source; const D = d.dest;
  const best = d.pairs[0];
  const directNames = [...new Set(d.direct.map((r) => r.airline))];
  out.innerHTML = `
    <div class="card route-banner fade-up">
      <div class="route-end"><h2>${esc(S.iata)}</h2><p>${esc(S.city)}</p></div>
      <div class="route-line"><svg viewBox="0 0 24 24" width="22" height="22"><path fill="currentColor" d="M21 16v-2l-8-5V3.5a1.5 1.5 0 0 0-3 0V9l-8 5v2l8-2.5V19l-2 1.5V22l3.5-1 3.5 1v-1.5L13 19v-5.5z"/></svg></div>
      <div class="route-end"><h2>${esc(D.iata)}</h2><p>${esc(D.city)}</p></div>
    </div>
    <div class="metrics fade-up">
      <div class="card metric"><div class="metric-label">Route pairs found</div><div class="metric-value">${fmt(d.totalPairs)}</div><div class="metric-sub">Both legs nonstop</div></div>
      <div class="card metric"><div class="metric-label">Connecting airports</div><div class="metric-value">${fmt(d.hubs.length)}</div><div class="metric-sub">${d.hubs[0] ? `Most routes via ${esc(d.hubs[0].iata)}` : 'No connections'}</div></div>
      <div class="card metric"><div class="metric-label">Shortest one‑hop</div><div class="metric-value">${best ? `${mi(best.total)} <small>mi</small>` : '—'}</div><div class="metric-sub">${best ? `via ${esc(best.via)} · +${(100 * (best.total / d.directMiles - 1)).toFixed(1)}% vs. straight line` : ''}</div></div>
      <div class="card metric"><div class="metric-label">Nonstop distance</div><div class="metric-value">${mi(d.directMiles)} <small>mi</small></div><div class="metric-sub">${directNames.length ? `Flown nonstop by ${esc(directNames.slice(0, 4).join(', '))}${directNames.length > 4 ? '…' : ''}` : 'No nonstop route in the data'}</div></div>
    </div>
    <div class="card map-card fade-up" style="margin-bottom:22px"><div class="map" id="hopMap"></div><div class="map-legend">Top 5 connecting airports by number of routes</div></div>
    ${d.hubs.length ? `<div class="hubs fade-up">${d.hubs.slice(0, 5).map((h, i) => `
      <div class="card hub" data-via="${esc(h.iata)}" title="Show the airlines via ${esc(h.iata)}">
        <div class="hub-rank">${i + 1}</div>
        <h4>${esc(h.iata)}</h4><p>${esc(h.city)}, ${esc(h.country)}</p>
        <div class="hub-stats"><b>${fmt(h.routes)}</b> routes · ${fmt(h.pairs)} pairs<br>${mi(h.miles)} mi total</div>
      </div>`).join('')}</div>` : ''}
    <div id="hopTable"></div>`;
  drawHopMap($('#hopMap'), d);

  if (!d.pairs.length) {
    $('#hopTable').innerHTML = errorHTML('No one‑hop connections', `No pair of nonstop routes links ${S.iata} to ${D.iata} through a single airport.`);
    return;
  }
  // Every pair through the same airport X has the same leg miles, so show one
  // row per X (already in total-miles order) and expand it to list the airlines.
  const groups = []; const byVia = new Map();
  for (const p of d.pairs) {
    let g = byVia.get(p.via);
    if (!g) {
      g = { via: p.via, viaCity: p.viaCity, leg1: p.leg1, leg2: p.leg2, total: p.total,
        detour: 100 * (p.total / d.directMiles - 1), pairs: [], a1: new Map(), a2: new Map() };
      byVia.set(p.via, g); groups.push(g);
    }
    g.pairs.push(p);
    g.a1.set(p.airline1, p.airline1Name);
    g.a2.set(p.airline2, p.airline2Name);
  }
  groups.forEach((g, i) => {
    g.rank = i + 1;
    g.count = g.pairs.length;
    g.airlines = [...g.a1, ...g.a2].map(([c, n]) => `${c} ${n}`).join(' ');
  });
  // Every airline on a leg flies the same two airports, so the same miles: list them A-Z.
  const airlineList = (m) => [...m].sort((x, y) => String(x[1]).localeCompare(String(y[1])))
    .map(([c, n]) => `<li>${pill(c)}<span>${esc(n)}</span></li>`).join('');
  const table = dataTable($('#hopTable'), {
    title: 'Connections, shortest first',
    subtitle: `One row per connecting airport X, ordered by total great‑circle air miles of ${esc(S.iata)} → X plus X → ${esc(D.iata)}. Click a row to see its airlines.${d.truncated ? ` Showing the first ${fmt(d.pairs.length)} of ${fmt(d.totalPairs)} pairs.` : ''}`,
    rows: groups, pageSize: 25,
    filterKeys: ['via', 'viaCity', 'airlines'],
    csvUrl: `/api/onehop?src=${enc(S.iata)}&dst=${enc(D.iata)}&format=csv`,
    columns: [
      { label: '#', key: 'rank', cls: 'rank', num: true },
      { label: 'Via', key: 'viaCity', render: (r) => `${pill(r.via)} <span class="via-city">${esc(r.viaCity)}</span>` },
      { label: 'Airlines', key: 'count', num: true, render: (r) => `<span class="muted">${fmt(r.a1.size)} → ${fmt(r.a2.size)} · </span>${fmt(r.count)} pair${r.count === 1 ? '' : 's'}` },
      { label: 'Leg 1 mi', key: 'leg1', num: true, render: (r) => mi(r.leg1) },
      { label: 'Leg 2 mi', key: 'leg2', num: true, render: (r) => mi(r.leg2) },
      { label: 'Total mi', key: 'total', num: true, render: (r) => `<b>${mi(r.total)}</b>` },
      { label: 'Detour', key: 'detour', num: true, render: (r) => `<span class="muted">+${r.detour.toFixed(1)}%</span>` },
    ],
    detail: (g) => `
      <div class="legs">
        <div class="leg"><h5>Leg 1 · ${esc(S.iata)} → ${esc(g.via)}</h5><p>${mi(g.leg1)} mi · ${fmt(g.a1.size)} airline${g.a1.size === 1 ? '' : 's'}</p><ul>${airlineList(g.a1)}</ul></div>
        <div class="leg"><h5>Leg 2 · ${esc(g.via)} → ${esc(D.iata)}</h5><p>${mi(g.leg2)} mi · ${fmt(g.a2.size)} airline${g.a2.size === 1 ? '' : 's'}</p><ul>${airlineList(g.a2)}</ul></div>
      </div>
      <p class="legs-note">${g.count === g.a1.size * g.a2.size
        ? `Any leg‑1 airline connects with any leg‑2 airline: ${fmt(g.a1.size)} × ${fmt(g.a2.size)} = ${fmt(g.count)} route pairs, each ${mi(g.total)} mi.`
        : `${fmt(g.count)} route pairs, each ${mi(g.total)} mi.`}
        Airlines on the same leg fly the same distance, so they are listed alphabetically.</p>`,
    footnote: 'Connections are ordered by total air miles (leg 1 + leg 2), shortest first. Every airline on a leg flies between the same two airports, so it covers the same miles; inside a connection the airlines are listed alphabetically.',
  });
  $$('.hub', out).forEach((el) => el.addEventListener('click', () => table.reveal((g) => g.via === el.dataset.via)));
}

// ------------------------------------------------------------------ code

const CPP_KW = new Set(('alignas alignof auto bool break case catch char class const constexpr const_cast continue decltype default delete do double ' +
  'dynamic_cast else enum explicit extern false float for friend goto if inline int long mutable namespace new noexcept nullptr operator ' +
  'private protected public reinterpret_cast return short signed sizeof static static_assert static_cast struct switch template this ' +
  'thread_local throw true try typedef typename union unsigned using virtual void volatile while').split(' '));
const CPP_TYPES = new Set(('std string vector map unordered_map unordered_set set pair shared_ptr unique_ptr weak_ptr size_t uintptr_t function thread ' +
  'mutex condition_variable queue ostringstream istringstream ifstream ofstream error_code lock_guard unique_lock socklen_t ssize_t').split(' '));

function highlightCpp(src) {
  const re = /(\/\/[^\n]*|\/\*[\s\S]*?\*\/)|("(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')|(^[ \t]*#[ \t]*\w+)|\b(\d[\d.]*[a-zA-Z]*)\b|([A-Za-z_]\w*)(?=\s*\()|([A-Za-z_]\w*)/gm;
  let out = ''; let last = 0; let m;
  while ((m = re.exec(src))) {
    out += esc(src.slice(last, m.index));
    let cls = null;
    if (m[1]) cls = 'tk-com';
    else if (m[2]) cls = 'tk-str';
    else if (m[3]) cls = 'tk-pre';
    else if (m[4]) cls = 'tk-num';
    else {
      const w = m[5] || m[6];
      if (CPP_KW.has(w)) cls = 'tk-kw';
      else if (CPP_TYPES.has(w) || (/^[A-Z][a-z]\w*$/.test(w))) cls = 'tk-type';
      else if (m[5]) cls = 'tk-fn';
    }
    out += cls ? `<span class="${cls}">${esc(m[0])}</span>` : esc(m[0]);
    last = re.lastIndex;
  }
  return out + esc(src.slice(last));
}

async function showCode(args) {
  try {
    if (!state.code) {
      state.code = await api('/api/code');
      $('#codeFiles').innerHTML = state.code.files.map((f) =>
        `<button type="button" class="code-file" data-name="${esc(f.name)}"><span>${esc(f.name)}</span><small>${fmt(f.lines)}</small></button>`).join('') +
        `<div class="code-total">${state.code.files.length} files · ${fmt(state.code.totalLines)} lines of C++</div>`;
      $('#codeLead').textContent = `${state.code.files.length} files and ${fmt(state.code.totalLines)} lines of C++17, generated through conversation with an AI tool.`;
      $('#codeFiles').addEventListener('click', (e) => {
        const b = e.target.closest('.code-file');
        if (b) go(`#/code/${enc(b.dataset.name)}`);
      });
    }
    const name = args[0] || state.code.files[0]?.name;
    if (!name || state.codeName === name) return;
    state.codeName = name;
    $$('.code-file').forEach((b) => b.classList.toggle('active', b.dataset.name === name));
    let text = state.codeCache[name];
    if (text === undefined) {
      const res = await fetch(`/api/code/file?name=${enc(name)}`);
      if (!res.ok) throw new Error(`No source file named ${name}`);
      text = state.codeCache[name] = await res.text();
    }
    if (state.codeName !== name) return;
    const lines = text.replace(/\n$/, '').split('\n').length;
    $('#codeName').textContent = name;
    $('#codeMeta').textContent = `${fmt(lines)} lines · ${(text.length / 1024).toFixed(1)} KB`;
    $('#codeGutter').textContent = Array.from({ length: lines }, (_, i) => i + 1).join('\n');
    $('#codeBody').innerHTML = highlightCpp(text.replace(/\n$/, ''));
    $('#codeScroll').scrollTop = 0;
  } catch (e) {
    state.codeName = null;
    toast(e.message);
  }
}

// ----------------------------------------------------------------- about

async function showAbout() {
  if (state.id) return;
  try {
    const d = await api('/api/id');
    state.id = d;
    $('#studentName').textContent = d.name;
    $('#studentId').textContent = d.studentId;
    $('#studentCourse').textContent = `${d.course} · ${d.school}`;
    $('#avatarInitials').textContent = d.name.split(/\s+/).filter(Boolean).map((w) => w[0]).slice(0, 2).join('').toUpperCase();
    const img = $('#avatarImg');
    img.onload = () => { img.hidden = false; $('#avatarInitials').hidden = true; };
    img.alt = d.name;
    img.src = 'me.jpg';
  } catch (e) {
    toast(e.message);
  }
}

// --------------------------------------------------------------- palette

const PAGES_LIST = [
  { kind: 'page', hash: '#/', title: 'Overview', sub: 'Home, stats and busiest airports' },
  { kind: 'page', hash: '#/explore', title: 'Explore', sub: 'Look up an airline or airport' },
  { kind: 'page', hash: '#/explore/airline', title: 'All airlines', sub: 'Ordered by IATA code or by routes' },
  { kind: 'page', hash: '#/explore/airport', title: 'All airports', sub: 'Ordered by IATA code or by routes' },
  { kind: 'page', hash: '#/onehop', title: 'One‑Hop', sub: 'Connections between two airports' },
  { kind: 'page', hash: '#/code', title: 'Code', sub: 'View the C++ source' },
  { kind: 'page', hash: '#/about', title: 'About', sub: 'Student ID and data structures' },
];
const palette = $('#palette'); const pInput = $('#paletteInput'); const pResults = $('#paletteResults');
let pItems = []; let pIdx = 0; let pSeq = 0;

function paletteRender(groups) {
  pItems = renderGroups(pResults, groups);
  pIdx = 0;
  $$('.ac-item', pResults).forEach((el, i) => el.classList.toggle('active', i === pIdx));
}
function paletteOpen() {
  palette.hidden = false;
  pInput.value = '';
  paletteRender([['Jump to', PAGES_LIST]]);
  setTimeout(() => pInput.focus(), 10);
}
function paletteClose() { palette.hidden = true; }
function palettePick(it) {
  if (!it) return;
  paletteClose();
  go(it.kind === 'page' ? it.hash : `#/explore/${it.kind}/${enc(it.code)}`);
}
pInput.addEventListener('input', debounce(async () => {
  const q = pInput.value.trim();
  const pages = PAGES_LIST.filter((p) => !q || p.title.toLowerCase().includes(q.toLowerCase()));
  if (!q) { paletteRender([['Jump to', pages]]); return; }
  const my = ++pSeq;
  const data = await api(`/api/search?q=${enc(q)}`).catch(() => ({ airports: [], airlines: [] }));
  if (my !== pSeq) return;
  const groups = searchItems(data);
  if (pages.length) groups.push(['Pages', pages]);
  if (!groups.length) { pItems = []; pResults.innerHTML = '<div class="ac-empty">No matches.</div>'; return; }
  paletteRender(groups);
}, 110));
pInput.addEventListener('keydown', (e) => {
  if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
    e.preventDefault();
    pIdx = Math.max(0, Math.min(pItems.length - 1, pIdx + (e.key === 'ArrowDown' ? 1 : -1)));
    $$('.ac-item', pResults).forEach((el, i) => el.classList.toggle('active', i === pIdx));
    $('.ac-item.active', pResults)?.scrollIntoView({ block: 'nearest' });
  } else if (e.key === 'Enter') {
    e.preventDefault();
    palettePick(pItems[pIdx]);
  }
});
pResults.addEventListener('click', (e) => { const el = e.target.closest('.ac-item'); if (el) palettePick(pItems[+el.dataset.i]); });
palette.addEventListener('click', (e) => { if (e.target.hasAttribute('data-close')) paletteClose(); });
$('#openPalette').addEventListener('click', paletteOpen);
document.addEventListener('keydown', (e) => {
  const typing = /INPUT|TEXTAREA/.test(document.activeElement?.tagName);
  if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'k') { e.preventDefault(); palette.hidden ? paletteOpen() : paletteClose(); }
  else if (e.key === '/' && !typing && palette.hidden) { e.preventDefault(); paletteOpen(); }
  else if (e.key === 'Escape' && !palette.hidden) paletteClose();
});

// ---------------------------------------------------------------- router

const PAGES = { home: showHome, explore: showExplore, onehop: showOneHop, code: showCode, about: showAbout };
const TITLES = { home: 'OpenFlights — Air Travel Database', explore: 'Explore · OpenFlights', onehop: 'One‑Hop · OpenFlights', code: 'Code · OpenFlights', about: 'About · OpenFlights' };
let currentPage = null;

function route() {
  const parts = location.hash.replace(/^#\/?/, '').split('/').filter(Boolean).map(decodeURIComponent);
  // The old Reports page now lives inside Explore.
  if (parts[0] === 'reports') { location.replace(`#/explore/${parts[1] === 'airports' ? 'airport' : 'airline'}`); return; }
  const page = PAGES[parts[0]] ? parts[0] : 'home';
  if (page !== currentPage) {
    $$('.page').forEach((p) => p.classList.toggle('active', p.dataset.page === page));
    $$('[data-nav]').forEach((a) => a.classList.toggle('active', a.dataset.nav === page));
    window.scrollTo(0, 0);
    currentPage = page;
    document.title = TITLES[page];
  }
  hero.setActive(page === 'home');
  PAGES[page](parts.slice(1));
  // Leaflet needs a size recalculation when its page becomes visible again.
  setTimeout(() => Object.values(state.maps).forEach((m) => m.invalidateSize()), 50);
}

const revealObserver = new IntersectionObserver((entries) => {
  entries.forEach((e) => { if (e.isIntersecting) { e.target.classList.add('in'); revealObserver.unobserve(e.target); } });
}, { threshold: 0.12, rootMargin: '0px 0px -40px 0px' });
$$('.reveal').forEach((el) => revealObserver.observe(el));

window.addEventListener('hashchange', route);
setExploreKind('airline', false);
route();
