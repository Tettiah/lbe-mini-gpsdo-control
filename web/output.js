/* ---- Frequency, antenna test, Terminal, Help, About ----
   As in the Windows app the controls run commands of the program: POST run, whose output is read in pieces and also goes to the
   Terminal. Names of this part begin with ou. */
Object.assign(paths, { terminal: 'M3.5 5h17v14h-17zM7 9.5l3 2.5-3 2.5M12.5 15H17', help: 'M12 3a9 9 0 1 0 .01 0M9.3 9.5a2.7 2.7 0 1 1 4 2.4c-.9.5-1.3 1-1.3 2M12 17v.01',
  about: 'M12 3a9 9 0 1 0 .01 0M12 11v5.5M12 7.5v.01' });
const ouWait = ms => new Promise(r => setTimeout(r, ms));
const ouNet = () => inside ? 'No answer from the service. Look at what is running now before you try again.' : 'The login had ended: nothing was changed.';
function ouSay(id, text, how) { const e = $(id); e.className = 'ouline' + (how === 'bad' ? ' alert' : how === 'dim' ? ' dim' : ''); put(e, text || ''); }
/* 1 = the first drawing of this page since it was opened */
let ouAt = '';
function ouEnter(name) { const first = ouAt !== name; ouAt = name; return first; }
addEventListener('hashchange', () => { ouAt = ''; document.querySelectorAll('dialog[open][id^=ou]').forEach(d => d.close()); });
document.querySelectorAll('[data-ouclose]').forEach(b => { b.onclick = () => b.closest('dialog').close(); });
/* One question at a time. */
const ouSure = async (title, text, yes) => !$('ask').open && await sure(title, text, yes);
/* The status anew, after a change. */
async function ouFresh() {
  for (let i = 0; busy && i < 100; i++) await ouWait(100);      /* a poll from before the change */
  if (inside) await ask();
}
/* A plain call with its answer in one line: for what is no command. */
async function change(what, body, id = 'ouoresult') {
  ouSay(id, 'Working...', 'dim');
  try { const j = await api(what, body); ouSay(id, (j.text || '').trim() || (j.ok ? 'Done.' : 'It did not work.'), j.ok ? '' : 'bad'); await ouFresh(); return j.ok; }
  catch (e) { ouSay(id, ouNet(), 'bad'); return false; }
}
function ouDownload(url) { const a = el('a'); a.href = url; a.download = ''; document.body.append(a); a.click(); a.remove(); }
/* The clipboard of the browser is for HTTPS and this computer only; the older way works everywhere, but only right after a click. */
async function ouCopy(text, box) {
  try { if (navigator.clipboard && isSecureContext) { await navigator.clipboard.writeText(text); return true; } } catch (e) { }
  const t = el('textarea'), was = document.activeElement;
  t.value = text; t.style.cssText = 'position:fixed;top:0;opacity:0'; t.setAttribute('aria-hidden', 'true');
  (box || document.body).append(t);
  t.select();
  let done = false;
  try { done = document.execCommand('copy'); } catch (e) { }
  t.remove();
  if (was) was.focus();
  return done;
}

/* ---- Commands ---- */
const ouJobs = new Map(), ouQuiet = new Set(), ouBegan = new Map();      /* number: what the Terminal knows of it; those that it does not show; when it was started */
/* Reads a command's output until it has ended. on(new text, answer) also comes when there is nothing new. view: the page that shows
   it; behind another one it is asked for less often. */
async function ouWatch(job, on, view) {
  let at = 0, text = '', wait = 200, lost = 0;
  for (;;) {
    let j;
    try { j = await api('job?id=' + job + '&from=' + at); lost = 0; }
    catch (e) { if (!inside || ++lost > 20) throw e; await ouWait(1500); continue; }
    if (j.http !== 200) return { job, code: null, text, why: j.text || 'The service does not know this command any more.' };
    ouBegan.set(job, j.started_utc);
    text = (text + j.text).slice(-400000);
    const more = j.next - j.from > 32000;
    at = j.next;
    on((j.lost ? '[older lines were left out]\n' : '') + j.text, j);
    if (more) continue;
    if (!j.running) return { job, code: j.exit_code, text, file: j.file };
    wait = j.text ? 200 : Math.min(1000, wait * 1.5);
    await ouWait(document.hidden ? 5000 : view && page !== view ? Math.max(wait, 3000) : wait);
  }
}
/* Starts a command. Gives { job } or { why } (refused) or { no } (the question was answered with No). body: yes, file, profile. */
async function ouStart(command, body, title) {
  let j = await api('run', Object.assign({ command }, body));
  if (j.confirm) {
    if (!await ouSure(title || 'LBE-Mini GPSDO Control', j.confirm, 'Yes')) return { no: true };
    j = await api('run', Object.assign({ command }, body, { yes: true }));
  }
  return j.job ? { job: j.job } : { why: (j.text || 'The command was refused.').trim() };
}
const ouStop = job => api('stop', { job });

/* ---- The Terminal ---- */
const ouWords = /(NO SIGNAL|UNLOCKED|not available|ALERT)|(locked|Written and verified\.|Applied and verified[.:]|RECOVERED)/;
let ouHistory = [], ouPos = 0, ouCleared = 0;
/* One command there: its line, what it says, and how it ended. */
function ouBlock(command, job) {
  const box = $('ouout'), div = el('div'), rest = el('span');
  let part = '', size = 0;
  const keep_ = work => { const low = box.scrollHeight - box.scrollTop - box.clientHeight < 40; work(); if (low) box.scrollTop = box.scrollHeight; };
  const add = (cls, text) => { rest.before(el('span', cls, text)); size += text.length; };
  div.append(el('span', 'ouecho', 'lbe-mini-gpsdo-control-cli> ' + command + '\n'), rest);
  if (job) { div.dataset.job = job; }
  const after = job && [...box.children].find(q => +q.dataset.job > job);
  keep_(() => { if (after) after.before(div); else box.append(div); });
  const b = {
    div, command, stopped: false,
    say(cls, text) { keep_(() => add(cls, text + '\n')); },
    out(text) {
      if (!text) return;
      keep_(() => {
        const all = part + text, end = all.lastIndexOf('\n') + 1;
        part = all.slice(end);
        all.slice(0, end).split(ouWords).forEach((t, i) => { if (t) add(['', 'oubad', 'ougood'][i % 3], t); });
        put(rest, part);
        while (size > 400000 && div.childNodes.length > 2) { size -= div.childNodes[1].textContent.length; div.childNodes[1].remove(); }
        while (box.childElementCount > 60 && box.firstChild !== div) box.firstChild.remove();
      });
    },
    ended(r) {
      b.out(part && '\n');
      if (r.why) b.say('oubad', r.why);
      if (r.code) b.say('oudim', '[exit code ' + r.code + ']');
      if (r.file) keep_(() => { const a = el('a', '', 'Download ' + r.file.name + ' (' + (r.file.bytes < 10000 ? r.file.bytes + ' bytes' : Math.round(r.file.bytes / 1000) + ' kB') + ')'); a.href = 'api/v1/jobfile?id=' + r.job; a.download = r.file.name; rest.before(a, '\n'); });
    }
  };
  return b;
}
function ouButtons() {
  const all = [...ouJobs.values()].filter(b => b.running), open = all.filter(b => !b.stopped);
  $('oustop').disabled = !open.length;
  put($('ourunning'), all.length ? 'Running: ' + all.map(b => b.command + (b.stopped ? ' (told to stop)' : '')).join('; ') : '');
}
/* Follows a command that has been started, in the Terminal too. on: as for ouWatch(). */
async function ouFollow(job, command, on, view) {
  const b = ouBlock(command, job);
  ouJobs.set(job, b);
  b.running = true;
  ouButtons();
  let r;
  try { r = await ouWatch(job, (t, j) => { b.out(t); if (on) on(t, j); }, view || 'terminal'); }
  catch (e) { r = { job, code: null, text: '', why: 'No answer from the service: how the command ended is not known.' }; }
  b.running = false;
  b.ended(r);
  if (ouJobs.get(job) === b) ouJobs.set(job, { command, running: false });      /* not its text, which the pane drops some day */
  ouButtons();
  return r;
}
async function ouRun(line, body) {
  const bare = line.replace(/^(lbe-mini-gpsdo-control-cli|gpsdo-config-cli|minigps)(?= |$)/i, '').trim(), word = bare.split(' ')[0];
  if (/^(clear|cls)$/i.test(bare)) { ouClear(); return; }
  let s;
  try { s = await ouStart(line, body); } catch (e) { s = { why: ouNet() }; }
  if (!s.job) {
    const b = ouBlock(line);
    b.say(s.no ? '' : 'oubad', s.no ? 'Not changed.' : s.why);
    if (s.why && word === 'load' && !body && inside && !live.read_only) {      /* a file of this computer: the service cannot read it by itself */
      const f = el('button', '', 'Choose the file...');
      f.type = 'button'; f.onclick = () => ouPick(text => ouRun(line, { file: text }), t => b.say('oubad', t));
      b.div.append(f);
      $('ouout').scrollTop = $('ouout').scrollHeight;
    }
    return;
  }
  const r = await ouFollow(s.job, line), what = /^(plan|set) +(?:-\S+ +)*([^\s-]\S*)/.exec(bare);
  if (what && ouPlanOf(r.text).gps) { $('oufreq').value = what[2]; ouPreview(r.text); }      /* as there: the Frequency page follows */
  if (word === 'antenna') ouAntRead();
  if (/^(set|load|output|drive|reg|blink)$/.test(word)) { await ouFresh(); ouRunning(); }
}
function ouClear() { ouCleared = Math.max(0, ouCleared, ...ouJobs.keys()); ouJobs.forEach((b, k) => { if (!b.running) ouJobs.delete(k); }); $('ouout').replaceChildren(); }
/* What the service still knows: commands of other browsers, and one's own from before the page was loaded. */
async function ouOthers() {
  const most = Math.max(0, ...ouBegan.keys());
  let list;
  try { list = (await api('jobs')).jobs || []; } catch (e) { return; }
  /* The service has restarted: its numbers begin again. */
  if (list.some(j => ouBegan.has(j.id) && ouBegan.get(j.id) !== j.started_utc) || Math.max(0, ...list.map(j => j.id)) < most) {
    ouJobs.forEach((b, k) => { if (!b.running) ouJobs.delete(k); });
    ouQuiet.clear(); ouBegan.clear(); ouCleared = 0;
    document.querySelectorAll('#ouout [data-job]').forEach(e => { delete e.dataset.job; });
  }
  for (const j of list.reverse()) {
    if (j.id <= ouCleared || ouJobs.has(j.id) || ouQuiet.has(j.id)) continue;
    if (j.running) ouFollow(j.id, j.command);
    else await ouFollow(j.id, j.command);
  }
}
draw.terminal = () => {
  if (!ouEnter('terminal')) return;
  if ($('ouintro')) put($('ouintro'), 'lbe-mini-gpsdo-control-cli ' + live.status.version + ' terminal. Type help for the command list, clear to empty this pane.\n' +
    'Up/Down recall earlier commands; Ctrl+C or Stop ends a running status, log, watch, sky or antenna test.\n');
  $('ouout').scrollTop = $('ouout').scrollHeight;
  if (matchMedia('(pointer: fine)').matches) $('ouin').focus({ preventScroll: true });
  ouOthers();
};
$('ouform').addEventListener('submit', e => {
  e.preventDefault();
  const t = $('ouin').value.trim();
  if (!t) return;
  ouHistory = ouHistory.concat(t).slice(-32); ouPos = ouHistory.length;
  $('ouin').value = '';
  $('ouout').scrollTop = $('ouout').scrollHeight;
  ouRun(t);
});
async function ouStopLast() {
  const last = [...ouJobs].filter(([, b]) => b.running && !b.stopped).sort((a, b) => b[0] - a[0])[0];
  if (!last) return;
  last[1].stopped = true;
  ouButtons();
  try { const j = await ouStop(last[0]); if (!j.ok) throw new Error(j.text); } catch (e) { last[1].stopped = false; last[1].say('oubad', 'It could not be stopped: the service does not answer.'); ouButtons(); }
}
$('ouin').addEventListener('keydown', e => {
  if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
    e.preventDefault();
    if (!ouHistory.length) return;
    ouPos = Math.max(0, Math.min(ouHistory.length, ouPos + (e.key === 'ArrowUp' ? -1 : 1)));
    $('ouin').value = ouHistory[ouPos] || '';
    $('ouin').setSelectionRange(500, 500);
  } else if (e.ctrlKey && e.key.toLowerCase() === 'c' && e.target.selectionStart === e.target.selectionEnd && !$('oustop').disabled) { e.preventDefault(); ouStopLast(); }
  else if (e.ctrlKey && e.key.toLowerCase() === 'l') { e.preventDefault(); ouClear(); }
});
$('oustop').onclick = () => { ouStopLast(); $('ouin').focus(); };
$('oulist').onclick = () => { ouRun('help'); $('ouin').focus(); };

/* ---- Frequency: the plans ---- */
/* As the Windows app: spaces go, and so does a comma between thousands; a decimal comma stays and is refused. */
const ouClean = t => t.replace(/ /g, '').replace(/(\d),(?=\d{3}(?!\d))/g, '$1');
/* The numbers of a plan as plan, set and info print it. */
function ouPlanOf(t) {
  const m = re => (re.exec(t) || []).slice(1), g = m(/GPS reference +(\d+) Hz/), a = m(/N2 +(\d+ x \d+) +-> +Fosc = ([\d.]+) GHz/), b = m(/N1 +(\d+ x \d+)/), w = m(/BWSEL +(\d+)/), o = m(/Output +([\d.]+) Hz/);
  return { gps: g[0], n2: a[0], vco: a[1], n1: b[0], bw: w[0], hz: o[0] };
}
function ouPlanShow(id, head, p, note) {
  const row = (k, v) => [el('dt', '', k), el('dd', '', v)];
  $(id).replaceChildren(el('h3', '', head), p && p.gps ? el('dl', '', ...row('Output', hz(+p.hz)), ...row('GPS ref', p.gps + ' Hz'), ...row('N2', p.n2 + ', VCO ' + (+p.vco).toFixed(4) + ' GHz'), ...row('N1', p.n1 + ', BWSEL ' + p.bw)) : el('p', 'dim', note));
}
function ouPreview(t) {
  const p = ouPlanOf(t), off = /off by (\S+ Hz \([^)]*\))/.exec(t), range = /\((in-spec|extended) VCO range\)/.exec(t);
  ouPlanShow('oupreview', 'Preview' + (!p.gps ? '' : /outside the published/.test(t) ? ': OUTSIDE published 400 Hz-810 MHz' : off ? ': nearest, ' + off[1] : ': exact, ' + (range ? range[1] : '') + ' VCO range'), p, t.trim());
}
ouPlanShow('oupreview', 'Preview', null, 'Enter a frequency such as 10M, 28.8M or 1000 and press Calculate.');
/* The plan in the device, from what the service knows. */
let ouRan = '', ouRanAt = 0;
async function ouRunning() {
  const o = live && live.status.output;
  ouRan = o ? String(o.frequency_hz) : ''; ouRanAt = Date.now();
  if (!o) { ouPlanShow('ounow', 'Running on the device', null, live && live.status.device.connected ? '(reading...)' : '(no device connected)'); return; }
  let t = '';
  try { t = (await api('diagnostics')).text || ''; } catch (e) { return; }
  const m = /Output: .* ([\d.]+) Hz\nPlan: GPS (\d+) Hz, N31 (\d+), N2 (\d+) x (\d+), N1 (\d+ x \d+), BWSEL (\d+)/.exec(t);
  if (m) ouPlanShow('ounow', 'Running on the device', { hz: m[1], gps: m[2], n2: m[4] + ' x ' + m[5], vco: m[2] / m[3] * m[4] * m[5] / 1e9, n1: m[6], bw: m[7] });
  else ouPlanShow('ounow', 'Running on the device', null, '(reading...)');
}
/* What is in the box, calculated: the text that goes with a command, or '' and the reason stands in the result line. */
async function ouCalc() {
  const f = ouClean($('oufreq').value);
  if (!f) { $('oufreq').focus(); return ''; }
  try {
    const j = await api('plan', { frequency: f });
    ouPreview(j.text || '');
    ouSay('ouresult', j.ok ? '' : (j.text || '').trim(), 'bad');
    if (!j.ok) $('oufreq').focus();
    return j.ok ? f : '';
  } catch (e) { ouSay('ouresult', ouNet(), 'bad'); return ''; }
}

/* ---- Frequency: a change and its result line ---- */
const ouCh = { last: Promise.resolve(), job: 0, waits: false, queued: 0 };
/* The result line: of the output only the check and the lock; the plan itself is in the boxes. */
function ouResult(id, begins) {
  const s = { head: '', tail: begins, bad: false, part: '' };
  const show = () => ouSay(id, s.head + (s.head && s.tail ? ' ' : '') + s.tail, s.bad ? 'bad' : '');
  show();
  return {
    line(l) {
      if (!l || s.bad) return;
      if (/^Read-back/.test(l)) { s.bad = true; s.tail = l; }
      else if (/verified[.:]/.test(l)) { s.head = l; s.tail = ''; }
      else if (/not locked yet/.test(l)) s.tail = 'Waiting for the PLL to lock, ' + l.trim() + '.';
      else if (/^ |:$/.test(l)) return;
      else s.tail = l;
      show();
    },
    out(t) { const all = (s.part + t).split('\n'); s.part = all.pop(); all.forEach(l => this.line(l)); },
    end(r) {
      this.out('\n');
      if (r.why || r.code) { s.bad = true; if (r.why) { s.head = ''; s.tail = r.why; } else if (/\.\.\.$/.test(s.tail)) s.tail = 'Not done; the Terminal says why.'; }
      show();
    }
  };
}
/* A change that was confirmed. It ends the wait of the one before for the lock: that has been written and checked, and an output
   that is to go off must not stay on for so long. */
function ouChange(command, o) {
  const run = async () => {
    const r = ouResult(o.at, o.begins);
    ouSay(o.at === 'ouresult' ? 'ouoresult' : 'ouresult', '');
    try {
      const s = await ouStart(command, Object.assign({ yes: true }, o.body));
      if (!s.job) { r.end({ why: s.why }); ouBlock(command).say('oubad', s.why); return; }
      ouCh.job = s.job;
      r.end(await ouFollow(s.job, command, t => {
        r.out(t);
        if (/Waiting for the PLL/.test(t)) { ouCh.waits = true; ouFresh().then(ouRunning); if (ouCh.queued) ouStop(s.job).catch(() => { }); }
      }, 'freq'));
    } catch (e) { r.end({ why: ouNet() }); }
    finally { ouCh.job = 0; ouCh.waits = false; await ouFresh(); ouRunning(); }
  };
  if (ouCh.waits) ouStop(ouCh.job).catch(() => { });
  ouCh.queued++;
  return ouCh.last = ouCh.last.then(() => { ouCh.queued--; return run(); }).catch(() => { });
}
let ouAsks = 0;      /* output and drive show what was chosen until it is decided */
async function ouDecide(work) { ouAsks++; try { await work(); } finally { ouAsks--; if (live && page === 'freq') draw.freq(); } }
$('ouon').onchange = e => ouDecide(async () => {
  const on = e.target.checked;
  if (await ouSure('Output', on ? 'Turn the output on?' : 'Turn the output OFF? The signal at the output stops straight away.', on ? 'Turn on' : 'Turn off'))
    await ouChange('output ' + (on ? 'on' : 'off'), { at: 'ouoresult', begins: 'Writing the setting...' });
});
$('oudrive').onchange = e => ouDecide(async () => {
  const s = e.target, ma = s.value;
  if (await ouSure('Drive', 'Set the drive to ' + ma + ' mA (' + s.options[s.selectedIndex].text.split('mA ')[1] + ' at 10 MHz)?', 'Set'))
    await ouChange('drive ' + ma, { at: 'ouoresult', begins: 'Writing the setting...' });
});
$('oublink').onchange = e => ouDecide(async () => { const on = e.target.checked; if (await change('blink', { on })) ouSay('ouoresult', on ? 'The front LED blinks.' : 'The front LED no longer blinks.'); });
$('ouff').addEventListener('submit', e => { e.preventDefault(); ouCalc(); });
let ouWriting = false;
$('ouwrite').onclick = async () => {
  if (ouWriting) return;
  ouWriting = true;
  try {
    const f = await ouCalc();
    if (!f) return;
    const q = await api('run', { command: 'set ' + f });      /* asks, and says when only the closest can be had */
    if (!q.confirm) { ouSay('ouresult', q.text || 'The command was refused.', 'bad'); return; }
    if (await ouSure('Write frequency plan', q.confirm + ' The output changes frequency straight away.', 'Write to device')) ouChange('set ' + f, { at: 'ouresult', begins: 'Writing the frequency plan...' });
  } catch (e) { ouSay('ouresult', ouNet(), 'bad'); }
  finally { ouWriting = false; }
};
/* The factory plan itself (VCO 6.1 GHz), loaded as a profile: a search for 10 MHz finds another plan. */
$('oufactory').onclick = async () => {
  if (await ouSure('Factory defaults', 'Restore the factory settings? Output on, 32 mA drive, 10 MHz.', 'Restore'))
    ouChange('load factory.ini', { at: 'ouresult', begins: 'Loading the settings...', body: { file: 'output=on\ndrive=32\nfrequency=10000000\ngps_hz=97600\nn31=1\nn2_hs=10\nn2_ls=6250\nn1_hs=5\nnc1_ls=122\nnc2_ls=122\nbw=9\n' } });
};

/* ---- Other plans ---- */
let ouPlansNo = 0, ouPlansJob = 0, ouPlansFor = '';
$('ouplans').onclick = async () => {
  const f = await ouCalc(), d = $('ouplansd');
  if (!f || d.open || !inside) return;
  const no = ++ouPlansNo;
  ouPlansFor = f;
  put($('ouplansh'), 'Searching the plans for ' + f + '...'); put($('ouplansn'), '');
  $('ouplansb').replaceChildren(); $('ouplist').hidden = true; $('ouplansw').disabled = true;
  d.showModal();
  let r;
  try {
    const s = await ouStart('plans ' + f + ' -n 10');
    if (s.job) { ouQuiet.add(s.job); ouPlansJob = s.job; r = await ouWatch(s.job, () => { }, 'freq'); } else r = { why: s.why };
  } catch (e) { r = { why: 'The search could not be started: the service does not answer.' }; }
  if (no !== ouPlansNo || !d.open) return;
  ouPlansJob = 0;
  const lines = (r.text || '').split('\n'), rows = lines.map(l => /^(\*| ) +(\d+)  (\S+ Hz) +(\d+ x \d+) +(\d+ x \d+) +(\S+ GHz) +(\S+)/.exec(l)).filter(Boolean);
  if (!rows.length) { put($('ouplansh'), r.why || lines[0] || 'The search gave no answer.'); return; }
  const near = /^(\S+) Hz is not available; closest is (\S+) Hz, off by (\S+ Hz)/.exec(lines[0]), exact = /for (\S+) Hz/.exec(lines[0]);
  put($('ouplansh'), near ? near[1] + ' Hz is not available. Plans for the closest, ' + near[2] + ' Hz (' + near[3] + '), best first:' : (rows.length === 1 ? 'The only plan' : 'Plans') + ' for ' + (exact ? exact[1] : f) + ' Hz, best first:');
  const runs = rows.findIndex(q => q[1] === '*'), pick = Math.max(0, runs), may = !live.read_only && !!live.status.output;
  $('ouplansb').replaceChildren(...rows.map((q, i) => {
    const c = el('input'), n = el('label', '', c, ' ' + q[2] + (i === runs ? ' *' : ''));
    c.type = 'radio'; c.name = 'ouplan'; c.value = q[2]; c.checked = i === pick;
    const tr = el('tr', '', el('td', '', n), ...q.slice(3).map(t => el('td', '', t)));
    tr.onclick = () => { c.checked = true; };
    return tr;
  }));
  $('ouplist').hidden = false; $('ouplansw').disabled = !may;
  put($('ouplansn'), (runs >= 0 ? '* is the plan in the device. ' : '') + (live.read_only ? 'Read-only is on: no plan can be written.' : !may ? 'No device is connected: no plan can be written.' : 'Write to device writes the chosen plan; the output changes straight away.'));
  $('ouplansb').querySelector('input:checked').focus();
};
$('ouplansd').addEventListener('close', () => { ouPlansNo++; if (ouPlansJob) ouStop(ouPlansJob).catch(() => { }); ouPlansJob = 0; });
$('ouplansw').onclick = () => {      /* chosen and written in one step: no second question */
  const c = $('ouplansb').querySelector('input:checked');
  $('ouplansd').close();
  if (c) ouChange('set ' + ouPlansFor + ' --plan ' + c.value, { at: 'ouresult', begins: 'Writing the frequency plan...' });
};

/* ---- Presets and My frequencies ---- */
let ouFavs = [], ouMay = { editable: false, why: '' };
const ouUse = f => { $('oufreq').value = f; ouCalc(); };      /* fills the box and calculates; it never writes */
function ouButton(text, title, click) { const b = el('button', '', text); b.type = 'button'; b.title = title; b.onclick = click; return b; }
async function presets() {
  ouAt = '';
  if ($('oupresets').childElementCount) return;
  const j = await api('presets').catch(() => ({}));
  $('oupresets').replaceChildren(...(j.presets || []).map(p => ouButton(p.frequency, p.use, () => ouUse(p.frequency))));
}
/* name|frequency;...  with \ before a |, ; or \ of the name */
const ouFavText = list => list.map(f => [f.name, f.freq].map(t => t.replace(/[\\|;]/g, '\\$&')).join('|')).join(';');
const ouFavList = t => (t.match(/(?:\\.|[^;\\])+/g) || []).map(q => { const m = /^((?:\\.|[^|\\])*)\|(.*)$/.exec(q) || [0, q, '']; return { name: m[1].replace(/\\(.)/g, '$1'), freq: m[2].replace(/\\(.)/g, '$1') }; });
function ouFavShow() {
  const edit = ouButton('Edit...', ouMay.editable ? 'My frequencies' : ouMay.why, ouFavEdit);
  edit.disabled = !ouMay.editable;
  $('oufavs').replaceChildren(...ouFavs.map(f => ouButton(f.name, f.name + ': ' + f.freq, () => ouUse(f.freq))), edit);
  $('oufavwhy').hidden = ouMay.editable || !ouMay.why;
  put($('oufavwhy'), 'My frequencies cannot be edited: ' + ouMay.why);
}
async function ouFavRead() {
  try {
    const [s, p] = [await api('settings'), await api('prefs')];
    ouMay = { editable: !!s.editable, why: s.why || '', locked: (s.locked || []).includes('readonly') };
    ouFavs = ouFavList(p.favourites || '');
  } catch (e) { return; }
  ouFavShow();
  if (live && page === 'freq') ouState();
}
for (let i = 1; i <= 6; i++) for (const [k, what, n] of [['n', 'Name ', 24], ['f', 'Frequency ', 31]]) {
  const e = el('input'); e.id = 'oufav' + k + i; e.maxLength = n; e.autocomplete = 'off'; e.spellcheck = false; e.setAttribute('aria-label', what + i); $('oufavr').append(e);
}
async function ouFavEdit() {
  await ouFavRead();                                   /* another browser may have changed them */
  if (!inside || page !== 'freq' || !ouMay.editable || $('oufavd').open) return;
  for (let i = 1; i <= 6; i++) { const f = ouFavs[i - 1] || { name: '', freq: '' }; $('oufavn' + i).value = f.name; $('oufavf' + i).value = f.freq; }
  put($('oufavn'), '');
  $('oufavs').lastChild.focus();                       /* the button is a new one: the focus comes back to it */
  $('oufavd').showModal();
}
$('oufavf').addEventListener('submit', async e => {
  e.preventDefault();
  put($('oufavn'), '');
  const list = [], wrong = (i, k, t) => { put($('oufavn'), 'Line ' + i + ': ' + t); $('oufav' + k + i).focus(); }, had = ouFavs.map(f => f.freq);
  $('oufavs_').disabled = true;
  try {
    for (let i = 1; i <= 6; i++) {
      const name = $('oufavn' + i).value.trim(), freq = ouClean($('oufavf' + i).value);
      if (!name && !freq) continue;
      if (!freq) return wrong(i, 'f', 'the frequency is missing.');
      if (!name) return wrong(i, 'n', 'The button needs a name.');
      if ([...name].length > 24) return wrong(i, 'n', 'The name is too long: 24 characters at most.');
      if (!had.includes(freq)) { const j = await api('plan', { frequency: freq }); if (!j.ok) return wrong(i, 'f', (j.text || '').trim()); }
      list.push({ name, freq });
    }
    const j = await api('prefs', { favourites: ouFavText(list) });
    if (!j.ok) { put($('oufavn'), 'The buttons could not be saved: ' + j.text); return; }
    ouFavs = list;
    ouFavShow();
    $('oufavd').close();
    $('oufavs').lastChild.focus();
  } catch (x) { put($('oufavn'), 'The buttons were not saved: the service does not answer.'); }
  finally { $('oufavs_').disabled = false; }
});

/* ---- Profiles ---- */
let ouPicked = null;
function ouPick(done, bad) { ouPicked = { done, bad }; $('oufile').value = ''; $('oufile').click(); }
$('oufile').onchange = async () => {
  const f = $('oufile').files[0], p = ouPicked;
  if (!f || !p) return;
  if (f.size > 4095) { p.bad(f.name + ' is too large to be a profile.'); return; }
  let text;
  try { text = await f.text(); } catch (e) { p.bad(f.name + ' cannot be read.'); return; }
  p.done(text, f.name);
};
async function ouProfiles() {
  let j;
  try { j = await api('profiles'); } catch (e) { return; }
  if (!j.profiles) { ouSay('oupsay', j.text, 'bad'); return; }
  $('ouprofiles').replaceChildren(...(j.profiles.length ? j.profiles.map(p => {
    const load = ouButton('Load', 'Load the settings of ' + p.name + ' into the device', () => ouProfileLoad('"' + p.name + '"', { profile: p.name }, 'oupsay')), get = ouButton('Download', 'Download ' + p.name + '.ini', () => ouDownload('api/v1/profile?name=' + encodeURIComponent(p.name)));
    const del = ouButton('Delete', 'Delete ' + p.name, async () => {
      if (!await ouSure('Profiles', 'Delete the profile ' + p.name + '? This cannot be undone.', 'Delete')) return;
      if (await ouPost('profile-delete', { name: p.name })) ouProfiles();
    });
    if (p.frequency_hz === null) load.dataset.bad = '1'; else load.className = 'ouwr';
    load.disabled = p.frequency_hz === null || ouShut();
    [load, get, del].forEach(b => b.setAttribute('aria-label', b.textContent + ' ' + p.name));
    return el('div', 'ouitem', el('div', '', el('b', '', p.name), el('span', p.frequency_hz === null ? 'alert' : 'dim', p.text + (p.saved_utc ? (/\.$/.test(p.text) ? ' Saved ' : ', saved ') + when(p.saved_utc) : ''))), load, get, del);
  }) : [el('p', 'dim', 'No profile is kept yet.')]));
}
async function ouPost(what, body) {
  try { const j = await api(what, body); ouSay('oupsay', (j.text || '').trim(), j.ok ? '' : 'bad'); return j.ok; } catch (e) { ouSay('oupsay', ouNet(), 'bad'); return false; }
}
/* Shows what is in the profile, asks, and writes. at: where a refusal is said. */
async function ouProfileLoad(name, body, at) {
  ouSay('oupsay', '');
  try {
    const q = await api('run', Object.assign({ command: 'load ' + name }, body));
    if (!q.confirm) { ouSay(at, q.text || 'The command was refused.', 'bad'); return; }
    if (await ouSure('Load settings into the device', q.confirm + ' The output changes straight away.', 'Load')) { $('ouresult').scrollIntoView({ block: 'center' }); ouChange('load ' + name, { at: 'ouresult', begins: 'Loading the settings...', body }); }
  } catch (e) { ouSay(at, ouNet(), 'bad'); }
}
$('ouload').onclick = () => ouPick((text, name) => ouProfileLoad('"' + name.replace(/["\u0000-\u001f]/g, '').slice(-100) + '"', { file: text }, 'ouresult'), t => ouSay('ouresult', t, 'bad'));
$('ouupload').onclick = () => ouPick(async (text, file) => {
  const body = { name: file.replace(/\.[^.]*$/, '').toLowerCase().replace(/[^a-z0-9 ._-]+/g, '-').replace(/^[. ]+/, '').slice(0, 40) || 'profile', text };
  try {
    let j = await api('profile', body);
    if (j.exists) { if (!await ouSure('Profiles', j.text + ' Replace it?', 'Replace')) return; j = await api('profile', Object.assign(body, { replace: true })); }
    ouSay('oupsay', j.text, j.ok ? '' : 'bad');
    if (j.ok) ouProfiles();
  } catch (e) { ouSay('oupsay', ouNet(), 'bad'); }
}, t => ouSay('oupsay', t, 'bad'));
$('ousave').onclick = () => { put($('ousavew'), ''); $('ousaved').showModal(); $('ousaven').select(); };
$('ousavef').addEventListener('submit', async e => {
  e.preventDefault();
  const body = { name: $('ousaven').value }, b = $('ousavef').querySelector('.main');
  if (b.disabled) return;
  b.disabled = true;                                   /* a second Enter would ask to replace what the first has saved */
  try {
    let j = await api('profile-save', body);
    if (j.exists) { if (!await ouSure("Save the device's settings", j.text + ' Replace it?', 'Replace')) return; j = await api('profile-save', Object.assign(body, { replace: true })); }
    if (!j.ok) { put($('ousavew'), j.text); return; }
    $('ousaved').close();
    ouSay('oupsay', j.text);
    ouProfiles();
  } catch (x) { put($('ousavew'), ouNet()); }
  finally { b.disabled = false; }
});

/* ---- The page Frequency ---- */
const ouShut = () => live.read_only || !live.status.output;
function ouState() {
  const o = live.status.output, shut = ouShut();
  $('ouro').hidden = !shut;
  put($('ouro'), live.read_only ? 'Read-only: the service refuses every change of the device. ' + (ouMay.locked ? 'It is set in the configuration of the service.' : 'Switch it off on the Settings page.') : live.status.device.connected ? "The device's settings have not been read yet." : 'No device connected.');
  document.querySelectorAll('.ouwr').forEach(e => { if (e.disabled !== shut) e.disabled = shut; });
  document.querySelectorAll('.oudev').forEach(e => { if (e.disabled !== !o) e.disabled = !o; });
}
draw.freq = () => {
  const o = live.status.output;
  if (ouEnter('freq')) { ouFavShow(); ouFavRead(); ouProfiles(); ouRunning(); }
  else if (ouRan !== (o ? String(o.frequency_hz) : '') || Date.now() - ouRanAt > 30000) ouRunning();
  ouState();
  if (ouAsks || !o) return;
  $('ouon').checked = o.enabled;
  if ($('oudrive').value !== String(o.drive_ma)) $('oudrive').value = o.drive_ma;
  $('oublink').checked = live.led_blinks;
};

/* ---- Antenna test, on the page Satellites ---- */
if ($('antennabox')) $('antennabox').append($('ouant')); else document.querySelector('section[data-page=sats]').append($('ouant'));
let ouAnt = null, ouAntBest = [];      /* the test that runs */
const ouAntText = t => ouSay('ouantsay', t), ouAntBad = t => ouSay('ouantsay', t, 'bad'), ouOne = v => (v > 0.05 ? '+' : v < -0.05 ? '' : '+') + (Math.abs(v) < 0.05 ? 0 : v).toFixed(1);
function ouAntState() {
  $('ouantgo').textContent = ouAnt ? 'Stop test' : 'Start test';
  $('ouantgo').disabled = (!ouAnt && !live.status.device.connected) || !!(ouAnt && ouAnt.stopped);
  $('ouantname').disabled = $('ouantsec').disabled = !!ouAnt;
}
async function ouAntRead() {
  let j;
  try { j = await api('antenna'); } catch (e) { return false; }
  if (!j.tests) { ouAntBad('The saved tests cannot be listed: ' + j.text); return false; }
  ouAntBest = j.tests;
  $('ouantlist').hidden = !j.tests.length;
  $('ouants').replaceChildren(...j.tests.map((a, i) => {
    const del = ouButton('Delete', 'Delete ' + a.name, async () => {
      const at = a.utc.slice(0, 10) + ' ' + a.utc.slice(11, 16);
      if (!await ouSure('Antenna test', 'Delete the antenna test "' + a.name + '" of ' + at + ' UTC? This cannot be undone.', 'Delete')) return;
      try { const d = await api('antenna-delete', { number: a.number, utc: a.utc }); await ouAntRead(); if (d.ok) ouAntText('Deleted: ' + a.name + '.'); else ouAntBad(d.text); } catch (e) { ouAntBad(ouNet()); }
    });
    del.setAttribute('aria-label', 'Delete ' + a.name);
    return el('tr', '', el('td', '', i ? ouOne(a.four - j.tests[0].four) : 'best'), el('td', 'ouname', a.name), ...[a.four.toFixed(1), a.used.toFixed(1), a.received.toFixed(1), a.seconds + ' s', a.utc.slice(0, 10) + ' ' + a.utc.slice(11, 16)].map(t => el('td', '', t)), el('td', '', del));
  }));
  if (!j.tests.length && !$('ouantsay').textContent) ouAntText('No test is saved yet. Leave the antenna still during a test; a test with a name is saved.');
  return true;
}
async function ouAntFollow(job, name, sec, start) {
  ouAnt = { job, stopped: false };
  ouQuiet.add(job);
  ouAntState();
  const said = () => { const m = [...(ouAnt.text || '').matchAll(/strongest four ([\d.]+) dBHz, ([\d.]+) satellites used so far/g)].pop(); return m ? 'strongest four ' + m[1] + ' dBHz, ' + m[2] + ' satellites used so far' : 'averaging the satellite signals'; };
  let r;
  try { r = await ouWatch(job, t => { ouAnt.text = (ouAnt.text || '') + t; if (!ouAnt.stopped) ouAntText(Math.max(0, Math.min(sec, Math.floor((Date.now() - start) / 1000))) + ' of ' + sec + ' s: ' + said()); }, 'sats'); }
  catch (e) { r = { why: 'No answer from the service: how the test ended is not known.' }; }
  const took = Math.max(1, Math.min(sec, Math.round((Date.now() - start) / 1000))), m = /four signals +([\d.]+)[^]*?used +([\d.]+)[^]*?received +([\d.]+)/.exec(r.text || ''), few = /Not enough satellite data for a result \([^)]*\)/.exec(r.text || ''), last = (r.text || '').trim().split('\n').pop();
  ouAnt = null;
  if (live) ouAntState();
  const listed = await ouAntRead();
  if (m) {
    const mine = name && !r.code && listed ? ouAntBest.filter(a => a.name === name).sort((a, b) => b.utc.localeCompare(a.utc))[0] : null;
    const text = 'Result over ' + (mine ? mine.seconds : took) + ' s: strongest four ' + m[1] + ' dBHz, ' + m[2] + ' satellites used, ' + m[3] + ' received.';
    if (name && r.code) ouAntBad(text + ' The result was not saved: ' + last);
    else ouAntText(text + (!name ? ' Not saved: the test had no name.' : mine ? ' Saved; ' + ouOne(mine.four - ouAntBest[0].four) + ' dBHz to the best.' : ' Saved.'));
  } else ouAntBad(few ? few[0] + '. Nothing was saved.' : r.why || (last ? last + ' Nothing was saved.' : 'The test was stopped, and nothing was saved.'));
}
$('ouantf').addEventListener('submit', async e => {
  e.preventDefault();
  if (ouAnt) {
    ouAnt.stopped = true; ouAntState();
    try { await ouStop(ouAnt.job); } catch (x) { if (ouAnt) ouAnt.stopped = false; ouAntState(); }
    return;
  }
  const name = $('ouantname').value.trim(), t = $('ouantsec').value.trim(), sec = +t;
  if (name.includes('"')) { ouAntBad('The test was not started: the name cannot contain a ".'); $('ouantname').focus(); return; }
  if (!/^\d+$/.test(t) || sec < 10 || sec > 3600) { ouAntBad('The test was not started: the length takes 10 to 3600 seconds.'); $('ouantsec').focus(); return; }
  $('ouantgo').disabled = true;
  try {
    const s = await ouStart('antenna -t ' + sec + (name ? ' --name "' + name + '"' : ''));
    if (!s.job) { ouAntBad('The test was not started: ' + s.why); ouAntState(); return; }
    ouAntText('The test has begun. Leave the antenna still.');
    ouAntFollow(s.job, name, sec, Date.now());
  } catch (x) { ouAntBad(ouNet()); ouAntState(); }
});
$('ouantf').noValidate = true;
/* A test that was begun before the page was loaded, or by another browser. */
async function ouAntFind() {
  if (ouAnt) return;
  try {
    for (const j of (await api('jobs')).jobs || []) {
      const m = j.running && /^antenna -t (\d+)(?: --name "([^"]*)")?$/.exec(j.command);
      if (!m || ouAnt) continue;
      const now = Date.parse(live.status.time_utc) / 1000, ran = now ? Math.max(0, now - j.started_utc) : 0;
      $('ouantname').value = m[2] || ''; $('ouantsec').value = m[1];
      ouAntFollow(j.id, m[2] || '', +m[1], Date.now() - ran * 1000);
    }
  } catch (e) { }
}
const ouSats = draw.sats;
draw.sats = (...a) => { ouSats(...a); if (ouEnter('sats')) { ouAntRead(); ouAntFind(); } ouAntState(); };

/* ---- Help and About ---- */
const ouPages = { home: 'Device, GPS and PLL status, ready to use, clock comparison, and the running frequency plan.', dashboard: 'Status and every plot and graph on one screen.', sky: 'Where the satellites are, coloured by network.',
  sats: 'Signal strength of each satellite, and antenna tests, saved for comparison.', history: 'Signal and drift graphs, and CSV recording.', stability: 'Time locked and losses from a day to 5 years; Allan deviation and drift.',
  position: 'Heat map or scatter of position fixes, and the position survey.', xy: 'Any history value plotted against another.', freq: 'Output, frequency plans, presets, your own frequencies and profiles.',
  nmea: 'Position and time for other programs, with the address.', automation: 'Status for monitoring tools, UBX bridge and automatic profiles.', alerts: 'What is reported and how, still-running messages, reports, output off after a long loss of lock.',
  events: 'The event log: start, stop, connection, alerts and changes of the settings.', ntp: 'Experimental and unsupported; can be hidden on Settings.', terminal: 'The lbe-mini-gpsdo-control-cli commands. Those that need the service\'s computer or have a page of their own are refused with the reason.' };
draw.help = () => {
  if (!ouEnter('help')) return;
  $('ouhelp').replaceChildren(...Object.keys(ouPages).filter(k => draw[k]).flatMap(k => {
    const b = document.querySelector('nav button[data-to=' + k + ']'), name = document.querySelector('section[data-page=' + k + ']').dataset.name, a = el(b && !b.hidden ? 'a' : 'span', '', name);
    if (b && !b.hidden) a.href = '#' + k;
    return [el('dt', '', a), el('dd', '', ouPages[k])];
  }));
};
const webVersion = '0.3.1';                            /* of this page, apart from the program: bump it when the page changes (SemVer) */
const ouList = () => { location.hash = 'terminal'; ouRun('help'); };
$('ouhelplist').onclick = ouList;
draw.about = () => {
  if (!ouEnter('about')) return;
  const s = live.status, d = s.device;
  put($('ouver'), 'LBE-Mini GPSDO Control');
  $('ouvers').replaceChildren(...[[/^arm/.test(live.platform) ? 'Raspberry Pi' : 'Service', live.build + (live.build === s.version ? ', released ' + live.released : ', test build') + ' (' + live.platform + ')'], ['Web interface', webVersion]].flatMap(q => [el('dt', '', q[0]), el('dd', '', q[1])]));
  $('oudevice').replaceChildren(...[['Model', d.connected ? live.product : 'not connected'], ...(d.connected ? [['Firmware', live.firmware], ['Serial number', d.serial || '-']] : [])].flatMap(q => [el('dt', '', q[0]), el('dd', '', q[1])]));
  ouSay('ouabsay', '');
};
/* A window with a text: the self-test, the license, and the diagnostics where copying failed. */
let ouSave = null, ouTest = 0;
function ouText(title, state, text, save) {
  put($('outextt'), title); put($('outexts'), state); $('outexts').hidden = !state; put($('outext'), text);
  ouSave = save; $('oukeep').hidden = save === undefined; $('oukeep').disabled = !save; $('oucopy').disabled = !text;
  if (!$('outextd').open) $('outextd').showModal();
}
const ouTextSay = t => { $('outexts').hidden = false; put($('outexts'), t); };
$('oucopy').onclick = async () => ouTextSay(await ouCopy($('outext').textContent, $('outextd')) ? 'Copied.' : 'The clipboard could not be used; nothing was copied.');
$('oukeep').onclick = () => { if (ouSave) ouDownload(ouSave); };
$('oulicense').onclick = () => ouText('License', '', `BSD 3-Clause License

Copyright (c) 2026, Martin Niec, Stratuo

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.`);
$('ousite').onclick = () => { open('https://stratuo.com/docs/software/apps/lbe-mini-gpsdo-control/index.html', '_blank', 'noopener,noreferrer'); };
$('oudiag').onclick = async () => {
  let t;
  try { const j = await api('diagnostics'); if (!j.text || j.ok === false) throw new Error(); t = j.text; } catch (e) { ouSay('ouabsay', 'Copy failed: the service does not answer.', 'bad'); return; }
  if (await ouCopy(t)) ouSay('ouabsay', 'Copied. The text has the serial number, not the position.');
  else ouText('Diagnostics', 'Press Copy.', t);
};
$('ouself').onclick = async () => {
  ouText('Self-test', 'Starting...', '', null);
  const no = ++ouTest;
  let r;
  try {
    const s = await ouStart('selftest -o lbe-mini-gpsdo-control-selftest.txt');
    if (!s.job) { ouTextSay('Not started: ' + s.why); return; }
    const closed = () => { ouStop(s.job).catch(() => { }); };
    if (no !== ouTest || !$('outextd').open) { closed(); return; }
    $('outextd').addEventListener('close', closed, { once: true });
    ouTextSay('The test runs for about 20 seconds. It only reads.');
    r = await ouFollow(s.job, 'selftest', t => { if (no !== ouTest) return; $('outext').append(t.replace(/^(Watching the device|Saved in|Report ).*\n/gm, '')); $('outext').scrollTop = 1e6; }, 'about');
    $('outextd').removeEventListener('close', closed);
  } catch (e) { r = { why: 'The service does not answer.' }; }
  if (no !== ouTest) return;
  ouTextSay(r.why || (r.code === 0 ? 'The self-test has passed.' : r.code === 3 ? 'The self-test has found a fault: see the lines with FAIL.' : 'The self-test did not end as it should; the Terminal may say why.'));
  ouSave = r.file ? 'api/v1/jobfile?id=' + r.job : null;
  $('oukeep').disabled = !ouSave; $('oucopy').disabled = !$('outext').textContent;
};
$('outextd').addEventListener('close', () => { ouTest++; });
