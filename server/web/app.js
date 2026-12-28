// The web panel's page: shows what the server's JSON API answers and sends the operator's choices
// back. The server decides everything (permissions, limits, the commands' rules); nothing here
// repeats its logic. MIT License.
'use strict';

const PAGES = ['Server', 'Players', 'Rates', 'Announce', 'Item spawner', 'Drop tables', 'Player texts',
               'Bans', 'Audit log', 'Protection', 'Accounts', 'Plugins'];   // the window's pages, in its order
const READY = { Server: showServer, Players: showPlayers, Rates: showRates, Announce: showAnnounce, 'Item spawner': showItems,
                'Drop tables': showDrops, 'Player texts': showTexts, Bans: showBans, 'Audit log': showAudit, Protection: showProtect,
                Accounts: showAccounts, Plugins: showPlugins };
const LIVE = { Server: 1, Players: 1 };   // these two follow the server every 2 s; the others on Refresh and after a change

const $ = id => document.getElementById(id);
let me = null, page = 'Server', timer = 0, selected = 0, players = [];

// ---- theme: the browser's setting, or the operator's choice (kept in this browser)
function applyTheme(t) {
  if (t) document.documentElement.dataset.theme = t; else delete document.documentElement.dataset.theme;
}
try { applyTheme(localStorage.getItem('theme') || ''); } catch (e) { /* storage off */ }

// ---- talking to the server
async function api(path, form) {
  const opt = { credentials: 'same-origin', cache: 'no-store' };
  if (form) {
    opt.method = 'POST';
    opt.headers = { 'Content-Type': 'application/x-www-form-urlencoded' };
    if (me) opt.headers['X-CSRF-Token'] = me.csrf;
    opt.body = new URLSearchParams(form).toString();
  }
  let r;
  try { r = await fetch(path, opt); } catch (e) { return { ok: false, status: 0, text: 'The server does not answer.' }; }
  let j = {};
  try { j = await r.json(); } catch (e) { j = { ok: false, text: 'The server answered something else (' + r.status + ').' }; }
  j.status = r.status;
  if (r.status === 401 && path !== '/api/login') loggedOut('Your session ended: log in again.');
  return j;
}

function say(text, ok) {
  const m = $('msg');
  m.textContent = text || '';
  m.className = 'msg' + (text ? (ok ? ' good' : ' bad') : '');
}

function el(tag, attrs, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs || {})) {
    if (k === 'on') for (const [ev, fn] of Object.entries(v)) e.addEventListener(ev, fn);
    else if (v !== undefined && v !== null && v !== false) e.setAttribute(k, v === true ? '' : v);
  }
  for (const k of kids) if (k !== null && k !== undefined) e.append(k instanceof Node ? k : String(k));
  return e;
}

function span(seconds) {
  seconds = Math.floor(seconds);
  const d = Math.floor(seconds / 86400), h = Math.floor(seconds / 3600) % 24, m = Math.floor(seconds / 60) % 60;
  if (d) return d + 'd ' + h + 'h';
  if (h) return h + 'h ' + m + 'm';
  if (m) return m + 'm ' + (seconds % 60) + 's';
  return seconds + 's';
}
function mb(bytes) { return (bytes / 1048576).toFixed(1) + ' MB'; }

// ---- login
function loggedOut(text) {
  me = null;
  clearInterval(timer);
  $('app').hidden = true;
  $('logout').hidden = true;
  $('who').textContent = '';
  $('login').hidden = false;
  const m = $('login-msg');
  m.textContent = text || '';
  m.className = 'msg' + (text ? ' bad' : '');
}

function loggedIn(j) {
  me = j;
  $('login').hidden = true;
  $('app').hidden = false;
  $('logout').hidden = false;
  $('who').textContent = me.name + ' (' + me.role + ')';
  const nav = $('pages');
  nav.replaceChildren(...PAGES.map(p => el('button', { type: 'button', 'data-page': p, on: { click: () => open(p) } }, p)));
  open(me.role === 'admin' ? 'Server' : 'Players');
}

function open(p) {
  page = p;
  for (const b of $('pages').children) b.setAttribute('aria-current', b.dataset.page === p ? 'page' : 'false');
  say('');
  clearInterval(timer);
  const show = READY[p];
  if (!show) {
    $('page').replaceChildren(el('h2', {}, p), el('p', { class: 'note' }, 'This page is not in the web panel yet: use the server window or the console.'));
    return;
  }
  show();
  if (LIVE[p]) timer = setInterval(show, 2000);
}

// ---- Server
async function showServer() {
  const j = await api('/api/status');
  if (page !== 'Server') return;
  if (!j.ok) { $('page').replaceChildren(el('h2', {}, 'Server'), el('p', { class: 'note' }, j.text)); return; }
  const rows = [
    ['Name', j.name],
    ['Mode', j.lan ? (j.discovery_port ? 'LAN party: games on this network find it (discovery on UDP ' + j.discovery_port + ', ' + j.lan_answers + ' answers)'
                                       : 'LAN party, but the discovery port could not open (see the log)')
                   : 'Online: players type this server\'s address'],
    ['UDP port', j.port], ['Players', j.players + ' of ' + j.max_players],
    ['Connections', j.connections], ['Rooms', j.rooms[0] + ' lobby, ' + j.rooms[1] + ' party, ' + j.rooms[2] + ' other'],
    ['Up', span(j.up_s)], ['CPU time', j.cpu_s.toFixed(1) + ' s'], ['Memory', j.memory_mb.toFixed(1) + ' MB'],
    ['Traffic in', j.msgs_in + ' messages, ' + mb(j.bytes_in)], ['Traffic out', j.msgs_out + ' messages, ' + mb(j.bytes_out)],
    ['Protection', j.refused_limit + ' connections refused, ' + j.limited + ' messages over a limit, ' +
                   j.flood_kicks + ' flooders dropped, ' + j.cooldowns + ' cool-downs, ' + j.chat_dropped + ' chat lines dropped'],
    ['Logins', j.logins + ' with an account, ' + j.login_fails + ' wrong passwords'],
    ['Muted', j.mute_dropped + ' chat lines and mails dropped'],
  ];
  const dl = el('dl', { class: 'stats' });
  for (const [k, v] of rows) dl.append(el('dt', {}, k), el('dd', {}, v));
  $('page').replaceChildren(el('h2', {}, 'Server'), dl);
}

// ---- Players
async function showPlayers() {
  const j = await api('/api/players');
  if (page !== 'Players') return;
  if (!j.ok) { $('page').replaceChildren(el('h2', {}, 'Players'), el('p', { class: 'note' }, j.text)); return; }
  players = j.players;
  if (!players.some(p => p.session === selected)) selected = 0;
  const sel = players.find(p => p.session === selected);
  const bar = el('div', { class: 'bar' },
    el('span', { class: 'grow' }, players.length + (players.length === 1 ? ' player' : ' players') + ' online'),
    el('button', { type: 'button', disabled: !sel, on: { click: kick } }, 'Kick...'),
    el('button', { type: 'button', disabled: !sel, on: { click: ban } }, 'Ban...'),
    el('button', { type: 'button', disabled: !sel, on: { click: mute } }, sel && sel.muted ? 'Unmute' : 'Mute...'));
  const head = el('tr', {}, ...['Session', 'Name', 'Account', 'Role', 'Address', 'Ping', 'Online', 'Room', 'Muted'].map(h => el('th', {}, h)));
  const body = el('tbody');
  for (const p of players) {
    body.append(el('tr', { 'aria-selected': p.session === selected ? 'true' : 'false',
                           on: { click: () => { selected = p.session; showPlayers(); } } },
      el('td', {}, p.session), el('td', {}, p.name), el('td', {}, p.account || '(guest)'), el('td', {}, p.role),
      el('td', {}, p.addr), el('td', {}, p.ping + ' ms'), el('td', {}, span(p.online_s)), el('td', {}, p.room || '-'),
      el('td', {}, p.muted ? (p.muted_s ? span(p.muted_s) + ' left' : 'yes') : '')));
  }
  const table = el('table', {}, el('thead', {}, head), body);
  $('page').replaceChildren(el('h2', {}, 'Players'), bar, el('div', { class: 'tablewrap' }, table));
}

// a small form in a dialog: resolves to its values, or null when cancelled
function ask(title, fields, okText) {
  return new Promise(done => {
    $('ask-title').textContent = title;
    $('ask-ok').textContent = okText;
    $('ask-fields').replaceChildren(...fields.map(f => el('label', {}, f.label,
      f.options ? el('select', { name: f.name }, ...f.options.map(([v, t]) => el('option', { value: v }, t)))
                : el('input', { name: f.name, maxlength: f.max || 100, placeholder: f.placeholder || '' }))));
    const d = $('ask');
    d.returnValue = '';
    d.addEventListener('close', () => {
      if (d.returnValue !== 'ok') return done(null);
      const out = {};
      for (const f of fields) out[f.name] = d.querySelector('[name="' + f.name + '"]').value.trim();
      done(out);
    }, { once: true });
    d.showModal();
  });
}

async function act(what, form) {
  const j = await api('/api/' + what, form);
  say(j.text, j.ok);
  showPlayers();
}

function selectedPlayer() { return players.find(p => p.session === selected); }

async function kick() {
  const p = selectedPlayer(); if (!p) return;
  const f = await ask('Kick ' + p.name + '?', [{ name: 'reason', label: 'Reason (they see it)', max: 120 }], 'Kick');
  if (f) act('kick', { session: p.session, reason: f.reason });
}

async function ban() {
  const p = selectedPlayer(); if (!p) return;
  const f = await ask('Ban ' + p.name + '?', [
    { name: 'kind', label: 'Ban', options: [['account', 'Their account (a guest: their PC)'], ['device', 'Their PC'], ['ip', 'Their address']] },
    { name: 'time', label: 'For (30m, 2h, 7d, minutes; empty: for good)', max: 6 },
    { name: 'reason', label: 'Reason', max: 120 }], 'Ban');
  if (f) act('ban', { session: p.session, kind: f.kind, time: f.time, reason: f.reason });
}

async function mute() {
  const p = selectedPlayer(); if (!p) return;
  if (p.muted) { act('unmute', { session: p.session }); return; }
  const f = await ask('Mute ' + p.name + '?', [
    { name: 'time', label: 'Minutes (30m, 2h, 7d too; empty: until unmuted)', max: 6 },
    { name: 'reason', label: 'Reason (they see it)', max: 120 }], 'Mute');
  if (f) act('mute', { session: p.session, time: f.time, reason: f.reason });
}

// ---- the other pages: what the server answers, laid out; every rule is the server's

function when(ms) { return ms ? new Date(ms).toLocaleString() : ''; }
function field(label, name, value, attrs) {
  return el('label', { class: 'field' }, label, el('input', Object.assign({ name, value: value === undefined ? '' : value }, attrs || {})));
}
function pageHead(title, refresh, ...extra) {
  return el('div', { class: 'bar' }, el('h2', { class: 'grow' }, title), ...extra,
            el('button', { type: 'button', on: { click: refresh } }, 'Refresh'));
}
function grid(heads, rows) {
  return el('div', { class: 'tablewrap' }, el('table', {},
    el('thead', {}, el('tr', {}, ...heads.map(h => el('th', {}, h)))), el('tbody', {}, ...rows)));
}
function row(cells, on) { return el('tr', on ? { on: { click: on } } : {}, ...cells.map(c => el('td', {}, c instanceof Node ? c : (c === undefined || c === null ? '' : String(c))))); }
function btn(text, fn, attrs) { return el('button', Object.assign({ type: 'button', on: { click: fn } }, attrs || {}), text); }
function vals(box) { const o = {}; for (const i of box.querySelectorAll('input, select, textarea')) if (i.name) o[i.name] = i.value; return o; }
function denied(title, j) { $('page').replaceChildren(el('h2', {}, title), el('p', { class: 'note' }, j.text)); }
async function change(path, form, after) { const j = await api('/api/' + path, form); say(j.text, j.ok); if (after) after(); return j; }

// Rates
async function showRates() {
  const j = await api('/api/rates');
  if (!j.ok) return denied('Rates', j);
  const box = el('div', { class: 'form' }, ...j.rates.map(r => field(r.label + ' (saved ' + r.saved + ')', r.key, r.live)));
  $('page').replaceChildren(pageHead('Rates', showRates), el('p', { class: 'note' }, '1 is the game as made, 0 to 100 (2, 1.5, x2, 150%). Live at once for everyone; kept after a restart only when saved.'), box,
    el('div', { class: 'bar' }, btn('Make live', () => change('rates_set', vals(box), showRates), { class: 'primary' }),
      btn('Save', () => change('rates_save', {}, showRates)), btn('Back to saved', () => change('rates_revert', {}, showRates))));
}

// Announce
async function showAnnounce() {
  const box = el('div', { class: 'form' }, field('Text', 'text', '', { maxlength: 300, size: 60 }),
                 field('Colour (a name or #RRGGBB; empty: yellow)', 'colour', '', { maxlength: 16 }));
  const prev = el('p', { class: 'note' });
  const preview = async () => {
    const f = vals(box); if (!f.text) { prev.textContent = ''; return; }
    const j = await api('/api/announce_preview', f);
    prev.textContent = j.ok ? 'Players see: "' + j.ascii + '" (' + j.bytes + ' of ' + j.max + ' bytes, ' + j.seconds + ' s, ' + j.rgb + ')' : j.text;
    prev.className = 'note' + (j.ok && j.bytes > j.max ? ' bad' : '');
  };
  $('page').replaceChildren(el('h2', {}, 'Announce'), box, prev,
    el('div', { class: 'bar' }, btn('Preview', preview), btn('Send to every player', () => change('announce', vals(box), preview), { class: 'primary' })));
}

// Item spawner
async function showItems(q) {
  q = typeof q === 'string' ? q : (document.querySelector('#page input[name=q]') || {}).value || '';
  const [j, pl] = await Promise.all([api('/api/items?q=' + encodeURIComponent(q)), api('/api/players')]);
  if (!j.ok) return denied('Item spawner', j);
  const who = el('select', { name: 'session' }, ...(pl.ok ? pl.players : []).map(p => el('option', { value: p.session }, p.name + ' (' + p.session + ')')));
  const search = field('Search (name, category or code)', 'q', q);
  search.querySelector('input').addEventListener('keydown', e => { if (e.key === 'Enter') showItems(e.target.value); });
  const rows = j.items.map(it => row([it.code, it.category, it.name + (it.visiphone ? ' (Visiphone)' : ''),
    btn('Drop', () => change('drop', { session: who.value, code: it.code }))]));
  $('page').replaceChildren(pageHead('Item spawner', () => showItems()), el('div', { class: 'bar' }, search, el('label', { class: 'field' }, 'For player', who)),
    el('p', { class: 'note' }, j.total + ' items' + (j.total > j.items.length ? ' (the first ' + j.items.length + ' shown)' : '') +
      '. The player must be in a mission; the game answers in the audit log.'), grid(['Code', 'Category', 'Name', ''], rows));
}

// Drop tables
let dropTable = -1, dropKind = 2;
// Make game data from disc: the server answers exists when the files are there, and asks first
async function makeData() {
  const before = await api('/api/gamedata');
  let j = await api('/api/gamedata_make', { overwrite: 0 });
  if (!j.ok && j.exists) {
    if (!confirm(j.text)) { say('Not made: the game data stays as it is.', true); return; }
    j = await api('/api/gamedata_make', { overwrite: 1 });
  }
  say(j.text, j.ok);
  if (!j.started) return;
  for (let i = 0; i < 120; i++) {           // the server makes it on a thread of its own: wait for "done"
    await new Promise(r => setTimeout(r, 1000));
    const g = await api('/api/gamedata');
    if (g.ok && !g.busy && g.seq !== before.seq) { say(g.last, g.last.indexOf('done') >= 0); showDrops(); return; }
  }
}
const makeBtn = () => btn('Make game data from disc...', makeData);
async function showDrops() {
  const j = await api('/api/droptables');
  if (!j.ok) return denied('Drop tables', j);
  if (!j.tables.length) { $('page').replaceChildren(pageHead('Drop tables', showDrops, makeBtn()), el('p', { class: 'note' }, 'No drop tables yet: Make game data from disc makes them from the game\'s disc image.')); return; }
  if (!j.tables.some(t => t.index === dropTable)) dropTable = j.tables[0].index;
  const pick = el('select', { on: { change: e => { dropTable = +e.target.value; showDrops(); } } },
    ...j.tables.map(t => el('option', { value: t.index, selected: t.index === dropTable }, t.index + ': ' + t.area + ', ' + t.slot + (t.changed ? ' (' + t.changed + ' changed)' : ''))));
  const kind = el('select', { on: { change: e => { dropKind = +e.target.value; showDrops(); } } },
    ...[[1, 'Own'], [2, 'Enemies'], [3, 'Area items'], [4, 'Objects']].map(([v, t]) => el('option', { value: v, selected: v === dropKind }, t)));
  const r = await api('/api/droprows?table=' + dropTable + '&kind=' + dropKind);
  const spec = field('Change (as /droptable set takes it)', 'spec', '', { size: 70, maxlength: 1100 });
  const rows = (r.ok ? r.rows : []).map(x => row([x.row, x.name, x.what, x.changed ? 'changed' : ''], () => { spec.querySelector('input').value = x.line; }));
  const t = j.tables.find(t => t.index === dropTable);
  $('page').replaceChildren(pageHead('Drop tables', showDrops, makeBtn()), el('div', { class: 'bar' }, el('label', { class: 'field' }, 'Table', pick), el('label', { class: 'field' }, 'Rows', kind)),
    el('p', { class: 'note' }, t && t.missions ? 'Missions: ' + t.missions : ''), grid(['Row', 'Enemy', 'Drops', ''], rows),
    el('p', { class: 'note' }, 'Click a row to edit its line.'), spec,
    el('div', { class: 'bar' }, btn('Make live', () => change('droptable_set', { spec: spec.querySelector('input').value }, showDrops), { class: 'primary' }),
      btn('Reset this table', () => change('droptable_reset', { tables: String(dropTable) }, showDrops)),
      btn('Save all', () => change('droptables_save', {}, showDrops)), btn('Back to saved', () => change('droptables_revert', {}, showDrops))));
}

// Player texts
async function showTexts() {
  const j = await api('/api/texts');
  if (!j.ok) return denied('Player texts', j);
  const part = (which, title, text) => {
    const ta = el('textarea', { rows: 10, maxlength: j.max });
    ta.value = text;
    return el('div', { class: 'form' }, el('h3', {}, title), ta,
      el('div', { class: 'bar' }, btn('Save', () => change('text_set', { which, text: ta.value }), { class: 'primary' })));
  };
  $('page').replaceChildren(pageHead('Player texts', showTexts), el('p', { class: 'note' }, 'What the game shows before the lobby. Players get a saved text within a second.'),
    part('notices', 'Notices', j.notices), part('terms', 'Terms of Use', j.terms));
}

// Bans
async function showBans() {
  const j = await api('/api/bans');
  if (!j.ok) return denied('Bans', j);
  const rows = j.bans.map(b => row([b.id, b.kind, b.target, b.name, b.expires_ms ? when(b.expires_ms) : 'never', b.by, b.reason,
    btn('Unban', () => change('unban', { id: b.id }, showBans))]));
  const box = el('div', { class: 'bar' },
    el('label', { class: 'field' }, 'Ban', el('select', { name: 'kind' }, ...[['device', 'a device id'], ['ip', 'an address'], ['account', 'an account']].map(([v, t]) => el('option', { value: v }, t)))),
    field('Which', 'target', '', { maxlength: 64 }), field('For (30m, 2h, 7d; empty: for good)', 'time', '', { maxlength: 6, size: 8 }),
    field('Reason', 'reason', '', { maxlength: 120 }));
  $('page').replaceChildren(pageHead('Bans', showBans), grid(['#', 'Kind', 'Target', 'Player', 'Ends', 'By', 'Reason', ''], rows), box,
    el('div', { class: 'bar' }, btn('Ban', () => change('ban_target', vals(box), showBans), { class: 'primary' })));
}

// Audit log
async function showAudit() {
  const q = (document.querySelector('#page input[name=q]') || {}).value || '';
  const j = await api('/api/audit?n=300&q=' + encodeURIComponent(q));
  if (!j.ok) return denied('Audit log', j);
  const search = field('Search', 'q', q);
  search.querySelector('input').addEventListener('keydown', e => { if (e.key === 'Enter') showAudit(); });
  $('page').replaceChildren(pageHead('Audit log', showAudit), search,
    grid(['When', 'By', 'Action', 'Target', 'OK', 'Detail'], j.entries.map(e => row([when(e.ms), e.by, e.action, e.target, e.ok ? 'yes' : 'no', e.detail]))));
}

// Protection
async function showProtect() {
  const j = await api('/api/protect');
  if (!j.ok) return denied('Protection', j);
  const box = el('div', { class: 'form' }, ...j.limits.map(l => field(l.key, l.key, l.value, { inputmode: 'numeric', size: 8 })));
  $('page').replaceChildren(pageHead('Protection', showProtect), el('p', { class: 'note' }, 'The limits of Plus1_server.ini, live for every player; 0 turns one off. Not saved: the settings file keeps the ones the server starts with.'),
    box, el('div', { class: 'bar' }, btn('Make live', () => change('protect_set', vals(box), showProtect), { class: 'primary' })));
}

// Accounts
async function showAccounts() {
  const q = (document.querySelector('#page input[name=q]') || {}).value || '';
  const j = await api('/api/accounts?q=' + encodeURIComponent(q));
  if (!j.ok) return denied('Accounts', j);
  const search = field('Search', 'q', q);
  search.querySelector('input').addEventListener('keydown', e => { if (e.key === 'Enter') showAccounts(); });
  const op = (o, name, arg, extra) => change('account', Object.assign({ op: o, name, arg: arg || '' }, extra || {}), showAccounts);
  const act = async a => {
    const f = await ask('Account ' + a.name, [
      { name: 'op', label: 'Do', options: [['role', 'Set its role'], ['password', 'Give it a new password'], ['rename', 'Rename it'], ['ban', 'Ban it'], ['remove', 'Remove it']] },
      { name: 'arg', label: 'Role (player, moderator), new password, new name, or ban time (30m, 2h, 7d; empty: for good)', max: 63 },
      { name: 'reason', label: 'Ban reason', max: 120 }], 'Do it');
    if (f) op(f.op, a.name, f.arg, { reason: f.reason });
  };
  const rows = j.accounts.map(a => row([a.name, a.role, a.online ? 'online' : when(a.seen_ms) || 'never', a.last_ip, when(a.created_ms),
    a.ban_id ? 'ban ' + a.ban_id + (a.ban_expires_ms ? ' until ' + when(a.ban_expires_ms) : '') : '', btn('Change...', () => act(a))]));
  const make = el('div', { class: 'bar' }, field('New account', 'name', '', { maxlength: 16 }), field('Password', 'arg', '', { type: 'password', maxlength: 63, autocomplete: 'new-password' }));
  const settings = el('dl', { class: 'stats' }, ...[['Accounts', j.mode], ['Sign-ups', j.signups ? 'on' : 'off'],
    ['Wrong passwords before a wait', j.fails_ip + ' per address, ' + j.fails_account + ' per account'], ['Wait', j.wait_min + ' min'],
    ['Sign-ups per address an hour', j.signups_hour]].flatMap(([k, v]) => [el('dt', {}, k), el('dd', {}, v)]));
  $('page').replaceChildren(pageHead('Accounts', showAccounts), search, grid(['Name', 'Role', 'Last seen', 'Address', 'Made', 'Ban', ''], rows),
    el('p', { class: 'note' }, j.total + ' accounts. Only the server\'s operator makes admins.'), make,
    el('div', { class: 'bar' }, btn('Make it', () => { const v = vals(make); op('create', v.name, v.arg); }, { class: 'primary' })),
    el('h3', {}, 'Settings'), settings, el('p', { class: 'note' }, j.settings_note));
}

// Plugins
async function showPlugins() {
  const j = await api('/api/plugins');
  if (!j.ok) return denied('Plugins', j);
  const mode = el('select', { name: 'mode' }, ...['allow', 'refuse', 'whitelist'].map(m => el('option', { value: m, selected: m === j.mode }, m)));
  const wl = j.whitelist.map(p => row([p.name, p.sha256.slice(0, 16) + '...', p.by, when(p.when_ms), btn('Off', () => change('plugin_off', { sha256: p.sha256 }, showPlugins))]));
  const seen = j.seen.map(p => row([p.name, p.sha256.slice(0, 16) + '...', p.by, when(p.when_ms), p.refused ? 'refused' : '',
    p.allowed ? btn('Off', () => change('plugin_off', { sha256: p.sha256 }, showPlugins)) : btn('On', () => change('plugin_on', { sha256: p.sha256 }, showPlugins))]));
  $('page').replaceChildren(pageHead('Plugins', showPlugins),
    el('div', { class: 'bar' }, el('label', { class: 'field' }, 'Games with plugins', mode), btn('Set', () => change('plugins_mode', { mode: mode.value }, showPlugins), { class: 'primary' })),
    el('p', { class: 'note' }, 'allow: every game; refuse: no game with a plugin; whitelist: only the plugins switched on below. Plugins are switched on from those seen at logins; nothing is added from the web.'),
    el('h3', {}, 'Whitelist'), grid(['Name', 'SHA-256', 'By', 'When', ''], wl),
    el('h3', {}, 'Seen at logins'), grid(['Name', 'SHA-256', 'Last player', 'When', '', ''], seen));
}

// ---- start
document.addEventListener('DOMContentLoaded', async () => {
  const t = $('theme');
  try { t.value = localStorage.getItem('theme') || ''; } catch (e) { /* storage off */ }
  t.addEventListener('change', () => { applyTheme(t.value); try { localStorage.setItem('theme', t.value); } catch (e) { /* storage off */ } });
  $('login-form').addEventListener('submit', async ev => {
    ev.preventDefault();
    const fd = new FormData(ev.target);
    const j = await api('/api/login', { name: fd.get('name'), password: fd.get('password') });
    ev.target.password.value = '';
    if (j.ok) loggedIn(j); else loggedOut(j.text);
  });
  $('logout').addEventListener('click', async () => { await api('/api/logout', {}); loggedOut(''); });
  const j = await api('/api/me');
  if (j.ok) loggedIn(j); else loggedOut('');
});
