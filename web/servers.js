/* ---- NMEA server, Automation, Alerts, Events, NTP server, Settings; alerts on every page; the computer's clock on Home ---- */
Object.assign(paths, {
  nmea: 'M12 13v8M8.5 21h7M12 11.2a1.4 1.4 0 1 0-.01 0M7.8 14a6 6 0 0 1 0-8.4M16.2 5.6a6 6 0 0 1 0 8.4M5 16.8a10 10 0 0 1 0-14M19 2.8a10 10 0 0 1 0 14',
  automation: 'M13 3L5 13.5h6L10 21l8-10.5h-6z', alerts: 'M6 17v-6.5a6 6 0 0 1 12 0V17l1.5 1.5h-15zM10 21h4',
  ntp: 'M12 3a9 9 0 1 0 .01 0M12 7.5V12l3.5 2' });
const seKinds = ['nmea', 'http', 'ubx', 'ntp'], seNames = { nmea: 'NMEA server', http: 'Status server', ubx: 'UBX bridge', ntp: 'NTP server' };
let seSet = null, seSrv = null, sePro = null, seGen = 0, seBusy = 0, seAt = {}, seLast = '';

/* What the page knows of the service. An answer that was on its way while something was being changed is not used. */
async function seLoad(what) {
  const g = seGen, at = seAt;
  let j;
  at[what] = Infinity;                                 /* not again while this one is on its way */
  try { j = await api(what); } finally { at[what] = Date.now(); }
  if (g !== seGen || seBusy) return;
  if (what === 'settings' && j.settings) seSet = j; else if (what === 'servers' && j.nmea) seSrv = j; else if (what === 'profiles' && j.profiles) sePro = j.profiles;
  seFill();
}
/* Asks again when what is there is older than this: called with every poll while one of these pages is shown. */
function seTick(ages) {
  if (seLast !== page) { seLast = page; seAt = {}; document.querySelectorAll('[data-dirty]').forEach(e => { delete e.dataset.dirty; });      /* a refused text goes with its message */
    document.querySelectorAll('.sesay').forEach(e => put(e, '')); }
  for (const w in ages) if (Date.now() - (seAt[w] || 0) >= ages[w]) seLoad(w).catch(() => { });
}
/* The line for messages that follows the control in its card. */
function seSay(e, text, bad) {
  const all = [...e.closest('.card').querySelectorAll('.sesay')], p = all.find(q => e.compareDocumentPosition(q) & Node.DOCUMENT_POSITION_FOLLOWING) || all[0];
  p.className = 'sesay ' + (bad ? 'alert' : 'dim');
  put(p, text);
  clearTimeout(p.seGo);
  if (text === 'Saved.') p.seGo = setTimeout(() => put(p, ''), 5000);
}
/* Sends something and says how it went where the user acted. */
async function seSend(e, what, body, wait) {
  let j;
  seBusy++; seGen++;
  seSay(e, wait || 'Saving...');
  try { j = await api(what, body); } catch (x) { j = { ok: false, text: inside ? 'No answer from the service. Look at what is set now before you try again.' : 'The login had ended: nothing was changed.' }; }
  seBusy--; seGen++;
  seSay(e, (j.text || '').trim() || (j.ok ? 'Done.' : 'It did not work.'), !j.ok);
  return j.ok;
}
/* Changes settings. A text that was refused stays in its box, a switch goes back to what is in force. gone: the setting that should be empty now. */
async function sePost(e, body, mine, gone) {
  const ok = await seSend(e, 'settings', body);
  for (const q of mine || [e]) if (ok || q.type === 'checkbox' || q.tagName === 'SELECT') delete q.dataset.dirty;
  await Promise.all([seLoad('settings'), seLoad('servers')]).catch(() => { });
  seFill();
  setTimeout(() => { if (inside) seLoad('servers').catch(() => { }); }, 1200);
  if (ok && gone && seSet && seSet.settings[gone]) seSay(e, gone + ' is in the configuration of the service. It can be changed here, but only be removed there.', true);
  return ok;
}
const seDirty = e => { e.dataset.dirty = '1'; };
/* A value that the user is changing is left alone. */
function sePut(e, v) {
  if (e.dataset.dirty) return;
  if (e.type === 'checkbox') { if (e.checked !== v) e.checked = v; } else if (e.value !== String(v)) e.value = v;
}
const seOff = (e, off) => { if (e.disabled !== off) e.disabled = off; };
const seNumber = (e, lo, hi) => { const t = e.value.trim(); return /^[+-]?\d+$/.test(t) && +t >= lo && +t <= hi ? +t : null; };
function sePort(k) { const p = $('se-' + k + '-port'), n = seNumber(p, 1, 65535); if (n === null) seSay(p, "'" + p.value + "' is not a port number (1-65535).", true); return n; }

/* The address for another program: the one that this browser uses, if it is one of the computer's. */
function seAddress(k, on, lan, port) {
  const ips = (seSrv || {}).addresses || [], host = on && lan && ips.length ? ips.includes(location.hostname) ? location.hostname : ips[0] : '127.0.0.1';
  return { text: k === 'http' ? 'http://' + host + ':' + port + '/status' : k === 'ntp' && +port === 123 ? host : host + ':' + port, more: on && lan ? ips.filter(q => q !== host) : [] };
}
/* The connected programs; built anew only when they change, so that a button keeps the focus. */
function seClients(k) {
  const list = (seSrv[k].clients || []), body = $('se-' + k + '-clients'), key = JSON.stringify([list, keep.get('zone')]);
  $('se-' + k + '-tab').hidden = !list.length; $('se-' + k + '-none').hidden = !!list.length;
  if (body.dataset.key === key) return;
  body.dataset.key = key;
  body.replaceChildren(...list.map(q => {
    const b = el('button', '', 'Disconnect');
    b.type = 'button';
    b.setAttribute('aria-label', 'Disconnect ' + q.address);
    b.onclick = async () => { await seSend(b, 'kick', { id: q.id }, 'Disconnecting...'); setTimeout(() => seLoad('servers').catch(() => { }), 400); };
    return el('tr', '', el('td', '', q.address), el('td', '', when(q.since_utc)), el('td', '', b));
  }));
}
function seChoices(s, name) {                          /* the kept profiles, and the one that is set even if it is gone */
  const all = (sePro || []).map(p => p.name), list = ['', ...all].concat(name && !all.includes(name) ? [name] : []), key = JSON.stringify([list, !!sePro]);
  if (s.dataset.key === key) return;
  const was = s.value;
  s.dataset.key = key;
  s.replaceChildren(...list.map(n => { const o = el('option', '', n ? sePro && !all.includes(n) ? n + ' (not found)' : n : 'choose a profile'); o.value = n; return o; }));
  s.value = list.includes(was) ? was : '';
}
function seFill() {
  if (!seSet) return;
  const v = seSet.settings, shut = !seSet.editable, locked = k => (seSet.locked || []).includes(k);
  document.querySelectorAll('.seshut').forEach(e => { e.hidden = !shut; put(e, seSet.why); });
  document.querySelectorAll('[data-set]').forEach(e => { const t = v[e.dataset.set]; sePut(e, e.type === 'checkbox' ? t === 'yes' : t); seOff(e, shut); });
  for (const k of seKinds) {
    const on = v[k] !== 'off', lan = v[k + '_lan'] === 'yes', p = $('se-' + k + '-port'), q = seSrv && seSrv[k], state = $('se-' + k + '-state');
    if (on) { delete p.dataset.dirty; keep.set('port-' + k, v[k]); }
    sePut($('se-' + k + '-on'), on); sePut($('se-' + k + '-lan'), lan); sePut(p, on ? v[k] : keep.get('port-' + k) || p.defaultValue);
    seOff($('se-' + k + '-on'), shut); seOff($('se-' + k + '-lan'), shut || on); seOff(p, shut || on);
    $('se-' + k + '-lan').parentElement.title = on && !shut ? 'Switch the server off to change it.' : '';
    const good = seNumber(p, 1, 65535) !== null, a = seAddress(k, on, lan, p.value.trim());
    sePut($('se-' + k + '-addr'), good ? a.text : ''); seOff($('se-' + k + '-copy'), !good);
    $('se-' + k + '-more').hidden = !a.more.length; put($('se-' + k + '-more'), 'The computer also has: ' + a.more.join(', '));
    if (q) { put(state, q.state); state.className = 'sestate' + (q.error ? ' alert' : ''); }
    if (q && q.clients) seClients(k);
  }
  const hidden = v.hide_position === 'yes', sent = v.sentences.split(',');
  document.querySelectorAll('[data-sent]').forEach(e => { sePut(e, sent.includes(e.dataset.sent)); seOff(e, shut || (e.dataset.sent === 'GLL' && v.position === 'none')); });
  $('se-poshid').hidden = !hidden; seOff($('se-position'), shut || hidden);

  seChoices($('se-conn'), v.auto_connect); seChoices($('se-time-prof'), v.auto_time_profile);
  sePut($('se-conn-on'), !!v.auto_connect); sePut($('se-serial'), v.auto_connect_serial);
  if (v.auto_connect) sePut($('se-conn'), v.auto_connect);
  sePut($('se-time-on'), !!(v.auto_time && v.auto_time_profile));
  if (v.auto_time) sePut($('se-time'), v.auto_time.padStart(5, '0'));
  if (v.auto_time_profile) sePut($('se-time-prof'), v.auto_time_profile);
  for (const id of ['se-conn-on', 'se-serial', 'se-conn', 'se-time-on', 'se-time', 'se-time-prof']) seOff($(id), shut);
  $('se-noprof').hidden = !sePro || !!sePro.length;

  put($('se-run'), seSet.run || 'none. For safety it can only be set in the configuration of the service (run=).');
  if (seSet.run) $('se-run').title = 'It can only be changed in the configuration of the service (run=).';
  for (const k of ['heartbeat', 'output_off_after']) {
    const on = v[k] !== 'off';
    sePut($('se-' + k + '-on'), on); if (on) sePut($('se-' + k), v[k]);
    seOff($('se-' + k + '-on'), shut); seOff($('se-' + k), shut);
  }
  seOff(document.querySelector('[data-set=report_send]'), shut || v.report === 'off'); seOff($('se-hook'), !v.webhook && !$('se-webhook').value.trim());
  if (seSrv) { put($('se-auto-state'), seSrv.auto.state); put($('se-al-state'), seSrv.alerts.state); put($('se-rep-state'), seSrv.reports.last ? 'Last report: ' + seSrv.reports.last : ''); }

  sePut($('se-ro'), v.readonly === 'yes'); sePut($('se-hide'), hidden); sePut($('se-hist'), v.history === 'on');
  seOff($('se-ro'), shut || locked('readonly')); seOff($('se-hide'), shut || locked('hide_position')); seOff($('se-hist'), shut);
  $('se-lock').hidden = shut || !(seSet.locked || []).length;
  put($('se-lock'), (seSet.locked || []).map(k => k + '=yes').join(' and ') + ' is in the configuration of the service. It can only be switched off there.');
  seNav();
}
/* The NTP page is in the menu unless it is unticked on Settings in this browser, and always when the server runs. */
function seNav() {
  const b = document.querySelector('nav [data-to=ntp]'), on = !!seSet && seSet.settings.ntp !== 'off';
  if (b) b.hidden = !(keep.get('ntp') !== 'no' || on || page === 'ntp');
  $('se-ntpmenu').checked = keep.get('ntp') !== 'no' || on;
}

/* ---- What the user changes ---- */
document.querySelectorAll('[data-set]').forEach(e => {
  const k = e.dataset.set, back = () => { delete e.dataset.dirty; seFill(); };
  e.addEventListener('input', () => seDirty(e));
  e.addEventListener('keydown', ev => { if (ev.key === 'Escape' && e.tagName === 'INPUT' && e.type !== 'checkbox') { back(); seSay(e, ''); } });
  e.addEventListener('change', async () => {
    if (!seSet) return;
    seDirty(e);
    let val = e.type === 'checkbox' ? e.checked ? 'yes' : 'no' : e.value.trim();
    if (e.dataset.hi) {
      const lo = +e.dataset.lo, hi = +e.dataset.hi, n = seNumber(e, lo, hi);
      if (n === null) { seSay(e, k === 'delay' ? "'" + e.value + "' is not a correction (" + lo + ' to ' + hi + ' ms). Still using ' + seSet.settings.delay + ' ms.' : "'" + e.value + "' is not a whole number from " + lo + ' to ' + hi + ': ' + seSet.settings[k] + ' is still used.', true); return; }
      val = String(n);
    }
    if (val === seSet.settings[k]) { back(); seSay(e, ''); return; }
    const ok = await sePost(e, { [k]: val }, [e], val ? '' : k);
    if (ok && k === 'report_send' && val === 'yes' && !seSet.settings.webhook) seSay(e, 'The figures go to the webhook: type its address above.', true);
  });
});
for (const k of seKinds) {
  const on = $('se-' + k + '-on'), lan = $('se-' + k + '-lan'), port = $('se-' + k + '-port'), copy = $('se-' + k + '-copy');
  on.onchange = async () => {
    const n = on.checked ? sePort(k) : 0;
    if (n === null) { on.checked = false; return; }
    seDirty(on);
    if (await sePost(on, { [k]: n ? String(n) : 'off' }, [on, port])) seSay(on, '');      /* the line above says how it goes */
  };
  lan.onchange = async () => {
    seDirty(lan);
    if (lan.checked && !await sure('Allow other computers?', 'Anyone on the network of the service can use the ' + seNames[k] + ', with no password' + ({ nmea: ', and gets the position as set here', ubx: ', and gets the exact position' }[k] || '') + '.', 'Allow')) { lan.checked = false; delete lan.dataset.dirty; return; }
    sePost(lan, { [k + '_lan']: lan.checked ? 'yes' : 'no' });
  };
  port.oninput = () => { seDirty(port); seFill(); };
  port.onchange = () => { const n = sePort(k); if (n !== null) { keep.set('port-' + k, n); delete port.dataset.dirty; seSay(port, ''); } };
  copy.onclick = async () => {
    const a = $('se-' + k + '-addr');
    let ok = false;
    try { await navigator.clipboard.writeText(a.value); ok = true; }                      /* only with https or on the computer itself */
    catch (e) { a.select(); try { ok = document.execCommand('copy'); } catch (x) { } copy.focus(); }
    put(copy, ok ? 'Copied' : 'Copy failed');
    setTimeout(() => put(copy, 'Copy'), 1500);
  };
}
document.querySelectorAll('[data-sent]').forEach(e => {
  e.onchange = () => {
    const all = [...document.querySelectorAll('[data-sent]')], list = all.filter(q => q.checked).map(q => q.dataset.sent);
    if (!list.length) { e.checked = true; seSay(e, 'One sentence has to stay. To send nothing, switch the server off.', true); return; }
    all.forEach(seDirty);
    sePost(e, { sentences: list.join(',') }, all);
  };
});

/* Automatic profiles */
const seConn = $('se-conn-on'), seTime = $('se-time-on');
/* With several devices the service only writes to the one that is named: said before anything is asked. */
const seNeeds = () => devs && devs.several && !$('se-serial').value.trim() ? 'Several devices are known here: write the serial number of the device first.' : '';
async function seConnect(e) {
  const name = $('se-conn').value, had = seSet && seSet.settings.auto_connect, serial = $('se-serial').value.trim();
  seDirty(e);
  if (!seConn.checked) { if (e === seConn) sePost(e, { auto_connect: null }, [e], 'auto_connect'); return; }
  if (!name) { seConn.checked = !!had; if (e === seConn) delete e.dataset.dirty; seSay(e, 'Choose a profile first.', true); return; }
  if (seNeeds()) { seConn.checked = !!had; if (e === seConn) delete e.dataset.dirty; seSay(e, seNeeds(), true); return; }
  if (await sure('Load profile ' + name + (had ? '?' : ' now?'), had ? 'From now on it is written to the device, without asking, whenever the service opens it.'
    : 'It is written to the device at once, and from then on, without asking, whenever the service opens it. Frequency, output and drive can change.', 'Load'))
    { if (await sePost(e, { auto_connect: name, auto_connect_serial: serial }, [seConn, $('se-conn'), $('se-serial')])) setTimeout(() => seLoad('servers').catch(() => { }), 3000); }
  else { delete seConn.dataset.dirty; if (had) delete $('se-conn').dataset.dirty; seFill(); }
}
async function seDaily(e) {
  const name = $('se-time-prof').value, at = $('se-time').value, had = seSet && seSet.settings.auto_time && seSet.settings.auto_time_profile;
  seDirty(e);
  if (!seTime.checked) { if (e === seTime) sePost(e, { auto_time: null, auto_time_profile: null }, [e], 'auto_time'); return; }
  const no = !at ? 'Write the time as HH:MM, for example 06:00.' : !name ? 'Choose a profile first.' : seNeeds();
  if (no) { seTime.checked = !!had; if (e === seTime) delete e.dataset.dirty; seSay(e, no, true); return; }
  if (await sure('Load profile ' + name + ' every day at ' + at + '?', 'It is written to the device without asking, at this local time of the service\'s computer. Frequency, output and drive can change.', 'Load'))
    sePost(e, { auto_time: at, auto_time_profile: name }, [seTime, $('se-time'), $('se-time-prof')]);
  else { for (const q of had ? [seTime, $('se-time'), $('se-time-prof')] : [seTime]) delete q.dataset.dirty; seFill(); }
}
seConn.onchange = () => seConnect(seConn);
$('se-conn').onchange = () => seConnect($('se-conn'));
$('se-serial').oninput = () => seDirty($('se-serial'));
$('se-serial').onchange = () => { const e = $('se-serial'), t = e.value.trim(); if (seSet && t !== seSet.settings.auto_connect_serial) sePost(e, { auto_connect_serial: t }, [e], t ? '' : 'auto_connect_serial'); else delete e.dataset.dirty; };
seTime.onchange = () => seDaily(seTime);
$('se-time-prof').onchange = () => seDaily($('se-time-prof'));
$('se-time').oninput = () => seDirty($('se-time'));
$('se-time').onblur = () => { const v = seSet && seSet.settings; if ($('se-time').dataset.dirty && v && seTime.checked && $('se-time').value !== v.auto_time) seDaily($('se-time')); };      /* not with every digit */

/* Alerts */
for (const [k, lo, hi] of [['heartbeat', 1, 168], ['output_off_after', 1, 1440]]) {
  const on = $('se-' + k + '-on'), box = $('se-' + k);
  const save = async e => {
    const n = seNumber(box, lo, hi);
    seDirty(e);
    if (n === null && (on.checked || e === box)) {
      if (e === on) { on.checked = false; delete on.dataset.dirty; }
      seSay(e, "'" + box.value + "' is not a whole number from " + lo + ' to ' + hi + (seSet && seSet.settings[k] !== 'off' ? ': ' + seSet.settings[k] + ' is still used.' : '.'), true);
      return;
    }
    if (e === box && !on.checked) { seSay(e, ''); return; }
    if (k === 'output_off_after' && on.checked && !await sure('Switch the output off after a long loss of lock?', 'After ' + n + ' minutes without PLL lock whatever is connected loses its reference, until the output is switched on again.', 'Yes, switch it off')) {
      delete on.dataset.dirty; if (seSet && seSet.settings[k] !== 'off') delete box.dataset.dirty; seFill(); return;
    }
    sePost(e, { [k]: on.checked ? String(n) : 'off' }, on.checked ? [on, box] : [on]);
  };
  on.onchange = () => save(on);
  box.oninput = () => seDirty(box);
  box.onchange = () => save(box);
}
$('se-webhook').addEventListener('input', seFill);
$('se-hook').onclick = async () => {
  const b = $('se-hook'), w = $('se-webhook');
  while (seBusy) await new Promise(r => setTimeout(r, 100));                               /* leaving the box saves it */
  if (w.dataset.dirty) return;                                                            /* the address was refused: that is said already */
  if (!await seSend(b, 'webhook-test', {}, 'Sending...')) return;
  for (let i = 0; i < 35 && page === 'alerts'; i++) {
    await seLoad('servers').catch(() => { });
    if (seSrv && !/Sending\.\.\.$/.test(seSrv.alerts.state)) break;
    await new Promise(r => setTimeout(r, 1000));
  }
  seSay(b, '');
};
let seReport = null;
$('se-now').onclick = async () => {                    /* the chosen kind, or the month while the reports are off */
  const b = $('se-now'), kind = $('se-report').value === 'week' ? 'week' : 'month';
  seSay(b, 'Writing the report...'); b.disabled = true;
  try {
    const j = await api('run', { command: 'report --period ' + kind });
    let r = { running: true, text: '' }, text = '';
    if (!j.ok) throw new Error(j.text);
    for (let i = 0, from = 0; i < 120 && (r.running || r.next > from); i++) {
      if (i) await new Promise(q => setTimeout(q, 250));
      from = r.next || 0;
      r = await api('job?id=' + j.job + '&from=' + from);
      text += r.text || '';
    }
    if (r.running || r.exit_code) throw new Error(text.trim() || 'The report was not made.');
    seReport = { name: 'report-' + kind + '-' + new Date().toISOString().slice(0, 10) + '.txt', text };
    put($('se-rep-text'), text.trim()); $('se-rep').hidden = false;
    seSay(b, 'Report of this ' + kind + ' so far.');
  } catch (e) { seSay(b, e.message || 'No answer from the service.', true); }
  b.disabled = false;
};
$('se-rep-save').onclick = () => {
  const a = el('a'), u = URL.createObjectURL(new Blob([seReport.text], { type: 'text/plain' }));
  a.href = u; a.download = seReport.name; a.click();
  setTimeout(() => URL.revokeObjectURL(u), 10000);
};
$('se-rep-close').onclick = () => { $('se-rep').hidden = true; seSay($('se-now'), ''); $('se-now').focus(); };

/* Settings: behind the card for the appearance */
$('se-set').hidden = false;
document.querySelector('[data-page=settings] .card').after(...$('se-set').children);
$('se-set').remove();
$('se-ro').onchange = async () => {
  const e = $('se-ro');
  seDirty(e);
  if (!e.checked && !await sure('Allow changes again?', 'Whoever logs in here can change frequency, output, drive and registers of the device.', 'Allow')) { e.checked = true; delete e.dataset.dirty; return; }
  if (await sePost(e, { readonly: e.checked ? 'yes' : 'no' })) ask();
};
$('se-hide').onchange = async () => {
  const e = $('se-hide'), v = seSet && seSet.settings, body = { hide_position: e.checked ? 'yes' : 'no' };
  seDirty(e);
  if (!v) return;
  if (e.checked && v.ubx !== 'off') {                  /* the bridge passes the position on; it comes back with it, as in the app */
    if (!await sure('Hide the position?', 'The UBX bridge is switched off as well, because its data contains the position. It comes back when the position is shown again.', 'Hide')) { e.checked = false; delete e.dataset.dirty; return; }
    keep.set('ubxback', v.ubx); body.ubx = 'off';
  } else if (!e.checked) {
    const port = keep.get('ubxback');
    if (!await sure('Show the position again?', 'It is on the pages and at the NMEA server from then on' + (port ? ', and the UBX bridge starts again' : '') + '.', 'Show')) { e.checked = true; delete e.dataset.dirty; return; }
    if (port && v.ubx === 'off') body.ubx = port;
  }
  if (await sePost(e, body)) {
    if (!e.checked) keep.set('ubxback', '');
    else if ($('ouout').childElementCount > 1) $('ouout').append(el('div', 'oudim', 'The position is hidden from now on. Text that is already in this pane can still contain it; clear empties the pane.\n'));
    hist = {}; ask();
  }
};
$('se-hist').onchange = async () => {
  const e = $('se-hist');
  seDirty(e);
  if (!e.checked && !await sure('Stop keeping the history?', 'The service records nothing more for the graphs. What is saved stays.', 'Stop')) { e.checked = true; delete e.dataset.dirty; return; }
  if (await sePost(e, { history: e.checked ? 'on' : 'off' })) { hist = {}; ask(); }
};
$('se-clear').onclick = async () => {
  if (!await sure('Clear history', 'Delete the saved history and clear the graphs? This cannot be undone.', 'Delete')) return;
  if (await seSend($('se-clear'), 'history-clear', { sure: true }, 'Clearing...')) hist = {};
};
$('se-ntpmenu').onchange = async () => {
  const e = $('se-ntpmenu'), show = e.checked, runs = seSet && seSet.settings.ntp !== 'off';
  if (!show && runs) {
    if (!seSet.editable) { e.checked = true; seSay(e, 'The NTP server runs. ' + seSet.why, true); return; }
    if (!await sure('Hide the page and stop the NTP server?', 'Computers that use it get no time any more.', 'Stop')) { e.checked = true; return; }
    if (!await sePost(e, { ntp: 'off' })) return;
  }
  keep.set('ntp', show ? 'yes' : 'no'); seNav();
};

/* ---- Alerts on every page ---- */
let seAudio = null, seKnown = null, seTold = false;
const seTitle = document.title;
function seBeep() {
  try {
    seAudio = seAudio || new (window.AudioContext || window.webkitAudioContext)();
    if (seAudio.state === 'suspended') seAudio.resume();
    [[0, 880], [.22, 660], [.44, 880]].forEach(([at, hz_]) => {
      const o = seAudio.createOscillator(), g = seAudio.createGain(), t = seAudio.currentTime + at;
      o.frequency.value = hz_; o.connect(g); g.connect(seAudio.destination);
      g.gain.setValueAtTime(0, t); g.gain.linearRampToValueAtTime(.25, t + .02); g.gain.linearRampToValueAtTime(0, t + .19);
      o.start(t); o.stop(t + .2);
    });
  } catch (e) { }
}
/* A browser lets a page be heard only after a click or a key in it. */
for (const ev of ['pointerdown', 'keydown']) document.addEventListener(ev, () => {
  if (keep.get('sound') !== 'yes' || (seAudio && seAudio.state === 'running')) return;
  try { seAudio = seAudio || new (window.AudioContext || window.webkitAudioContext)(); seAudio.resume(); } catch (e) { }
});
const seBox = el('div', '');
seBox.id = 'senotice';
seBox.setAttribute('role', 'log'); seBox.setAttribute('aria-live', 'assertive'); seBox.setAttribute('aria-label', 'New alerts');
$('app').append(seBox);
const seGone = el('button', '', 'Close'), seLines = el('div', ''), seCard = el('div', 'card', seLines, el('div', 'row', seGone, el('a', 'sebtn', 'Events')));
let seHide = 0;
const seClose = () => { seCard.hidden = true; seLines.replaceChildren(); };
seGone.type = 'button'; seGone.onclick = seClose;
seCard.querySelector('a').href = '#events'; seCard.querySelector('a').addEventListener('click', seClose);
seCard.hidden = true;
seBox.append(seCard);
/* One box for all that is new, the last four lines of it. It stays until it is closed, or for 12 s when it holds nothing bad. */
function seNotice(raised, text) {
  if (keep.get('nonotice') === 'yes') return;
  seLines.append(el('p', raised ? 'alert' : '', text));
  while (seLines.children.length > 4) seLines.firstChild.remove();
  const bad = !!seLines.querySelector('.alert');
  seCard.className = 'card' + (bad ? ' bad' : ''); seCard.hidden = false;
  clearTimeout(seHide);
  if (!bad) seHide = setTimeout(seClose, 12000);
}
function seFlag(on) { document.title = (on ? '(!) ' : '') + seTitle; }
document.addEventListener('visibilitychange', () => { if (!document.hidden) seFlag(false); });
/* With every new state of the service: what its list of alerts has more than before. The first list is what was there already. */
function seAlerts() {
  const a = live.status.last_alerts || [], at = seKnown && seKnown.length ? a.findIndex(q => q.text === seKnown[0]) : -1, news = !seKnown ? [] : at < 0 ? a : a.slice(0, at);
  if (!seSet) seLoad('settings').catch(() => { });     /* once: is the NTP page in the menu? */
  if (page !== seLast) seLast = '';
  seKnown = a.map(q => q.text);
  if (seTold) { seTold = false; seNotice(false, 'The service answers again.'); }
  if (!news.length) return;
  evAt = 0;
  news.slice(0, 3).reverse().forEach(q => seNotice(q.raised, q.text));
  if (news.some(q => q.raised)) { if (document.hidden) seFlag(true); if (keep.get('sound') === 'yes') seBeep(); }
}
setInterval(() => {                                    /* the service gone is an alert too: it ends when the device is unplugged */
  if (!inside || seTold || $('lost').hidden || Date.now() - seen < 30000) return;
  seTold = true;
  if (document.hidden) seFlag(true);
  seNotice(true, 'No answer from the service since ' + when(seen / 1000) + '.');
  if (keep.get('sound') === 'yes') seBeep();
}, 5000);
$('se-sound').onchange = e => { keep.set('sound', e.target.checked ? 'yes' : ''); if (e.target.checked) seBeep(); };
$('se-try').onclick = seBeep;
$('se-note').onchange = e => keep.set('nonotice', e.target.checked ? '' : 'yes');

/* ---- Events ---- */
/* What the kinds of the event log are called here; the rest is Service. */
const types = { power: 'Power', signal: 'GPS', fix: 'GPS', lock: 'PLL', output: 'Changes', setting: 'Changes', web: 'Logins', alert: 'Alerts' };
let evs = [], evtype = '', evby = 'utc', evdown = true, evAt = 0, evKey = '';
/* A start with no stop before it: the run had been cut off. Versions before 1.1 did not say so, and their start has the time of a clock
   that was not set yet; the next event with a later time gives a better one. */
function cuts(list) {
  const old = list.slice().reverse(), out = [];
  let run = false, last = 0;
  old.forEach((e, i) => {
    if (e.source === 'service' && e.kind === 'start') {
      const after = old.slice(i + 1), end = after.findIndex(q => q.kind === 'start'), rest = end < 0 ? after : after.slice(0, end), next = rest.find(q => q.utc > last);
      if (run && next && !rest.some(q => q.kind === 'power' || / was cut off/.test(q.text)))
        out.push({ utc: next.utc, source: 'service', kind: 'power', alert: true, text: 'before this time the computer or the service went off without a shutdown (seen from this log)' }), next.cut = out[out.length - 1];
      run = true;
    } else if (e.source === 'service' && e.kind === 'stop') run = false;
    last = Math.max(last, e.utc);
  });
  return list.flatMap(e => e.cut ? [e, e.cut] : [e]);      /* newest first: what came before stands below */
}
function evdraw() {
  const count = {};
  evs.forEach(e => { count[e.type] = (count[e.type] || 0) + 1; });
  if (evtype && !count[evtype]) evtype = '';
  const at = document.activeElement && document.activeElement.dataset.ev;
  $('evtypes').replaceChildren(...[''].concat(Object.keys(count).sort()).map(t => {
    const b = el('button', 'chip', (t || 'All') + ' ' + (t ? count[t] : evs.length));
    b.type = 'button'; b.dataset.ev = 't' + t; b.setAttribute('aria-pressed', String(t === evtype)); b.onclick = () => { evtype = t; evdraw(); };
    return b;
  }));
  $('evhead').replaceChildren(...[['utc', 'Time'], ['type', 'Type'], ['source', 'From'], ['text', 'What']].map(([k, name]) => {
    const b = el('button', '', name + (evby === k ? evdown ? ' \u2193' : ' \u2191' : '')), h = el('th', '', b);
    b.type = 'button'; b.dataset.ev = 'h' + k; b.title = 'Sort by ' + name.toLowerCase();
    if (evby === k) h.setAttribute('aria-sort', evdown ? 'descending' : 'ascending');
    b.onclick = () => { evdown = evby === k ? !evdown : k === 'utc'; evby = k; evdraw(); };
    return h;
  }));
  const list = evs.filter(e => !evtype || e.type === evtype);
  if (evby !== 'utc') list.sort((a, b) => (evdown ? -1 : 1) * a[evby].localeCompare(b[evby]) || a.n - b.n); else if (!evdown) list.reverse();
  $('evrows').replaceChildren(...list.map(e => el('tr', e.alert ? 'alert' : '', el('td', '', when(e.utc)), el('td', '', e.type), el('td', '', e.source), el('td', '', e.text))));
  if (at) { const b = document.querySelector('[data-ev="' + at + '"]'); if (b) b.focus(); }
}
async function events() {
  evAt = Date.now();
  let j = null;
  try { j = await api('eventlist?n=500'); } catch (e) { }
  if (!j || !j.events) { put($('evnote'), (j && j.text) || 'The service does not answer.'); return; }
  put($('evnote'), !j.readable ? 'The event log cannot be read.' : !j.events.length ? 'No events yet.' : (j.events.length >= 500 ? 'The newest 500 events.' : j.events.length + ' event' + (j.events.length === 1 ? '.' : 's.')) + ' A click on a heading sorts.');
  const key = JSON.stringify([j.events.length, j.events[0], keep.get('zone')]);
  if (key === evKey) return;                           /* nothing new: the table stays as it is */
  evKey = key;
  evs = cuts(j.events).map((e, n) => Object.assign(e, { n, type: types[e.kind] || 'Service' }));
  evdraw();
}
$('evread').onclick = events;

/* ---- The pages ---- */
draw.events = () => { if (seLast !== 'events') { seLast = 'events'; evAt = 0; } if (Date.now() - evAt > 15000 || evKey && !evKey.endsWith(JSON.stringify(keep.get('zone')) + ']')) events(); };
draw.nmea = () => seTick({ settings: 15000, servers: 2900 });
draw.automation = () => seTick({ settings: 15000, servers: 2900, profiles: 30000 });
draw.alerts = () => seTick({ settings: 15000, servers: 4900 });
let seChrAt = 0;
draw.ntp = () => {
  if (seLast !== 'ntp') seChrAt = 0;
  seTick({ settings: 15000, servers: 2900 });
  if (Date.now() - seChrAt >= 9900) seChrony();
  seNav();
};
async function seChrony() {
  seChrAt = Date.now();
  try {
    const c = (await api('clock?chrony=1')).chrony;
    if (!c) { seChrAt -= 8500; return; }               /* the first call only asks chrony */
    const rows = c.have_clients === 1 ? c.client : [];
    $('se-chrony').closest('.card').hidden = c.running === -3;                            /* chrony is for Linux */
    put($('se-chrony'), c.text.trim() + (c.running !== 1 ? '' : c.have_clients === 2 ? '\nchrony tells only root who asks for the time: sudo lbe-mini-gpsdo-control-cli chrony-status --clients'
      : c.have_clients !== 1 ? '' : !c.clients ? '\nNo computer has asked for the time.' : '\n' + c.clients + (c.clients === 1 ? ' computer has' : ' computers have') + ' asked for the time' + (c.clients > rows.length ? ', the first ' + rows.length + ':' : ':')));
    $('se-chr-tab').hidden = !rows.length;
    $('se-chr').replaceChildren(...rows.map(q => el('tr', '', el('td', '', q.name), el('td', '', q.requests), el('td', '', q.dropped), el('td', '', q.last_s < 0 ? 'not known' : span(q.last_s) + ' ago'))));
  } catch (e) { put($('se-chrony'), 'The service does not answer.'); }
}
const seSettings = draw.settings, seHome = draw.home;
draw.settings = () => {
  if (seSettings) seSettings();
  $('se-sound').checked = keep.get('sound') === 'yes'; $('se-note').checked = keep.get('nonotice') !== 'yes';
  seTick({ settings: 15000 });
};
let seClockAt = 0, seClock = [], seShown = '';
draw.home = () => {
  seHome();
  const d = live.status.device, p = live.position, q = live.plan, deg = (v, s) => Math.abs(v).toFixed(6) + '\u00b0 ' + s;
  const rows = [
    ['Device', !d.connected ? 'No device connected' : live.product + (d.serial ? ', serial ' + d.serial : '') + ', firmware ' + live.firmware],
    ['Position', live.position_hidden ? 'Hidden' : p ? deg(p.latitude, p.latitude < 0 ? 'S' : 'N') + ', ' + deg(p.longitude, p.longitude < 0 ? 'W' : 'E') + ', ' + p.altitude_m.toFixed(0) + ' m' : 'Unknown'],
    ['Running plan', d.connected && q ? 'GPS ref ' + q.gps_hz + ' Hz, N2 ' + q.n2.join(' x ') + ', VCO ' + (q.vco_hz / 1e9).toFixed(4) + ' GHz, N1 ' + q.n1.join(' x ') + ', BWSEL ' + q.bwsel : 'Unknown'],
    ...seClock];
  if (seShown !== JSON.stringify(rows)) { seShown = JSON.stringify(rows); $('sehome').replaceChildren(...rows.flatMap(r => [el('dt', '', r[0]), el('dd', '', r[1])])); }
  if (Date.now() - seClockAt < 4900) return;
  seClockAt = Date.now();
  api('clock').then(c => {
    const ms = c.offset_ms;
    seClock = [['Computer clock', !known(ms) ? 'Unknown' : (ms < 0 ? '' : '+') + ms.toFixed(1) + ' ms against GPS time (' + (c.correction_ms ? 'with the correction of ' + c.correction_ms + ' ms' : 'includes the USB delay') + ')'], ...(c.leap ? [['Leap second', c.leap]] : [])];
  }).catch(() => { });
};
