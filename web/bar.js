/* ---- The bar above every page: menu, device, full screen, appearance ---- */
Object.assign(paths, { nav: 'M4 5h16v14H4zM9.5 5v14M6.7 8.5v.01M6.7 11.5v.01', full: 'M14 4h6v6M20 4l-7 7M10 20H4v-6M4 20l7-7', unfull: 'M20 4l-7 7M13 5v6h6M4 20l7-7M5 13h6v6',
  look: 'M12 9a3 3 0 1 0 .01 0M10.3 3h3.4l.5 2.6 1.9 1.1 2.5-.9 1.7 3-2 1.7v2.2l2 1.7-1.7 3-2.5-.9-1.9 1.1-.5 2.6h-3.4l-.5-2.6-1.9-1.1-2.5.9-1.7-3 2-1.7v-2.2l-2-1.7 1.7-3 2.5.9 1.9-1.1z' });
const redraw = () => { if (live && inside) draw[page](); };

/* The menu can be out of the way altogether, and is in full screen; there the button brings it back for as long as that lasts. */
let fullOn = false, navOff = keep.get('nav') === 'off';
function navShow() {
  const b = $('navkey'), t = navOff ? 'Show the menu' : 'Hide the menu';
  $('app').classList.toggle('nonav', navOff);
  b.title = t; b.setAttribute('aria-label', t); b.setAttribute('aria-expanded', String(!navOff));
}
$('navkey').append(icon('nav'));
$('navkey').onclick = () => { navOff = !navOff; if (!fullOn) keep.set('nav', navOff ? 'off' : ''); navShow(); redraw(); };
function fullShow(on) {
  const b = $('full'), t = on ? 'Leave full screen (Esc)' : 'Full screen';
  fullOn = on; navOff = on || keep.get('nav') === 'off';
  $('app').classList.toggle('full', on);
  b.replaceChildren(icon(on ? 'unfull' : 'full')); b.title = t; b.setAttribute('aria-label', t); b.setAttribute('aria-pressed', String(on));
  navShow(); redraw();
}
/* A browser without it (iPhone) still gets the page without the menu. */
$('full').onclick = async () => {
  const on = !fullOn, r = document.documentElement;
  fullShow(on);
  try { if (on && r.requestFullscreen) await r.requestFullscreen(); else if (!on && document.fullscreenElement) await document.exitFullscreen(); } catch (e) { }
};
document.addEventListener('fullscreenchange', () => { if (!document.fullscreenElement && fullOn) fullShow(false); });

/* The choices are kept in this browser. "" is the usual value; the theme has its own rule, see theme(). */
const looks = { text: ['', 'small', 'large'], width: ['', 'wide'], cvd: ['', 'red-green', 'blue-yellow', 'contrast'] };
const lookNow = k => looks[k].includes(keep.get(k)) ? keep.get(k) : '';
function lookSet() {
  const d = document.documentElement.dataset;
  for (const k in looks) { const v = lookNow(k); if (v) d[k] = v; else delete d[k]; document.querySelector('input[name=look-' + k + '][value="' + v + '"]').checked = true; }
  textScale = { small: .88, large: 1.12 }[lookNow('text')] || 1;
}
function lookOpen(on) { $('looks').hidden = !on; $('look').setAttribute('aria-expanded', String(on)); if (on) document.querySelector('#looks input:checked').focus({ preventScroll: true }); }
$('look').append(icon('look'));
$('look').onclick = () => lookOpen($('looks').hidden);
$('lookhide').onclick = () => { lookOpen(false); $('look').focus(); };
$('looks').addEventListener('change', e => { keep.set(e.target.name.slice(5), e.target.value); theme(); });
document.addEventListener('click', e => { if (!$('looks').hidden && !$('looks').contains(e.target) && !$('look').contains(e.target)) lookOpen(false); });
document.addEventListener('keydown', e => {
  if (e.key !== 'Escape' || document.querySelector('dialog[open]')) return;
  if (!$('looks').hidden) { lookOpen(false); $('look').focus(); } else if (fullOn && !document.fullscreenElement) fullShow(false);
});

/* The devices that are connected. After a change of device the page is loaded anew: nothing of the other one can be left on it. */
let devs = null, devLast = '', devAt = 0, devAsk = false, devOver = null;
const devNow = () => live && live.status.device && live.status.device.serial || '';
function devShow() {
  const s = $('devsel'), now = devNow(), d = live.status.device, list = devs ? devs.devices.map(q => q.serial) : [];
  if (now && !list.includes(now)) list.unshift(now);
  const want = list.join('\n');
  if (s.dataset.list !== want) { s.dataset.list = want; s.replaceChildren(...list.map(q => { const o = el('option', '', q); o.value = q; return o; })); }
  if (document.activeElement !== s || !s.dataset.open) s.value = now;
  s.disabled = !devs || !devs.changeable || !!devOver;
  s.title = !devs ? '' : devs.why || (list.length > 1 ? list.length + ' devices are connected. Choose the one to use.' : 'One device is connected. Another one can be chosen here once it is plugged in.');
  const miss = devs && devs.missing;
  $('devkeep').hidden = !miss || !devs.changeable || !!devOver;
  const lost = devs && !devs.kept;                    /* the choice could not be written down */
  put($('devinfo'), miss ? miss + ' is not connected: this one is used until it is back' : lost ? 'The choice of the device could not be saved: it ends with the service' : live.product + ', firmware ' + live.firmware + (d.connected ? ', connected' : ', not connected') + (list.length > 1 ? ', one of ' + list.length + ' devices' : ''));
  $('devinfo').className = miss || lost ? 'wait' : d.connected ? '' : 'bad';
  $('devinfo').title = 'More on the About page';
}
async function devLook(fresh) {
  if (devAsk || (!fresh && Date.now() - devAt < 20000)) return;
  devAsk = true; devAt = Date.now();
  try { const j = await api('devices'); if (j.devices) { devs = j; if (live) devShow(); } } catch (e) { }
  devAsk = false;
}
/* With every answer to "live". true = the page is being loaded anew. */
function devSeen(before) {
  const now = devNow(), was = before || devLast;       /* also after a login: the service may have started anew with another one */
  if (now) devLast = now;
  if (was && now && was !== now) { location.reload(); return true; }
  if (devOver && Date.now() - devOver.at > 1500 && devs && !devAsk) {
    if (devs.error && devOver.asked) { put($('outsay'), devs.error + ' The device was not changed.'); devOver = null; }
    else if (Date.now() - devOver.at > 40000) { put($('outsay'), 'The device was not changed.'); devOver = null; }
    else devOver.asked = true;
    devAt = 0;
  }
  $('over').hidden = !devOver;
  devShow(); devLook();
  return false;
}
$('devsel').addEventListener('pointerdown', () => { $('devsel').dataset.open = '1'; devLook(Date.now() - devAt > 3000); });
$('devsel').addEventListener('blur', () => { delete $('devsel').dataset.open; if (live) devShow(); });
/* What ends with the change, for the question. */
async function devRuns() {
  let run = [];
  try { run = ((await api('jobs')).jobs || []).filter(j => j.running).map(j => j.command); } catch (e) { }
  return run.length ? 'This ends what is running now: ' + run.join(', ') + '. ' : 'Running commands, antenna tests and recordings end. ';
}
$('devkeep').onclick = async () => {
  const now = devNow(), gone = devs.missing;
  if (!await sure('Keep using ' + now + '?', gone + ' is then no longer waited for, and the service stays with ' + now + '. ' + await devRuns() + 'Nothing is written to the device.', 'Keep')) return;
  $('devkeep').disabled = true; put($('outsay'), '');
  try {
    const j = await api('device', { serial: now });
    if (!j.ok) put($('outsay'), j.text);
    else for (let i = 0; i < 20; i++) {
      await new Promise(r => setTimeout(r, 1000));
      const q = await api('devices').catch(() => null);
      if (q && q.devices && !q.missing) { location.reload(); return; }
    }
  } catch (e) { put($('outsay'), 'The service does not answer. Nothing was changed.'); }
  $('devkeep').disabled = false; devLook(true);
};
$('devsel').onchange = async () => {
  const to = $('devsel').value, now = devNow();
  delete $('devsel').dataset.open;
  if (to === now || !await sure('Use the device ' + to + '?', 'The service changes over from ' + now + ' to ' + to + '. This page, the servers, the history and the alerts are then about ' + to + ', for everybody who uses this service. ' + await devRuns() + 'It takes a few seconds, and nothing is written to either device.', 'Change over')) { $('devsel').value = now; return; }
  put($('outsay'), '');
  try {
    const j = await api('device', { serial: to });
    if (!j.ok) { put($('outsay'), j.text); devShow(); return; }
    devOver = { to, at: Date.now() };
    put($('over'), 'Changing over to ' + to + '...'); $('over').hidden = false;
    devShow(); next(700);
  } catch (e) { put($('outsay'), 'The service does not answer. The device was not changed.'); devShow(); }
};
navShow(); fullShow(false);
