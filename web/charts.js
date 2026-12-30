/* ---- Dashboard, Sky plot, Satellites, History, Stability, Position, X-Y plot; rules and figures as in ../gui/charts-*.c ---- */
Object.assign(paths, {
  dashboard: 'M4 4h7v9H4zM14 4h6v5h-6zM14 12h6v8h-6zM4 16h7v4H4z', stability: 'M4 4v16h16M7 6c3 0 3 9 7 10l5 .5',
  xy: 'M4 4v16h16M8 15.5a.7.7 0 1 0 .01 0M11 10.5a.7.7 0 1 0 .01 0M14.5 13a.7.7 0 1 0 .01 0M18 6.5a.7.7 0 1 0 .01 0', enlarge: 'M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5' });
const chRanges = [[300, '5 minutes', '5m'], [900, '15 minutes', '15m'], [3600, '1 hour', '1h'], [21600, '6 hours', '6h'], [86400, '24 hours', '24h'], [604800, '7 days', '7d'], [2592000, '30 days', '30d'],
  [7776000, '90 days', '90d'], [31536000, '1 year', '1y'], [157680000, '5 years', '5y']];
const chRange = () => chRanges.find(r => String(r[0]) === keep.get('range')) || chRanges[2];
const chRad = Math.PI / 180, chSay = (e, t, bad) => { put(e, t); e.classList.toggle('bad', !!bad); };
const chNo = 'No answer from the service.', chNow = () => Math.floor(Date.parse(live.status.time_utc) / 1000) || 0;

/* The last answer while it is younger than ms; two that ask at once wait for the same one. */
const chGot = {};
function chGet(what, ms) {
  const c = chGot[what] || (chGot[what] = { at: 0, p: null, j: null });
  if (!c.p || (!c.way && Date.now() - c.at > ms)) {
    c.at = Date.now(); c.way = true;
    c.p = api(what).then(j => { c.text = j.http === 200 ? '' : j.text || 'Error ' + j.http; if (j.http === 200) c.j = j; return c.j; }, () => c.j).finally(() => { c.way = false; });
  }
  return c.p;
}
const chOld = what => { delete chGot[what]; };
async function chPost(what, body, say) {
  try { const j = await api(what, body); chSay(say, j.text || (j.ok ? 'Done.' : 'It did not work.'), !j.ok); return j; }
  catch (e) { chSay(say, chNo, true); return { ok: false }; }
}
async function chSave(url, say) {                    /* a file of the service, saved by the browser */
  chSay(say, 'Working...');
  try {
    const r = await fetch('api/v1/' + url, { cache: 'no-store' });
    if (r.status === 401) { leave(); return; }
    if (!r.ok) { const j = await r.json().catch(() => ({})); chSay(say, j.text || 'Error ' + r.status, true); return; }
    const a = el('a'), name = /filename="([^"]+)"/.exec(r.headers.get('Content-Disposition') || '');
    a.href = URL.createObjectURL(await r.blob()); a.download = name ? name[1] : 'lbe-mini-gpsdo-control.csv';
    document.body.append(a); a.click(); a.remove(); setTimeout(() => URL.revokeObjectURL(a.href), 60000);
    chSay(say, 'Saved as ' + a.download);
  } catch (e) { chSay(say, chNo, true); }
}

/* ---- The mask and the reference: kept by the service for all browsers ---- */
/* "10, 90-180:35": a number applies all round, FROM-TO:ELEVATION clockwise, also through north; the higher one wins. null = not clear. */
function chMaskParse(text) {
  const m = new Array(360).fill(0);
  for (const t of text.split(/[,;]/).map(q => q.trim()).filter(q => q)) {
    const s = /^(\d+)\s*-\s*(\d+)\s*:\s*(\d+)$/.exec(t), from = s ? +s[1] : 0, to = s ? +s[2] : 359, e = s ? +s[3] : /^\d+$/.test(t) ? +t : 99;
    if (from > 360 || to > 360 || e > 89) return null;
    let n = (to - from + 360) % 360;
    if (!n && to !== from) n = 359;
    for (let i = 0; i <= n; i++) { const a = (from + i) % 360; m[a] = Math.max(m[a], e); }
  }
  return m;
}
function chRefParse(text) {                           /* null = not clear, false = none */
  if (!text.trim()) return false;
  const t = text.split(','), v = t.map(Number);
  return t.length === 2 && t.every(q => q.trim()) && Math.abs(v[0]) <= 89.9 && Math.abs(v[1]) <= 180 ? { lat: v[0], lon: v[1] } : null;
}
const chMaskHint = 'e.g.  10, 90-180:35   means 10 degrees all round, and 35 from east to south', chRefHint = 'Optional: your known latitude, longitude. Empty compares each fix with the average.';
const chField = {
  mask: { box: 'chmask', note: 'chmasknote', parse: chMaskParse, hint: chMaskHint, bad: 'Not understood yet. Examples:  10   or   10, 90-180:35, 300-20:25', v: chMaskParse(''), busy: false, timer: 0 },
  reference: { box: 'chref', note: 'chrefnote', parse: chRefParse, hint: chRefHint, bad: 'Not understood yet. Type latitude, longitude, for example  51.47790, -0.00147', v: false, busy: false, timer: 0 } };
function chTyped(key, now) {
  const f = chField[key], text = $(f.box).value, v = f.parse(text);
  clearTimeout(f.timer);
  f.busy = true;                                      /* until it is saved: a poll must not put the old one back */
  chSay($(f.note), v === null ? f.bad : f.hint);
  if (v === null) return;
  f.v = v;
  draw[page]();
  f.timer = setTimeout(async () => {
    let j;
    try { j = await api('prefs', { [key]: text }); } catch (e) { j = { ok: false, text: chNo }; }
    if ($(f.box).value !== text) return;
    chOld('prefs');
    f.busy = false;
    f.failed = !j.ok;
    chSay($(f.note), j.ok ? f.hint : 'Not saved: ' + j.text, !j.ok);
  }, now ? 0 : 800);
}
function chPrefs() {
  return Promise.all([chGet('prefs', 30000), chGet('settings', 30000)]).then(([p, s]) => {
    if (!p) return;
    for (const key in chField) {
      const f = chField[key], box = $(f.box), shut = !!s && !s.editable;
      box.disabled = shut;
      if (shut) chSay($(f.note), 'Cannot be changed here: ' + (s.why || 'the settings of the service are locked.'));
      else if (f.shut || !$(f.note).textContent) chSay($(f.note), f.hint);
      f.shut = shut;
      if (f.busy || f.failed || document.activeElement === box) continue;
      if (box.value !== (p[key] || '')) box.value = p[key] || '';
      f.v = f.parse(box.value) || (key === 'mask' ? chMaskParse('') : false);
    }
  });
}
for (const key in chField) {
  $(chField[key].box).addEventListener('input', () => { chField[key].failed = false; chTyped(key); });
  $(chField[key].box).addEventListener('keydown', e => { if (e.key === 'Enter') { e.preventDefault(); chTyped(key, true); } });
}

/* ---- Keys beside and above the charts ---- */
const chDot = (cls, colour, text) => { const i = el('i', cls); i.style.setProperty('--c', colour); return el('span', '', i, text); };
const chSquare = (colour, text) => { const i = el('i'); i.style.background = colour; return el('span', '', i, text); };
const chBands = ['no signal', 'under 25', '25 to 34', '35 to 41', '42 and over'], chBand = c => c <= 0 ? 0 : c < 25 ? 1 : c < 35 ? 2 : c < 42 ? 3 : 4;
/* Red for weak through yellow to green for strong, as antenna survey instruments show it. */
function chHeat(c) {
  const cvd = document.documentElement.dataset.cvd;    /* dark blue to yellow then: its brightness alone says it */
  const s = cvd ? [[0, 0, 34, 78], [12.5, 62, 77, 107], [25, 124, 123, 120], [37.5, 188, 175, 111], [50, 254, 232, 56]]
    : [[0, 110, 0, 0], [14, 215, 25, 25], [23, 250, 115, 0], [32, 250, 225, 0], [40, 150, 220, 0], [50, 0, 175, 60]];
  if (c >= 50) return cvd ? 'rgb(254,232,56)' : 'rgb(0,175,60)';
  let i = 0;
  while (c > s[i + 1][0]) i++;
  const f = Math.max(0, c - s[i][0]) / (s[i + 1][0] - s[i][0]);
  return 'rgb(' + [1, 2, 3].map(k => Math.round(s[i][k] + f * (s[i + 1][k] - s[i][k]))) + ')';
}

/* ---- Sky ---- */
const chSatText = s => (nets[s.system] || 'Other') + ' ' + s.id + '\n' + (s.cno ? s.cno + ' dBHz' : 'no signal') + (s.used ? ', used' : '') + '\nelevation ' + s.el + '\u00b0, azimuth ' + s.az + '\u00b0';
/* o: small; map (GET skymap) with trails, heat, estimate; mask; key: the box for the key */
function chSky(id, o) {
  const g = canvas(id), x = g.x, small = o.small, R = Math.max(20, Math.min(g.w, g.h) / 2 - 22), cx = g.w / 2, cy = g.h / 2, map = o.map, mask = o.mask && o.mask.some(q => q) ? o.mask : null, points = [];
  const at = (e, a) => { const r = R * (90 - e) / 90; return [cx + r * Math.sin(a * chRad), cy - r * Math.cos(a * chRad)]; }, ring = r => { x.beginPath(); x.arc(cx, cy, r, 0, 7); };
  const heat = o.heat && map, estimate = o.estimate && map, trails = o.trails && map && !heat;
  if (mask) {                                         /* between the horizon and the mask */
    x.beginPath();
    for (let a = 0; a <= 360; a++) x.lineTo(...at(0, a));
    for (let a = 360; a >= 0; a--) x.lineTo(...at(mask[a % 360], a));
    x.fillStyle = css('--ch-shade'); x.fill();
  }
  if (heat) map.cells.mean.forEach((row, i) => row.forEach((v, k) => {
    if (v === null) return;
    const da = map.cells.az_step, de = map.cells.el_step;
    x.beginPath();
    for (let n = 0; n <= 5; n++) x.lineTo(...at(de * k, da * (i + n / 5)));
    for (let n = 5; n >= 0; n--) x.lineTo(...at(de * k + de, da * (i + n / 5)));
    x.fillStyle = chHeat(v); x.fill();
  }));
  x.strokeStyle = css('--line'); x.lineWidth = 1;
  for (const e of [0, 30, 60]) { ring(R * (90 - e) / 90); x.stroke(); }
  x.beginPath(); x.moveTo(cx - R, cy); x.lineTo(cx + R, cy); x.moveTo(cx, cy - R); x.lineTo(cx, cy + R); x.stroke();
  x.fillStyle = css('--dim'); x.textBaseline = 'alphabetic'; x.textAlign = 'left';
  for (const e of [0, 30, 60]) x.fillText(e + '\u00b0', cx + 4, cy - R * (90 - e) / 90 + 13);
  x.textAlign = 'center'; x.textBaseline = 'middle';
  [['N', 0, -1], ['E', 1, 0], ['S', 0, 1], ['W', -1, 0]].forEach(q => x.fillText(q[0], cx + q[1] * (R + 13), cy + q[2] * (R + 13)));
  if (mask) {
    x.beginPath();
    for (let a = 0; a < 360; a++) if (mask[a] || mask[(a + 1) % 360]) { x.moveTo(...at(mask[a], a)); x.lineTo(...at(mask[(a + 1) % 360], a + 1)); }
    x.strokeStyle = css('--ch-edge'); x.lineWidth = 1.5; x.stroke();
  }
  if (trails) {
    const c = chBands.map((q, i) => css('--ch-s' + i));
    x.lineCap = 'round';
    for (const t of map.trails) t.points.forEach((p, i) => {
      if (!i || p[3]) return;
      const b = chBand(p[2]), q = t.points[i - 1];
      x.strokeStyle = c[b]; x.lineWidth = b ? small ? 2 : 3 : 1;
      x.beginPath(); x.moveTo(...at(q[1], q[0])); x.lineTo(...at(p[1], p[0])); x.stroke();
    });
  }
  if (estimate) {
    x.beginPath();
    map.skyline.forEach((e, a) => {
      if (e < 0) return;
      for (let k = 0; k <= 10; k++) x[k ? 'lineTo' : 'moveTo'](...at(e, 10 * a + k));
      const n = map.skyline[(a + 1) % 36];
      if (n >= 0) x.lineTo(...at(n, 10 * a + 10));
    });
    x.strokeStyle = css('--text'); x.lineWidth = 2; x.stroke();
  }
  const total = {}, used = {}, r = small ? 10 : 13;
  let behind = 0, behindUsed = 0;
  for (const s of live.sky.slice().sort((a, b) => a.used - b.used)) {
    if (s.el < 0 || (!s.el && !s.az)) continue;
    const [px, py] = at(s.el, s.az), c = netColour(s.system), k = nets[s.system] ? s.system : '?';
    total[k] = (total[k] || 0) + 1; used[k] = (used[k] || 0) + s.used;
    x.beginPath(); x.arc(px, py, r, 0, 7); x.fillStyle = s.used ? c : css('--card'); x.fill();
    if (!s.used && s.cno) { x.globalAlpha = .3; x.fillStyle = c; x.fill(); x.globalAlpha = 1; }
    x.strokeStyle = c; x.lineWidth = !s.used && s.cno ? 2.5 : 1; x.stroke();
    if (mask && s.el < mask[s.az % 360]) { behind++; behindUsed += s.used; x.beginPath(); x.arc(px, py, r + 4, 0, 7); x.setLineDash([2, 3]); x.lineWidth = 1.5; x.strokeStyle = css('--text'); x.stroke(); x.setLineDash([]); }
    x.fillStyle = s.used ? css('--card') : s.cno ? css('--text') : css('--dim'); x.font = font(small ? 9 : 11, '600'); x.fillText(s.system + s.id, px, py + .5);
    points.push({ x: px, y: py, text: chSatText(s) });
  }
  charts[id] = { points, at: (mx, my) => {
    let best = '', d = 18;
    for (const p of points) { const e = Math.hypot(p.x - mx, p.y - my); if (e < d) { d = e; best = p.text; } }
    const e = 90 - Math.hypot(mx - cx, my - cy) / R * 90, a = (Math.atan2(mx - cx, cy - my) / chRad + 360) % 360, v = !best && heat && e >= 0 ? map.cells.mean[Math.floor(a / 10) % 36][Math.min(17, Math.floor(e / 5))] : null;
    return v === null ? best : 'azimuth ' + Math.floor(a / 10) % 36 * 10 + ' to ' + (Math.floor(a / 10) % 36 * 10 + 10) + '\u00b0, elevation ' + Math.floor(e / 5) * 5 + ' to ' + Math.min(90, Math.floor(e / 5) * 5 + 5) + '\u00b0\naverage signal ' + v + ' dBHz';
  } };
  if (!o.key) return;
  const list = Object.keys(total), key = [];
  Object.keys(nets).concat('?').filter(k => list.length ? total[k] : 'GREB'.includes(k)).forEach(k => key.push(chDot('used', netColour(k), (k === '?' ? '' : k + '  ') + (nets[k] || 'Other') + (list.length ? ': ' + used[k] + ' of ' + total[k] + ' used' : ''))));
  key.push(el('b', '', 'Satellites'), chDot('used', css('--off'), 'solid: used in fix'), chDot('tracked', css('--off'), 'ringed: tracked'), chDot('', css('--off'), 'outline: no signal'));
  if (heat) {
    const n = el('div', 'ch-nums'), s = el('span', '', el('i', 'scale'), n);
    ['50', '40', '30', '20', '10', '0 (none)'].forEach(t => n.append(el('div', '', t)));
    key.push(el('b', '', 'Average signal, dBHz'), s);
  } else if (trails) key.push(el('b', '', 'Trail: signal, dBHz'), ...[4, 3, 2, 1, 0].map(b => chDot('line', css('--ch-s' + b), chBands[b])));
  if (mask) key.push(el('b', '', 'Shaded: below your mask'), ...(list.length ? [el('span', '', 'Dotted ring: ' + behind + ' behind, ' + behindUsed + ' used')] : []));
  if (estimate) key.push(el('b', '', map.open_pct === null ? 'Open sky: not enough data' : 'Open sky: about ' + map.open_pct.toFixed(0) + ' %'), el('span', '', map.directions + ' of 36 directions judged'), chDot('line', css('--text'), 'Line: estimated skyline'));
  if (!list.length) key.push(el('b', '', live.status.device.connected === false ? 'No device' : 'Waiting for satellite data'));
  $(o.key).replaceChildren(...key);
}
function sky(id) { chSky(id, { small: true }); }     /* Home's */
const chSkyNow = () => ({ trails: keep.get('ch-trails') !== 'off', heat: keep.get('ch-heat') === 'on', estimate: keep.get('ch-estimate') === 'on', mask: chField.mask.v, map: chGot.skymap && chGot.skymap.j });
draw.sky = () => {
  const s = chSkyNow(), show = () => { if (page === 'sky' && live) chSky('skyplot', Object.assign(chSkyNow(), { key: 'skykey' })); };
  $('chtrails').checked = s.trails; $('chheat').checked = s.heat; $('chestimate').checked = s.estimate;
  $('chtrails').disabled = s.heat; $('chtrails').parentNode.title = s.heat ? 'The heat map is shown instead of the trails.' : '';
  show();
  chPrefs().then(show);
  if (s.trails || s.heat || s.estimate) chGet('skymap', 30000).then(show);
};
['trails', 'heat', 'estimate'].forEach(k => { $('ch' + k).onchange = e => { keep.set('ch-' + k, e.target.checked ? 'on' : 'off'); draw.sky(); }; });
$('chcleartrails').onclick = async () => {
  if (!await sure('Clear trails?', 'The trails and the signal map of the sky plot are cleared for every browser, also the saved ones. This cannot be undone.', 'Clear')) return;
  await chPost('skymap-clear', {}, $('chskysay'));
  chOld('skymap');
  if (page === 'sky') draw.sky();
};

/* ---- Satellites over time, bars ---- */
/* In two or more rows where one would be too narrow to read. */
function chBars(id, byNet, base) {
  const list = (live.status.satellites || []).filter(q => q.cno || q.used), c = $(id), least = 24, rows = Math.max(1, Math.ceil(list.length * least / Math.max(1, c.clientWidth - 40)));
  if (!$('chbig').contains(c)) c.dataset.h = Math.max(base, rows * 125);
  const g = canvas(id), x = g.x, left = 34, right = g.w - 6, each = Math.ceil(list.length / rows), high = g.h / rows, points = [];
  if (!list.length) { x.fillStyle = css('--dim'); x.textAlign = 'center'; x.fillText('Waiting for satellite data', g.w / 2, g.h / 2); charts[id] = null; return; }
  for (let n = 0; n < rows; n++) {
    const top = n * high + 18, bottom = (n + 1) * high - 20, Y = v => bottom - (bottom - top) * Math.min(50, v) / 50;
    x.textBaseline = 'middle'; x.textAlign = 'right'; x.lineWidth = 1;
    for (let v = 0; v <= 50; v += bottom - top < 110 ? 25 : 10) {
      x.strokeStyle = css('--grid'); x.beginPath(); x.moveTo(left, Math.round(Y(v)) + .5); x.lineTo(right, Math.round(Y(v)) + .5); x.stroke();
      x.fillStyle = css('--dim'); x.fillText(v, left - 6, Y(v));
    }
    list.slice(n * each, (n + 1) * each).forEach((q, i) => {
      const slot = (right - left) / each, w = Math.min(26, slot * .7), px = left + slot * (i + .5), y = Y(q.cno), colour = byNet ? netColour(q.system) : css(q.used ? '--ok' : '--off');
      x.beginPath(); x.roundRect(px - w / 2, y, w, bottom - y, [Math.min(4, bottom - y), Math.min(4, bottom - y), 0, 0]);
      x.fillStyle = x.strokeStyle = colour;
      if (q.used) x.fill(); else { x.globalAlpha = .35; x.fill(); x.globalAlpha = 1; x.lineWidth = 1.5; x.stroke(); }
      x.textAlign = 'center'; x.fillStyle = css('--dim'); x.font = font(11); x.fillText(q.cno, px, y - 8);
      x.fillStyle = css('--text'); x.font = font(11, '600'); x.fillText(q.system + q.id, px, bottom + 10);
      x.font = font(12);
      points.push({ a: px - slot / 2, b: px + slot / 2, n, text: (nets[q.system] || 'Other') + ' ' + q.id + '\n' + q.cno + ' dBHz, ' + (q.used ? 'used in fix' : 'tracked') });
    });
  }
  charts[id] = { at: (mx, my) => { const p = points.find(q => mx >= q.a && mx < q.b && q.n === Math.floor(my / high)); return p ? p.text : ''; } };
}
const chLast = (h, name) => { const c = h.columns.indexOf(name), r = h.rows.slice().reverse().find(q => q[c] !== null); return r ? r[c] : null; };
function chVis(id, key, h) {
  const used = chLast(h, 'used'), seen_ = chLast(h, 'seen');
  $(key).replaceChildren(chSquare(css('--c2'), 'Sats active (used)' + (used === null ? '' : ': ' + used.toFixed(0))), chSquare(css('--c1'), 'Sats seen' + (seen_ === null ? '' : ': ' + seen_.toFixed(0))));
  plot(id, h, [['used', '--c2', 'active (used)'], ['seen', '--c1', 'seen']], { zero: true, max: 4 });
  const q = charts[id], x = $(id).getContext('2d'), c = h.columns.indexOf('used');
  if (!q) return;
  x.fillStyle = css('--c2'); x.globalAlpha = .22;       /* the area under the used ones, a piece for each run without a gap */
  let run = [];
  const close = () => { if (run.length > 1) { x.beginPath(); x.moveTo(q.X(run[0][0]), q.Y(0)); run.forEach(r => x.lineTo(q.X(r[0]), q.Y(r[c]))); x.lineTo(q.X(run[run.length - 1][0]), q.Y(0)); x.fill(); } run = []; };
  for (const r of h.rows) { if (r[c] === null || (run.length && r[0] - run[run.length - 1][0] > h.step_s * 2.5)) close(); if (r[c] !== null && q.X(r[0]) >= q.left) run.push(r); }
  close(); x.globalAlpha = 1;
}
const chNets = [['cno_gps', 'G'], ['cno_glonass', 'R'], ['cno_galileo', 'E'], ['cno_beidou', 'B'], ['cno_sbas', 'S'], ['cno_qzss', 'J'], ['cno_other', '?']];
function chSnr(id, key, h) {
  const have = chNets.map(n => [n[0], n[1] === '?' ? '--off' : '--' + n[1], nets[n[1]] || 'Other', n[1], chLast(h, n[0])]).filter(n => n[4] !== null);
  let most = 0;
  for (const n of have) { const c = h.columns.indexOf(n[0]); for (const r of h.rows) most = Math.max(most, r[c] || 0); }
  $(key).replaceChildren(...have.map(n => chSquare(css(n[1]), n[2] + ' ' + n[4].toFixed(0))));
  plot(id, h, have.length ? have : [['cno_gps', '--G', 'GPS']], { zero: true, max: most <= 40 ? 40 : most <= 50 ? 50 : 60, room: 24 });
  const q = charts[id], x = $(id).getContext('2d'), taken = [];
  if (!q) return;
  x.textAlign = 'left'; x.textBaseline = 'middle'; x.font = font(12, '600'); x.fillStyle = css('--text');
  for (const n of have.slice().sort((a, b) => b[4] - a[4])) {   /* each line ends in its letter, moved down past another one */
    let y = q.Y(n[4]);
    for (let k = 0; k < 7; k++) for (const t of taken) if (Math.abs(y - t) < 12) y = t + 12;
    taken.push(y); x.fillText(n[3], q.right + 6, y);
  }
}
draw.sats = () => {
  const st = live.status, list = (st.satellites || []).slice().sort((a, b) => (b.used - a.used) || (b.cno - a.cno)), at = {}, net = keep.get('ch-bynet') === 'on', grey = css('--off');
  $('chbynet').checked = net;
  for (const s of live.sky) at[s.system + s.id] = s;
  put($('satnote'), list.length ? st.gps.satellites_used + ' used, ' + st.gps.satellites_seen + ' with a signal. A filled bar is used in the fix.' : 'Waiting for satellite data');
  $('chbarkey').replaceChildren(chSquare(net ? grey : css('--ok'), 'used in fix'), (() => { const s = chSquare('color-mix(in srgb, ' + grey + ' 35%, transparent)', 'tracked'); s.firstChild.style.border = '1.5px solid ' + grey; return s; })(),
    ...(net ? Object.keys(nets).filter(k => list.some(q => q.system === k)).map(k => chSquare(netColour(k), k + ' ' + nets[k])) : []));
  chBars('chbars', net, 230);
  $('satrows').replaceChildren(...list.map(q => {
    const i = el('i'), s = at[q.system + q.id], tr = el('tr', q.used ? 'used' : '', el('td', '', (nets[q.system] || 'Other') + ' ' + q.id), el('td', '', el('div', 'bar', i)), el('td', '', q.cno),
      el('td', '', q.used ? 'yes' : 'no'), el('td', '', s ? s.el + '\u00b0' : ''), el('td', '', s ? s.az + '\u00b0' : ''));
    i.style.width = Math.max(3, Math.min(100, q.cno / 55 * 100)) + '%';
    tr.style.setProperty('--c', netColour(q.system));
    return tr;
  }));
  chHistory('sats', h => { chVis('chvis', 'chviskey', h); chSnr('chsnr', 'chsnrkey', h); });
};
$('chbynet').onchange = e => { keep.set('ch-bynet', e.target.checked ? 'on' : 'off'); draw.sats(); };

/* ---- The time range, one for all pages ---- */
/* Draws the history of the chosen range on a page, unless another range or page was chosen meanwhile. */
function chHistory(on, show) {
  const secs = chRange()[0];
  history_(secs).then(h => { if (h && live && page === on && secs === chRange()[0]) show(h); }).catch(() => { });
}
function chRangeShow() {
  document.querySelectorAll('.ch-last').forEach(e => put(e, chRange()[1]));
  document.querySelectorAll('.ch-range').forEach(s => { s.value = chRange()[0]; });
}
document.querySelectorAll('.ch-range').forEach(s => {
  s.append(...chRanges.map(r => { const o = el('option', '', r[1]); o.value = r[0]; return o; }));
  s.onchange = () => { keep.set('range', s.value); chRangeShow(); draw[page](); };
});
chRangeShow();
addEventListener('storage', chRangeShow);

draw.history = () => {
  const secs = chRange()[0];
  if (!live.history) put($('histnote'), 'The service keeps no history (history=off).');
  chHistory('history', h => {
    if (live.history) put($('histnote'), h.rows.length ? 'A point is the average of ' + span(h.step_s) + '.' : 'No history yet');
    stateStrip('hstate', h);
    plot('hsig', h, [['best_cno', '--c1', 'best C/N0'], ['mean_cno', '--c2', 'average used']], { min: 10 });
    plot('hsat', h, [['seen', '--c1', 'seen'], ['used', '--c2', 'active (used)']], { zero: true, max: 8 });
    plot('hdrift', h, [['drift_ns_s', '--c1', 'ns/s']], { min: 4 });
  });
  chLog();
};

/* ---- Record log: the command "log" in the service, which goes on while no browser is open ---- */
/* The newest command of a kind; one that runs goes before a later one that has ended. */
const chJob = (list, name) => { const all = list.filter(k => new RegExp('^\\s*(\\S*cli\\s+)?' + name + '(\\s|$)').test(k.command)); return all.find(k => k.running) || all[0]; };
let chLogJob = null, chLogNote = '';
function chLog() {
  return chGet('jobs', chLogJob && chLogJob.running ? 2000 : 10000).then(j => {
    if (!j || page !== 'history') return;
    const q = chLogJob = chJob(j.jobs, 'log') || null, on = q && q.running, size = q && q.file ? Math.ceil(q.file.bytes / 1024) + ' KB' : '';
    put($('chrecord'), on ? 'Stop recording' : 'Record log...');
    $('chrecget').hidden = !q || on || !q.file;
    if (chLogNote) return;
    chSay($('chrecsay'), !q ? '' : on ? 'Recording for ' + spanFull(Math.max(0, chNow() - q.started_utc)) + (size ? ', ' + size : '') + '. It goes on in the service when this page is closed.'
      : q.file ? 'Recording stopped: ' + q.file.name + ', ' + size + '. The service keeps it until 12 newer commands have run or it restarts.' : 'The last recording has no file.');
  });
}
$('chrecord').onclick = async e => {
  const b = e.currentTarget, on = chLogJob && chLogJob.running;
  if (!on && !await sure('Record log?', 'The service writes a row every second until you stop it, 16 MB at most. The file has the position' + (live.position_hidden ? ' columns, but they stay empty.' : ': think of that before you share it.'), 'Record')) return;
  b.disabled = true;
  chLogNote = 'x';
  const j = await chPost(on ? 'stop' : 'run', on ? { job: chLogJob.id } : { command: 'log' }, $('chrecsay'));
  if (j.ok) chLogNote = '';
  for (let i = 0; j.ok && i < 20; i++) {               /* until it has begun or ended */
    chOld('jobs');
    await chLog();
    if (!!(chLogJob && chLogJob.running) !== !!on) break;
    await new Promise(r => setTimeout(r, 250));
  }
  b.disabled = false;
};
$('chrecget').onclick = () => { if (chLogJob) { chLogNote = 'x'; chSave('jobfile?id=' + chLogJob.id, $('chrecsay')); } };

/* ---- Stability ---- */
const chDur = s => s < 120 ? s + ' s' : s < 7200 ? Math.floor((s + 30) / 60) + ' min' : s < 172800 ? (s / 3600).toFixed(1) + ' h' : (s / 86400).toFixed(1) + ' days';
const chTau = t => t < 60 ? t.toFixed(0) + ' s' : t < 3600 ? (t / 60).toFixed(0) + ' min' : t < 86400 ? (t / 3600).toFixed(0) + ' h' : (t / 86400).toFixed(0) + ' d';
const chExp = v => v.toExponential(1).replace(/e([+-])(\d)$/, 'e$10$2');
function chStabRows(s) {
  return s.periods.map(p => {
    if (!p.rows) { const td = el('td', 'dim', 'no history'); td.colSpan = 8; return el('tr', '', el('td', '', p.name), td); }
    return el('tr', '', ...[p.name, chDur(p.recorded_s), p.gps_pct.toFixed(2) + ' %', p.losses, p.longest_loss_s ? chDur(p.longest_loss_s) : 'none', p.holdover_s ? chDur(p.holdover_s) : 'none',
      p.pll_pct.toFixed(2) + ' %', p.unlocks, p.largest_drift_ns_s === null ? '-' : p.largest_drift_ns_s.toFixed(0) + ' ns/s'].map(t => el('td', '', t)));
  });
}
function chNothing(id, text) { const g = canvas(id); g.x.fillStyle = css('--dim'); g.x.textAlign = 'center'; g.x.fillText(text, g.w / 2, g.h / 2); charts[id] = null; }
function chAllan(id, note, a) {
  const p = a.points;
  put(note, p.length > 1 ? (p[0][1] < 1e-15 ? 'below 1e-15 at ' : chExp(p[0][1]) + ' at ') + chTau(p[0][0]) : '');
  if (p.length < 2) { chNothing(id, 'Not enough drift values in a row yet'); return; }
  const g = canvas(id), x = g.x, left = 48, right = g.w - 14, top = 8, bottom = g.h - 38, L = v => Math.log10(Math.max(1e-15, v)), all = p.map(q => L(q[1])), lo = Math.floor(Math.min(...all)), hi = Math.max(lo + 1, Math.ceil(Math.max(...all)));
  const x0 = Math.log10(p[0][0]), x1 = Math.log10(p[p.length - 1][0]), X = t => left + (right - left) * (Math.log10(t) - x0) / Math.max(1e-9, x1 - x0), Y = v => bottom - (bottom - top) * (L(v) - lo) / (hi - lo);
  x.textAlign = 'right'; x.textBaseline = 'middle'; x.lineWidth = 1;
  for (let e = lo; e <= hi; e++) { const y = Y(Math.pow(10, e)); x.strokeStyle = css('--grid'); x.beginPath(); x.moveTo(left, Math.round(y) + .5); x.lineTo(right, Math.round(y) + .5); x.stroke(); x.fillStyle = css('--dim'); x.fillText('1e' + e, left - 6, y); }
  x.textAlign = 'center'; x.textBaseline = 'top';
  let last = -99;
  for (const q of p) { if (X(q[0]) - last < 46) continue; last = X(q[0]); x.fillText(chTau(q[0]), last, bottom + 5); }
  x.fillText('averaging time (tau)', (left + right) / 2, bottom + 21);
  x.strokeStyle = x.fillStyle = css('--c1'); x.lineWidth = 2; x.beginPath(); p.forEach(q => x.lineTo(X(q[0]), Y(q[1]))); x.stroke();
  for (const q of p) { x.beginPath(); x.arc(X(q[0]), Y(q[1]), 4, 0, 7); x.fill(); }
  charts[id] = { points: p.map(q => ({ x: X(q[0]), y: Y(q[1]), text: 'averaging time ' + chTau(q[0]) + '\nAllan deviation ' + q[1].toExponential(2) + '\n' + q[2] + ' differences' })) };
}
function chHist(id, note, q) {
  put(note, q.n ? 'mean ' + q.mean.toFixed(1) + ' ns/s, from ' + q.lowest.toFixed(0) + ' to ' + q.highest.toFixed(0) : '');
  if (!q.n) { chNothing(id, 'No drift values yet'); return; }
  const g = canvas(id), x = g.x, left = 48, right = g.w - 14, top = 8, bottom = g.h - 38, n = q.counts.length, most = Math.max(...q.counts), w = (right - left) / n, gap = w > 6 ? 2 : w > 2 ? 1 : 0, num = v => v.toFixed(q.step < 1 ? 1 : 0);
  x.textAlign = 'right'; x.textBaseline = 'middle'; x.lineWidth = 1;
  for (let i = 0; i <= 4; i++) { const y = Math.round(bottom - i * (bottom - top) / 4) + .5; x.strokeStyle = css('--grid'); x.beginPath(); x.moveTo(left, y); x.lineTo(right, y); x.stroke(); x.fillStyle = css('--dim'); x.fillText((100 * most / q.n * i / 4).toFixed(0) + '%', left - 6, y); }
  x.fillStyle = css('--c1');
  q.counts.forEach((v, i) => { if (v) { const h = Math.max(1, v / most * (bottom - top)), r = Math.min(3, h, w / 3); x.beginPath(); x.roundRect(left + i * w + gap / 2, bottom - h, w - gap, h, [r, r, 0, 0]); x.fill(); } });
  x.fillStyle = css('--dim'); x.textAlign = 'center'; x.textBaseline = 'top';
  for (let i = 0, last = -99; i <= n; i++) { const p = left + i * w; if (p - last < 46) continue; last = p; x.fillText(num(q.from + i * q.step), p, bottom + 5); }
  x.fillText('ns/s (share of the time in each band)', (left + right) / 2, bottom + 21);
  charts[id] = { at: mx => { const i = Math.floor((mx - left) / w); return i < 0 || i >= n ? '' : num(q.from + i * q.step) + ' to ' + num(q.from + (i + 1) * q.step) + ' ns/s\n' + (100 * q.counts[i] / q.n).toFixed(1) + ' % of the time (' + chDur(q.counts[i]) + ')'; } };
}
draw.stability = () => {
  const secs = chRange()[0];
  chGet('stability?seconds=' + secs, 30000).then(s => {
    if (!s || page !== 'stability' || secs !== chRange()[0]) return;
    $('chstab').replaceChildren(...chStabRows(s));
    chAllan('challan', $('challannote'), s.allan); chHist('chband', $('chbandnote'), s.histogram);
  });
};

/* ---- Position ---- */
function chMetres(lat) {                              /* of one degree north and east, WGS84 */
  const f = lat * chRad;
  return [111132.92 - 559.82 * Math.cos(2 * f) + 1.175 * Math.cos(4 * f), 111412.84 * Math.cos(f) - 93.5 * Math.cos(3 * f)];
}
const chRound = v => { for (let s = 1; ; s *= 10) for (const k of [1, 2, 5]) if (v <= k * s) return k * s; };
const chSigned = v => (v < 0 ? '-' : '+') + Math.abs(v).toFixed(2);
function chOffsets(fixes, ref) {
  const n = fixes.length, mean = i => fixes.reduce((s, f) => s + f[i], 0) / (n || 1), mlat = mean(1), mlon = mean(2), malt = mean(3), r = ref || { lat: mlat, lon: mlon }, [kn, ke] = chMetres(r.lat);
  const p = fixes.map(f => [(f[2] - r.lon) * ke, (f[1] - r.lat) * kn, f]), dist = p.map(q => Math.hypot(q[0], q[1])).sort((a, b) => a - b), dev = (i, m, k) => Math.sqrt(fixes.reduce((s, f) => s + ((f[i] - m) * k) ** 2, 0) / (n || 1));
  return { n, p, widest: n ? dist[n - 1] : 0, r50: n ? dist[Math.floor((n * 50 + 99) / 100) - 1] : 0, r95: n ? dist[Math.floor((n * 95 + 99) / 100) - 1] : 0, se: dev(2, mlon, ke), sn: dev(1, mlat, kn), malt, salt: dev(3, malt, 1),
    off: Math.hypot((mlon - r.lon) * ke, (mlat - r.lat) * kn) };
}
/* How a range error of 1 m on satellite n moves the fix: inverse(G'G) times its row [-east, -north, -up, 1]. null = no geometry for a fix. */
function chEffect(row, n) {
  if (row.length < 4) return null;
  const m = [0, 1, 2, 3].map(a => [0, 1, 2, 3].map(b => row.reduce((s, r) => s + r[a] * r[b], 0)).concat([0, 1, 2, 3].map(b => +(a === b))));
  for (let c = 0; c < 4; c++) {
    let best = c;
    for (let r = c + 1; r < 4; r++) if (Math.abs(m[r][c]) > Math.abs(m[best][c])) best = r;
    if (Math.abs(m[best][c]) < 1e-9) return null;
    [m[c], m[best]] = [m[best], m[c]];
    const d = m[c][c];
    m[c] = m[c].map(v => v / d);
    for (let r = 0; r < 4; r++) if (r !== c) { const f = m[r][c]; m[r] = m[r].map((v, k) => v - f * m[c][k]); }
  }
  const by = a => row[n].reduce((s, v, b) => s + m[a][4 + b] * v, 0);
  return { east: by(0), north: by(1), hdop: Math.sqrt(m[0][4] + m[1][5]) };
}
/* How crowded it is around each fix: 0 the sparsest quarter to 3 the densest. */
function chQuarters(p, half) {
  const N = 48, cell = new Array(N * N).fill(0), C = v => Math.trunc((v + half) / (2 * half) * (N - 1)), near = p.map(() => 0);
  for (const q of p) { const u = C(q[0]), v = C(q[1]); if (u >= 0 && u < N && v >= 0 && v < N) cell[v * N + u]++; }
  p.forEach((q, i) => { const a = C(q[0]), b = C(q[1]); for (let v = b - 2; v <= b + 2; v++) for (let u = a - 2; u <= a + 2; u++) if (u >= 0 && u < N && v >= 0 && v < N) near[i] += cell[v * N + u]; });
  const s = near.slice().sort((a, b) => a - b), n = s.length, q1 = s[Math.floor(n / 4)], q2 = s[Math.floor(n / 2)], q3 = s[Math.floor(n * 3 / 4)];
  return near.map(v => v > q3 ? 3 : v > q2 ? 2 : v > q1 ? 1 : 0);
}
let chPick = '';
function chPos(id, key, fixes, heat) {
  const ref = chField.reference.v || null, o = chOffsets(fixes, ref), small = !key, half = heat ? 3 * chRound(o.widest * 1.05 / 3) : chRound(o.widest * 1.05), g = canvas(id), x = g.x, room = small ? 26 : 38;
  const R = Math.max(20, Math.min((g.w - room - 14) / 2, (g.h - (small ? 22 : 40) - 16) / 2)), cx = room + (g.w - room - 8) / 2, cy = 14 + R, k = R / half, text = css('--text'), dim = css('--dim'), rows = [];
  const line = (a, b, c, d) => { x.beginPath(); x.moveTo(a, b); x.lineTo(c, d); x.stroke(); }, ring = r => { x.beginPath(); x.arc(cx, cy, r, 0, 7); x.stroke(); }, dot = (a, b, r) => { x.beginPath(); x.arc(a, b, r, 0, 7); x.fill(); }, tidy = v => String(+v.toPrecision(6));
  x.strokeStyle = css('--line'); x.fillStyle = dim; x.lineWidth = 1; x.textBaseline = 'middle';
  if (heat) {
    for (const f of [1, 2, 3]) ring(R * f / 3);
    for (let a = 0; a < 180; a += 45) line(cx - R * Math.sin(a * chRad), cy + R * Math.cos(a * chRad), cx + R * Math.sin(a * chRad), cy - R * Math.cos(a * chRad));
    for (let f = -3; f <= 3; f++) { x.textAlign = 'center'; x.fillText(tidy(f * half / 3), cx + f * R / 3, cy + R + 10); x.textAlign = 'right'; x.fillText(tidy(f * half / 3), cx - R - 6, cy - f * R / 3); }
    if (!small) { x.textAlign = 'center'; x.fillText('East / m', cx, cy + R + 27); x.save(); x.translate(cx - R - 32, cy); x.rotate(-Math.PI / 2); x.fillText('North / m', 0, 0); x.restore(); }
  } else {
    for (let f = -2; f <= 2; f++) { line(cx - R, cy + f * R / 2, cx + R, cy + f * R / 2); line(cx + f * R / 2, cy - R, cx + f * R / 2, cy + R); }
    for (const f of [-2, 0, 2]) { const t = f ? (f > 0 ? '+' : '') + tidy(f * half / 2) + (small ? '' : ' m') : '0'; x.textAlign = 'center'; x.fillText(t, cx + f * R / 2, cy + R + 11); x.textAlign = 'right'; x.fillText(t, cx - R - 5, cy - f * R / 2 + (f === 2 ? 5 : f === -2 ? -5 : 0)); }
    x.textAlign = 'center'; x.fillText('N', cx, cy - R - 7); x.fillText('E', cx + R + 8, cy);
  }
  const stars = [];
  if (heat) {
    const band = chQuarters(o.p, half);
    for (let b = 0; b < 4; b++) { x.fillStyle = css('--ch-q' + b); o.p.forEach((q, i) => { if (band[i] === b) dot(cx + q[0] * k, cy - q[1] * k, small ? 2 : 2.5); }); }
    const used = live.sky.filter(s => s.used), row = used.map(s => { const e = s.el * chRad, a = s.az * chRad; return [-Math.cos(e) * Math.sin(a), -Math.cos(e) * Math.cos(a), -Math.sin(e), 1]; });
    let pick = chPick ? used.findIndex(s => s.system + s.id === chPick) : used.reduce((b, s, i) => b < 0 || s.cno < used[b].cno ? i : b, -1);
    const f = pick >= 0 ? chEffect(row, pick) : null, size = f ? Math.hypot(f.east, f.north) : 0;
    if (f && size > 1e-6) { const u = R * f.east / size, v = R * f.north / size; x.strokeStyle = x.fillStyle = text; x.lineWidth = 1.5; line(cx - u, cy + v, cx + u, cy - v); dot(cx - u, cy + v, 3); dot(cx + u, cy - v, 3); }
    used.forEach((s, i) => {
      const d = R * (90 - s.el) / 90, px = cx + d * Math.sin(s.az * chRad), py = cy - d * Math.cos(s.az * chRad), r = i === pick ? 9 : 7;
      x.beginPath();
      for (let n = 0; n < 10; n++) x.lineTo(px + (n & 1 ? r * .42 : r) * Math.sin(n * Math.PI / 5), py - (n & 1 ? r * .42 : r) * Math.cos(n * Math.PI / 5));
      x.closePath(); x.fillStyle = i === pick ? text : css('--card'); x.fill(); x.strokeStyle = text; x.lineWidth = 1; x.stroke();
      if (i === pick) { x.fillStyle = text; x.textAlign = 'left'; x.fillText(s.system + s.id, px + 11, py); }
      stars.push({ x: px, y: py, text: chSatText(s) });
    });
    if (key) {
      rows.push(el('b', '', o.n + ' fixes (up to the last hour)'), el('span', '', ref ? 'Centre: your reference position' : 'Centre: the average position'),
        ...[[3, 'densest quarter'], [2, 'second quarter'], [1, 'third quarter'], [0, 'sparsest quarter']].map(q => chDot('used', css('--ch-q' + q[0]), q[1])));
      if (o.n) rows.push(el('b', '', '50% within ' + o.r50.toFixed(2) + ' m'), el('b', '', '95% within ' + o.r95.toFixed(2) + ' m')); else rows.push(el('b', '', 'Waiting for a 3D fix'));
      rows.push(el('span', '', el('i', 'star'), 'satellite in use, by sky position'));
      if (f) {
        const b = (Math.atan2(f.east, f.north) / chRad + 360) % 180;
        rows.push(el('b', '', 'Line: ' + used[pick].system + used[pick].id + ' error direction'), el('span', '', chPick ? '(the satellite you chose)' : '(weakest signal in use)'), el('span', '', '1 m range error moves ' + size.toFixed(2) + ' m'),
          el('span', '', 'along ' + b.toFixed(0).padStart(3, '0') + ' / ' + (b + 180).toFixed(0).padStart(3, '0') + ' degrees'), el('span', '', 'HDOP about ' + f.hdop.toFixed(2)));
      } else rows.push(el('span', '', chPick ? 'Chosen satellite is not in use' : 'Too few satellites for a line'));
    }
  } else {
    x.fillStyle = css('--c1'); for (const q of o.p) dot(cx + q[0] * k, cy - q[1] * k, 2.5);
    const last = o.p[o.n - 1];
    x.strokeStyle = text;
    if (o.n) { ring(o.r50 * k); x.setLineDash([5, 4]); ring(o.r95 * k); x.setLineDash([]); x.fillStyle = css('--c2'); dot(cx + last[0] * k, cy - last[1] * k, 5); }
    x.lineWidth = 2; line(cx - 7, cy, cx + 7, cy); line(cx, cy - 7, cx, cy + 7);
    if (key) {
      rows.push(el('b', '', o.n + ' fixes (up to the last hour)'), el('span', '', ref ? 'Cross: your reference position' : 'Cross: the average position'), chDot('used', css('--c1'), 'a fix'), chDot('used', css('--c2'), 'latest fix'));
      if (o.n) {
        rows.push(el('b', '', 'Solid circle, 50%: ' + o.r50.toFixed(2) + ' m'), el('b', '', 'Dashed circle, 95%: ' + o.r95.toFixed(2) + ' m'), el('b', '', 'Latest: ' + chSigned(last[0]) + ' m E, ' + chSigned(last[1]) + ' m N'),
          el('span', '', 'Spread: ' + o.se.toFixed(2) + ' m E, ' + o.sn.toFixed(2) + ' m N'), el('span', '', 'Altitude: ' + o.malt.toFixed(1) + ' m, spread ' + o.salt.toFixed(2) + ' m'));
        if (ref) rows.push(el('span', '', 'Average is ' + o.off.toFixed(2) + ' m from reference'));
      } else rows.push(el('b', '', 'Waiting for a 3D fix'));
    }
  }
  charts[id] = { at: (mx, my) => {
    let best = '', d = 12;
    for (const s of stars) { const e = Math.hypot(s.x - mx, s.y - my); if (e < d) { d = e; best = s.text; } }
    let q = null;
    if (!best) for (const p of o.p) { const e = Math.hypot(cx + p[0] * k - mx, cy - p[1] * k - my); if (e < d) { d = e; q = p; } }
    return q ? when(q[2][0]) + '\n' + chSigned(q[0]) + ' m E, ' + chSigned(q[1]) + ' m N\naltitude ' + q[2][3].toFixed(1) + ' m' : best;
  } };
  if (key) $(key).replaceChildren(...rows);
}
const chStyle = () => keep.get('ch-style') !== 'dots', chPosWhy = () => live.position_hidden ? 'The position is hidden (setting of the service).' : '';
function chPicks() {                                  /* the satellites in use, and the chosen one while it is in the sky */
  const box = $('chpick'), list = live.sky.filter(s => s.used || s.system + s.id === chPick).map(s => s.system + s.id);
  if (chPick && !list.includes(chPick)) chPick = '';
  if (document.activeElement !== box && box.dataset.of !== list.join()) {      /* not while it may be open */
    box.dataset.of = list.join();
    box.replaceChildren(box.options[0], ...list.map(t => { const o = el('option', '', 'Satellite ' + t); o.value = t; return o; }));
  }
  if (document.activeElement !== box) box.value = chPick;
  box.disabled = !chStyle();
  box.title = chStyle() ? '' : 'The error direction is part of the heat map.';
}
draw.position = () => {
  const p = live.position, hidden = live.position_hidden;
  $('poshidden').hidden = !hidden; $('posbox').hidden = hidden;
  chSurvey();
  if (hidden) return;
  $('postiles').replaceChildren(...(p ? [tile('Latitude', Math.abs(p.latitude).toFixed(6) + '\u00b0 ' + (p.latitude < 0 ? 'S' : 'N')), tile('Longitude', Math.abs(p.longitude).toFixed(6) + '\u00b0 ' + (p.longitude < 0 ? 'W' : 'E')),
    tile('Altitude', p.altitude_m.toFixed(1) + ' m', 'above mean sea level'), tile('Height', p.height_m.toFixed(1) + ' m', 'above the ellipsoid')] : [tile('Position', 'Unknown', 'no usable fix')]));
  $('chstyle').value = chStyle() ? 'heat' : 'dots';
  chPicks();
  Promise.all([chGet('fixes', 10000), chPrefs()]).then(([f]) => { if (f && live && page === 'position' && !live.position_hidden) chPos('scatter', 'chposkey', f.fixes, chStyle()); });
};
$('chstyle').onchange = e => { keep.set('ch-style', e.target.value); draw.position(); };
$('chpick').onchange = e => { chPick = e.target.value; draw.position(); };
$('chpick').onblur = () => { if (live && page === 'position') chPicks(); };
$('chclearpos').onclick = async () => {
  if (!await sure('Clear points?', 'The fixes of the last hour are cleared for every browser. This cannot be undone.', 'Clear')) return;
  await chPost('fixes-clear', {}, $('chpossay'));
  chOld('fixes');
  if (page === 'position') draw.position();
};

/* ---- Survey: the command "survey" in the service ---- */
const chSur = { id: 0, next: 0, out: '', at: 0, list: '', note: '', last: null };
const chSpot = (lat, lon) => Number(lat).toFixed(7) + ', ' + Number(lon).toFixed(7);
async function chSurRead(q) {                         /* the output as far as it is: a line every ten minutes, and the result */
  if (chSur.id !== q.id || chSur.began !== q.started_utc) Object.assign(chSur, { id: q.id, began: q.started_utc, next: 0,      /* the numbers begin again when the service restarts */
    out: '', at: 0, done: false });
  if (chSur.done || (q.running && Date.now() - chSur.at < 20000)) return;
  chSur.at = Date.now();
  for (let i = 0; i < 20; i++) {
    const j = await api('job?id=' + q.id + '&from=' + chSur.next);
    if (chSur.id !== q.id || j.http !== 200) return;
    chSur.out = (chSur.out + j.text).slice(-6000); chSur.next = j.next;
    if (!j.text) { chSur.done = !j.running; return; }
  }
}
/* By how many seconds the times of the fixes are ahead of those of the commands: 0, unless the clock of the service's computer is wrong. */
async function chSkew() {
  const secs = chRange()[0], h = await history_(secs).catch(() => null), s = h && live ? Math.round(h.now - histAt[secs] / 1000 - chNow() + seen / 1000) : 0;
  return Math.abs(s) > 30 ? s : 0;
}
async function chSurvey() {
  const j = await chGet('jobs', 5000), q = j && chJob(j.jobs, 'survey'), on = !!q && q.running, hidden = live && live.position_hidden;
  if (q) await chSurRead(q).catch(() => { });
  if (!live || page !== 'position') return;
  const out = chSur.out, of = q && /-t\s+(\d+)/.exec(q.command), long = of ? +of[1] : 172800;
  let text = 'Averages the 3D fixes for a reference position. It improves the position plots, not the timing. A day or two give a good average.', use = '';
  if (on) {
    const took = Math.max(0, chNow() - q.started_utc), f = took < 3500 && !hidden ? await chGet('fixes', 10000) : null, off = f ? await chSkew() : 0, mine = f ? f.fixes.filter(p => p[0] - off > q.started_utc) : [], lines = out.match(/: \d+ fixes.*/g);
    text = spanFull(took) + ' of ' + chDur(long);
    if (mine.length >= 10) { const o = chOffsets(mine, null), mean = i => mine.reduce((s, p) => s + p[i], 0) / mine.length; text += ', ' + mine.length + ' fixes: spread ' + Math.hypot(o.se, o.sn).toFixed(2) + ' m horizontal, ' + o.salt.toFixed(2) + ' m vertical so far. Average ' + chSpot(mean(1), mean(2)) + ', ' + o.malt.toFixed(1) + ' m above sea level.'; }
    else if (lines) text += lines[lines.length - 1].replace(/^:/, ',') + ' so far (the service tells it every 10 minutes).';
    else text += '. Leave the antenna still.';
    text += ' It goes on in the service when this page is closed.';
  } else if (q) {
    const a = /Result over (.+?), (\d+) fixes:/.exec(out), la = /Latitude\s+(\S+)/.exec(out), lo = /Longitude\s+(\S+)/.exec(out), al = /Altitude\s+(\S+) m/.exec(out), h = /Horizontal spread\s+(\S+)/.exec(out), v = /Vertical spread\s+(\S+)/.exec(out), no = /^(Not enough|Not saved|Cannot).*$/m.exec(out);
    if (a && h && v) {
      text = 'Result over ' + a[1] + ', ' + a[2] + ' fixes: spread ' + h[1] + ' m horizontal, ' + v[1] + ' m vertical.' + (la && lo && !hidden ? ' Average ' + chSpot(la[1], lo[1]) + (al ? ', ' + al[1] + ' m above sea level.' : '.') : '') +
        ' ' + (hidden || !la ? 'The position is hidden and not saved.' : no ? no[0] : 'Saved.');
      if (la && lo && !hidden) use = chSpot(la[1], lo[1]);
    } else if (out.trim()) text = no ? no[0] : out.trim().split('\n').pop();
  }
  if (!chSur.note) chSay($('chsurstate'), text);
  put($('chsurgo'), on ? 'Stop survey' : 'Start survey');
  $('chhours').disabled = on;
  $('chsuruse').dataset.at = use;
  $('chsuruse').disabled = !use || $('chref').disabled;
  if (chSur.on !== on) { chSur.on = on; chOld('surveys'); }
  const s = await chGet('surveys', 60000), rows = s && !hidden ? s.surveys.slice(0, 20) : [];
  $('chsurlist').hidden = !rows.length;
  const shut = $('chref').disabled, sig = rows.length + (rows[0] ? rows[0].utc : '') + shut + keep.get('zone');
  if (chSur.list === sig) return;                     /* the buttons keep the focus */
  chSur.list = sig;
  $('chsurs').replaceChildren(...rows.map(r => {
    const b = el('button', '', 'Use as reference');
    b.type = 'button'; b.disabled = shut; b.setAttribute('aria-label', 'Use the survey of ' + r.utc + ' as reference'); b.onclick = () => chUse(chSpot(r.latitude, r.longitude));
    return el('tr', '', el('td', '', when(Date.parse(r.utc) / 1000)), el('td', '', chDur(r.seconds)), el('td', '', r.fixes), el('td', '', chSpot(r.latitude, r.longitude)), el('td', '', r.altitude_m.toFixed(1) + ' m'),
      el('td', '', r.spread_horizontal_m.toFixed(2) + ' m horizontal, ' + r.spread_vertical_m.toFixed(2) + ' m vertical'), el('td', '', b));
  }));
}
function chUse(at) { if (!at) return; $('chref').value = at; chField.reference.failed = false; chTyped('reference', true); $('chref').scrollIntoView({ block: 'center' }); }
$('chsuruse').onclick = e => chUse(e.currentTarget.dataset.at);
$('chsurvey').addEventListener('submit', async e => {
  e.preventDefault();
  const t = $('chhours').value.trim(), h = t ? Number(t) : NaN, q = ((chGot.jobs && chGot.jobs.j) || { jobs: [] }).jobs.find(k => k.id === chSur.id && k.running);
  chSur.note = 'x';
  if (!q && !(h * 3600 >= 60 && h <= 1000)) { chSay($('chsurstate'), 'The survey was not started: the length takes 0.02 to 1000 hours, for example 48.', true); $('chhours').focus(); return; }
  $('chsurgo').disabled = true;
  const j = await chPost(q ? 'stop' : 'run', q ? { job: q.id } : { command: 'survey -t ' + Math.floor(h * 3600 + .5) }, $('chsurstate'));
  if (j.ok) { chSur.note = ''; await new Promise(r => setTimeout(r, 700)); }
  chOld('jobs'); chSur.at = 0;
  await chSurvey();
  $('chsurgo').disabled = false;
});
$('chhours').addEventListener('input', () => { chSur.note = ''; });

/* ---- X-Y plot ---- */
const chValues = [['time', 'Time', 'before now'], ['best', 'Best signal', 'C/N0 dBHz', 'best_cno'], ['average', 'Average signal in use', 'C/N0 dBHz', 'mean_cno'], ['used', 'Satellites used', 'count', 'used'],
  ['drift', 'Receiver clock drift', 'ns/s', 'drift_ns_s'], ['east', 'East', 'm', 'longitude'], ['north', 'North', 'm', 'latitude'], ['alt', 'Altitude', 'm', 'altitude_m']];
const chAxis = (k, usual) => chValues.find(v => v[0] === keep.get('ch-' + k)) || chValues.find(v => v[0] === usual);
function chScale(lo, hi) {                            /* to round numbers, and the space between the lines */
  if (hi - lo < 1e-9) { lo -= 1; hi += 1; }
  const rough = (hi - lo) / 5, mag = Math.pow(10, Math.floor(Math.log10(rough))), m = rough / mag, step = mag * (m <= 1 ? 1 : m <= 2 ? 2 : m <= 5 ? 5 : 10);
  return [Math.floor(lo / step + 1e-9) * step, Math.ceil(hi / step - 1e-9) * step, step];
}
const chNumber = (v, step) => (Math.abs(v) < step / 1000 ? 0 : v).toFixed(step >= 1 ? 0 : Math.ceil(-Math.log10(step) - 1e-9));
function chXy(id, note, h) {
  const vx = chAxis('x', 'time'), vy = chAxis('y', 'alt'), ref = chField.reference.v || null, la = h.columns.indexOf('latitude'), lo = la + 1, fixed = h.rows.filter(r => r[la] !== null), mean = c => fixed.reduce((s, r) => s + r[c], 0) / (fixed.length || 1);
  const o = ref || { lat: mean(la), lon: mean(lo) }, [kn, ke] = chMetres(o.lat), [unit, uname] = h.span_s < 120 ? [1, 'seconds'] : h.span_s < 7200 ? [60, 'minutes'] : h.span_s < 172800 ? [3600, 'hours'] : [86400, 'days'];
  const get = v => { const c = v[3] ? h.columns.indexOf(v[3]) : 0; return r => v[0] === 'time' ? (r[0] - h.now) / unit : r[c] === null ? null : v[0] === 'east' ? (r[c] - o.lon) * ke : v[0] === 'north' ? (r[c] - o.lat) * kn : r[c]; };
  const gx = get(vx), gy = get(vy), all = h.rows.map(r => [gx(r), gy(r), r]), pts = all.filter(q => q[0] !== null && q[1] !== null), title = v => v[0] === 'time' ? 'Time, ' + uname + ' before now' : v[1] + ', ' + v[2], away = [vx, vy].some(v => v[0] === 'east' || v[0] === 'north');
  if (note) put(note, pts.length ? pts.length + ' samples' + (away ? ref ? ', metres from your reference' : ', metres from the average' : '') : '');
  if (!pts.length) { chNothing(id, h.rows.length ? 'No samples with both values yet' : 'No history yet'); return; }
  const ends = (i, v) => v[0] === 'time' ? [-h.span_s / unit, 0] : [pts.reduce((s, q) => Math.min(s, q[i]), Infinity), pts.reduce((s, q) => Math.max(s, q[i]), -Infinity)];
  const [x0, x1, xs] = chScale(...ends(0, vx)), [y0, y1, ys] = chScale(...ends(1, vy)), g = canvas(id), x = g.x, left = 52, right = g.w - 14, top = 24, bottom = g.h - 40, X = v => left + (right - left) * (v - x0) / (x1 - x0), Y = v => bottom - (bottom - top) * (v - y0) / (y1 - y0);
  x.strokeStyle = css('--grid'); x.fillStyle = css('--dim'); x.lineWidth = 1; x.textBaseline = 'top'; x.textAlign = 'center';
  const every = Math.ceil(44 / ((right - left) * xs / (x1 - x0)));
  for (let k = 0; k <= Math.round((x1 - x0) / xs); k++) { const p = Math.round(X(x0 + k * xs)) + .5; x.beginPath(); x.moveTo(p, top); x.lineTo(p, bottom); x.stroke(); if (k % every === 0) x.fillText(chNumber(x0 + k * xs, xs), p, bottom + 5); }
  x.textAlign = 'right'; x.textBaseline = 'middle';
  for (let k = 0; k <= Math.round((y1 - y0) / ys); k++) { const p = Math.round(Y(y0 + k * ys)) + .5; x.beginPath(); x.moveTo(left, p); x.lineTo(right, p); x.stroke(); x.fillText(chNumber(y0 + k * ys, ys), left - 6, p); }
  x.fillStyle = css('--text'); x.textAlign = 'left'; x.fillText('Y: ' + title(vy), 4, 9); x.textAlign = 'center'; x.fillText('X: ' + title(vx), (left + right) / 2, bottom + 28);
  x.strokeStyle = x.fillStyle = css('--c1'); x.lineWidth = 2; x.lineJoin = 'round';
  if (vx[0] === 'time') {                             /* neighbours are joined; otherwise each sample is a dot */
    let last = 0;
    x.beginPath();
    for (const q of all) { if (q[1] === null) { last = 0; continue; } const px = X(q[0]), py = Y(q[1]); if (last && q[2][0] - last <= 3 * h.step_s) x.lineTo(px, py); else { x.moveTo(px - 1, py); x.lineTo(px, py); } last = q[2][0]; }
    x.stroke();
  } else for (const q of pts) { x.beginPath(); x.arc(X(q[0]), Y(q[1]), 2.5, 0, 7); x.fill(); }
  const n = pts[pts.length - 1];
  x.fillStyle = css('--c2'); x.beginPath(); x.arc(X(n[0]), Y(n[1]), 5, 0, 7); x.fill();
  charts[id] = { at: (mx, my) => {
    let best = null, d = 25;
    for (const q of pts) { const e = vx[0] === 'time' ? Math.abs(X(q[0]) - mx) : Math.hypot(X(q[0]) - mx, Y(q[1]) - my); if (e < d) { d = e; best = q; } }
    return best ? when(best[2][0]) + [vx, vy].filter(v => v[0] !== 'time').map(v => '\n' + v[1] + '  ' + trim(get(v)(best[2]), 2) + ' ' + v[2]).join('') + (best === n ? '\nthe newest sample' : '') : '';
  } };
}
draw.xy = () => {
  $('chx').value = chAxis('x', 'time')[0]; $('chy').value = chAxis('y', 'alt')[0];
  const place = [chAxis('x', 'time'), chAxis('y', 'alt')].some(v => ['east', 'north', 'alt'].includes(v[0]));
  if (live.position_hidden && place) { put($('chxynote'), chPosWhy()); chNothing('chxy', 'Choose two values without the position.'); return; }
  const show = () => chHistory('xy', h => chXy('chxy', $('chxynote'), h));
  show(); if (place) chPrefs().then(show);
};
['x', 'y'].forEach(k => {
  $('ch' + k).append(...chValues.map(v => { const o = el('option', '', v[1]); o.value = v[0]; return o; }));
  $('ch' + k).onchange = e => { keep.set('ch-' + k, e.target.value); draw.xy(); };
});
$('chswap').onclick = () => { const a = chAxis('x', 'time')[0], b = chAxis('y', 'alt')[0]; keep.set('ch-x', b); keep.set('ch-y', a); draw.xy(); };

/* ---- Dashboard ---- */
draw.dashboard = () => {
  const s = live.status, p = s.pll, lamp = (id, name, v, good, bad) => { const e = $(id); e.className = known(v) ? v ? 'ok' : 'bad' : ''; e.replaceChildren(el('i'), name + ' ' + (known(v) ? v ? good : bad : 'Unknown')); };
  lamp('chgps', 'GPS', s.gps.signal, 'OK', gpsState().slice(1).join(' ').trim()); if (gpsState()[0] === 'wait') $('chgps').className = 'wait'; lamp('chpll', 'PLL', p.locked, 'Locked', 'Unlocked');
  put($('chloss'), 'Signal losses: ' + (known(s.signal_losses) ? s.signal_losses : 'unknown'));
  put($('chsince'), lockedSince(p) ? 'PLL locked ' + lockedSince(p) + ', for ' + spanFull(p.locked_for_s) + ' (epoch ' + p.locked_since_unix + ')' : '');
  const all = () => {
    if (page !== 'dashboard' || !live) return;
    const now = chSkyNow(), f = chGot.fixes && chGot.fixes.j;
    chSky('chdsky', Object.assign(now, { small: true }));
    if (live.position_hidden) chNothing('chdpos', 'The position is hidden.'); else if (f) chPos('chdpos', null, f.fixes, chStyle());
    chBars('chdbars', keep.get('ch-bynet') === 'on', 250);
    chHistory('dashboard', h => {
      const place = [chAxis('x', 'time'), chAxis('y', 'alt')].some(v => ['east', 'north', 'alt'].includes(v[0]));
      if (live.position_hidden && place) chNothing('chdxy', 'The position is hidden.'); else chXy('chdxy', null, h);
      stateStrip('chdstate', h); plot('chdsig', h, [['best_cno', '--c1', 'best C/N0'], ['mean_cno', '--c2', 'average used']], { min: 10 }); plot('chddrift', h, [['drift_ns_s', '--c1', 'drift ns/s']], { min: 4 });
      chVis('chdvis', 'chdviskey', h); chSnr('chdsnr', 'chdsnrkey', h);
    });
  };
  all();
  chPrefs().then(() => Promise.all([chGet('skymap', 60000), live.position_hidden ? null : chGet('fixes', 30000)])).then(all);
};
$('chdash').querySelectorAll('[data-go]').forEach(c => c.addEventListener('click', e => { if (!e.target.closest('a')) location.hash = c.dataset.go; }));

/* ---- Enlarge: a chart, or the whole dashboard, over the whole window ---- */
const chBox = { of: null, spot: null };
function chFit() {                                    /* shares out the height that is left among the charts, by the height they have on the page */
  const box = chBox.of;
  if (!box) return;
  const all = [...box.querySelectorAll('canvas')].filter(c => !('fix' in c.dataset)), tops = {};
  for (const c of all) c.dataset.h = c.dataset.b;
  draw[page]();
  for (const c of all) { c.style.height = c.dataset.b + 'px'; const t = Math.round(c.closest('.ch-dash') ? c.closest('.card').offsetTop : 0); tops[t] = Math.max(tops[t] || 0, all.filter(q => q.closest('.card') === c.closest('.card')).reduce((s, q) => s + +q.dataset.b, 0)); }
  const least = box.style.minHeight, sum = Object.values(tops).reduce((a, b) => a + b, 0);
  box.style.minHeight = '0';
  let k = 1;
  for (let i = 0; i < 4; i++) {                       /* again, as the keys beside the charts do not grow with them */
    const more = $('chbig').clientHeight - 26 - box.offsetHeight;
    if (Math.abs(more) < 3 || (k === .6 && more < 0)) break;
    k = Math.max(.6, k + more / sum);
    for (const c of all) { c.dataset.h = Math.floor(c.dataset.b * k); c.style.height = c.dataset.h + 'px'; }
  }
  box.style.minHeight = least;
  draw[page]();
}
function chShut() { if ($('chbig').open) $('chbig').close(); chBack(); }
function chOpen(box) {
  const d = $('chbig'), b = box.querySelector('.ch-enlarge');
  if (chBox.of) { chShut(); return; }
  box.querySelectorAll('canvas').forEach(c => { c.dataset.b = c.dataset.h || c.getAttribute('height'); });   /* once drawn, the attribute is in dots of the screen */
  chBox.of = box; chBox.spot = document.createComment(''); box.before(chBox.spot);
  chBox.lost = document.createComment(''); $('lost').before(chBox.lost);
  d.setAttribute('aria-label', box.dataset.enlarge);
  d.append($('lost'), box, $('tip'), $('senotice'));   /* hover text, the warning and new alerts have to be in front too */
  b.title = 'Close (Esc)'; b.setAttribute('aria-label', 'Close ' + box.dataset.enlarge);
  d.showModal(); chFit(); b.focus();
}
function chBack() {                                   /* everything to its place on the page */
  const box = chBox.of, b = box && box.querySelector('.ch-enlarge');
  if (!box) return;
  chBox.of = null;
  chBox.spot.replaceWith(box); chBox.lost.replaceWith($('lost')); document.body.append($('tip')); $('app').append($('senotice')); $('tip').hidden = true;
  box.querySelectorAll('canvas').forEach(c => { c.dataset.h = c.dataset.b; });
  b.title = 'Enlarge'; b.setAttribute('aria-label', 'Enlarge ' + box.dataset.enlarge);
  if (live && inside) draw[page]();
  if (b.offsetParent) b.focus();
}
$('chbig').addEventListener('close', chBack);
document.querySelectorAll('[data-enlarge]').forEach(box => {
  const b = el('button', 'ch-enlarge', icon('enlarge'));
  b.type = 'button'; b.title = 'Enlarge'; b.setAttribute('aria-label', 'Enlarge ' + box.dataset.enlarge); b.onclick = () => chOpen(box);
  box.append(b);
  if (box.id !== 'chdash') box.addEventListener('dblclick', e => { if (e.target.tagName === 'CANVAS') chOpen(box); });
});
addEventListener('hashchange', () => { chShut(); scrollTo(0, 0); });   /* the pages are long: a new one begins at its top */
addEventListener('resize', () => { if (live && inside) chFit(); });

/* ---- Export ---- */
document.querySelectorAll('.ch-csv').forEach(b => { b.onclick = async () => {
  const say = b.parentNode.querySelector('.ch-say');
  let pos = '0';
  if (!live.position_hidden) {
    const d = $('chcsv');
    d.returnValue = ''; d.showModal();
    pos = await new Promise(done => d.addEventListener('close', () => done(d.returnValue), { once: true }));
    if (!pos) return;
  }
  chSave('history.csv?seconds=' + chRange()[0] + '&position=' + pos, say);
}; });
const chMean = (h, name) => { const c = h.columns.indexOf(name), q = h.rows.filter(r => r[c] !== null), n = q.reduce((s, r) => s + r[1], 0); return n ? { mean: q.reduce((s, r) => s + r[1] * r[c], 0) / n, lo: q.reduce((s, r) => Math.min(s, r[c]), Infinity), hi: q.reduce((s, r) => Math.max(s, r[c]), -Infinity) } : null; };
function chReport(h, s) {                             /* the lines on top of the report */
  const zone = keep.get('zone') === 'utc' ? ' UTC' : '', sum = i => h.rows.reduce((t, r) => t + r[i], 0), seen_ = sum(1), step = chDur(h.step_s), p = s && s.periods.find(q => q.seconds === h.span_s && q.rows), times = n => n + ' time' + (n === 1 ? '' : 's') + ', ', z = v => (Math.abs(v) < .5 ? 0 : v).toFixed(0);
  const out = ['Period: ' + when(h.now - h.span_s).slice(0, 16) + ' to ' + when(h.now).slice(0, 16) + zone + ' (last ' + chRange()[1] + ')', 'Data: ' + step + ' averages, ' + h.rows.length + ' of them; ' + chDur(seen_) + ' recorded, ' + Math.min(100, 100 * seen_ / h.span_s).toFixed(1) + ' % of the period'];
  if (!h.rows.length) return out;
  out.push('GPS signal lost: ' + (p ? times(p.losses) : '') + chDur(sum(2)) + ' in all. PLL unlocked: ' + (p ? times(p.unlocks) : '') + chDur(sum(3)) + '. Holdover: ' + chDur(sum(4)) + '.');
  const b = chMean(h, 'best_cno'), a = chMean(h, 'mean_cno'), v = chMean(h, 'seen'), u = chMean(h, 'used'), d = chMean(h, 'drift_ns_s'), f = (q, m) => q.lo.toFixed(1) + ' to ' + q.hi.toFixed(1);
  if (b) out.push('Best signal: mean ' + b.mean.toFixed(1) + ' dBHz (' + step + ' averages ranged ' + f(b) + '). Average signal in use: mean ' + (a ? a.mean : 0).toFixed(1) + ' dBHz.');
  if (v) out.push('Satellites seen: mean ' + v.mean.toFixed(1) + ' (averages ' + f(v) + ').' + (u ? ' Used in the fix: mean ' + u.mean.toFixed(1) + ' (' + f(u) + ').' : ''));
  if (d) out.push('Receiver clock drift: mean ' + z(d.mean) + ' ns/s (averages ' + z(d.lo) + ' to ' + z(d.hi) + ' ns/s).');
  return out;
}
/* The report of the Windows app as three A4 pages; the browser's own "save as PDF" makes the file. */
async function chPdf(say) {
  chSay(say, 'Working...');
  const r = chRange(), [h, s] = await Promise.all([history_(r[0]).catch(() => null), chGet('stability?seconds=' + r[0], 30000), chPrefs()]);
  if (!h || !s || !live) { chSay(say, h || s ? 'The figures are still being fetched. Try again.' : chNo, true); return; }
  const last = ', last ' + r[1], pages = [], root = document.documentElement, look = root.dataset.theme, zone = keep.get('zone') === 'utc' ? 'UTC' : 'the local time of this browser', old = $('chprint'), title = document.title;
  if (old) old.remove();
  const chart = (id, high) => { const c = el('canvas'); c.id = id; c.setAttribute('height', high); c.dataset.dots = 3; return c; }, h2 = t => el('h2', '', t), key = id => { const d = el('div', 'key'); d.id = id; return d; }, notes = list => list.map((t, i) => i ? el('p', 'dim', t) : h2(t));
  const add = (name, ...kids) => { const e = el('div', 'ch-page', el('h1', '', name), ...kids); pages.push(e); };
  add('LBE-Mini GPSDO Control: history report', ...chReport(h, s).map((t, i) => el('p', i < 2 ? '' : 'dim', t)), h2('GPS signal and PLL lock' + last), chart('chp1', 62),
    h2('Signal strength, C/N0 dBHz'), key('chp2k'), chart('chp2', 140), h2('Receiver clock drift, ns/s'), chart('chp3', 120),
    h2('Satellite visibility history (seen vs active)' + last), key('chp4k'), chart('chp4', 150), h2('Satellite SNR by constellation (average C/N0 dBHz)' + last), key('chp5k'), chart('chp5', 150));
  add('X-Y plot', h2('X-Y plot' + last), chart('chp6', 450), ...notes(['About this report', 'All times are ' + zone + '. The graphs use the time range chosen in the web app.', 'Older data is averaged: 1 second for the last hour, 10 seconds for a day, 5 minutes for 30 days, 1 hour beyond; the graphs show at most 480 points.',
    'GPS, PLL and holdover times are exact seconds, added up over each period.', 'The X-Y plot shows the two values chosen in the web app. Latitude and longitude are not part of this report.']));
  const head = el('tr'), body = el('tbody');
  document.querySelectorAll('#chstab').forEach(b => b.parentNode.querySelectorAll('thead th').forEach(t => head.append(el('th', '', t.textContent.trim()))));
  body.append(...chStabRows(s));
  const an = el('p', 'dim'), bn = el('p', 'dim');
  add('Stability and reliability', h2('Reliability'), el('table', 'ch-stab', el('thead', '', head), body), h2('Allan deviation' + last), an, chart('chp7', 240), h2('Receiver clock drift' + last), bn, chart('chp8', 240),
    ...notes(['About these figures', 'The table always covers the last 24 hours, 7 days, 30 days, 1 year and 5 years, whatever range the web app shows.', 'A loss is counted when GPS signal goes; the longest loss is measured to the step of the averages it is read from.',
      'Allan deviation and the drift histogram use the chosen range. They come from the receiver\'s clock drift, which compares the receiver\'s own oscillator with GPS. They do not measure the output signal of the device.']));
  pages.forEach((e, i) => e.append(el('p', 'dim ch-foot', 'Made ' + when(h.now).slice(0, 16) + (zone === 'UTC' ? ' UTC' : '') + ' by LBE-Mini GPSDO Control ' + live.status.version + '.  Page ' + (i + 1) + ' of 3.')));
  const box = el('div', '', ...pages);
  box.id = 'chprint'; box.setAttribute('aria-hidden', 'true');
  document.body.append(box);
  root.dataset.theme = 'light';                       /* paper is white */
  try {
    $('chp2k').replaceChildren(chSquare(css('--c1'), 'best C/N0'), chSquare(css('--c2'), 'average used'));      /* now that the colours are those of paper */
    stateStrip('chp1', h); plot('chp2', h, [['best_cno', '--c1', ''], ['mean_cno', '--c2', '']], { min: 10 }); plot('chp3', h, [['drift_ns_s', '--c1', '']], { min: 4 });
    chVis('chp4', 'chp4k', h); chSnr('chp5', 'chp5k', h);
    if (live.position_hidden && ['east', 'north', 'alt'].some(k => k === chAxis('x', 'time')[0] || k === chAxis('y', 'alt')[0])) chNothing('chp6', 'The position is hidden.'); else chXy('chp6', null, h);
    chAllan('chp7', an, s.allan); chHist('chp8', bn, s.histogram);
  } finally { root.dataset.theme = look; }
  const now = new Date();
  document.title = 'lbe-mini-gpsdo-control-history-' + r[2] + '-' + now.getFullYear() + two(now.getMonth() + 1) + two(now.getDate());
  document.body.classList.add('ch-printing');
  addEventListener('afterprint', () => { document.body.classList.remove('ch-printing'); document.title = title; box.remove(); }, { once: true });
  chSay(say, 'In the print window choose "Save as PDF".');
  print();
}
document.querySelectorAll('.ch-pdf').forEach(b => { b.onclick = () => chPdf(b.parentNode.querySelector('.ch-say')); });
