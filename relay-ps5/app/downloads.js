// SPDX-License-Identifier: GPL-3.0-or-later
// What can be downloaded for a game, and what is moving now: the rules of Relay PS5's own page (web/index.html).
// Relay PS5 can use Real-Debrid and AllDebrid too, but nobody has tried those with a real account.
export const SERVICES = [['torbox', 'TorBox']];
export const serviceName = id => (SERVICES.find(service => service[0] === id) || ['', ''])[1];
export const connected = state => SERVICES.map(service => service[0]).filter(id => state && state.settings && state.settings[id]);

const FORMATS = [['fpkg', /\bfpkg\b|\bpkg\b/i], ['compressed', /\bzstd\b|\blz4\b|\blizard\b|\bffpfsc\b/i], ['image', /\bexfat\b/i], ['full', /\bdump\b|\bfolder\b|\bffpkg\b/i]];
const formatOf = text => (FORMATS.find(format => format[1].test(String(text || ''))) || [''])[0];
export const FORMAT_TEXT = {fpkg: 'Installs like any game', compressed: 'Needs ShadowMountPlus and AMPR Emu', image: 'Needs ShadowMountPlus', full: 'Needs ShadowMountPlus', '': 'Format not listed'};

// The JavaScript engine here has no URL.
export const hostOf = url => ((String(url || '').match(/^https?:\/\/(?:[^/?#@]*@)?([^/?#:]+)/i) || [])[1] || '').toLowerCase().replace(/^www\./, '');
// "Password: x" on its own line, or a sentence such as "Password to extract: x" and 'The password is "x"'.
export const passwordIn = text => {
  const plain = String(text || '').replace(/<[^>]*>/g, '\n');
  const found = plain.match(/^\s*pass(?:word|code)?\s*[:=]\s*(\S{3,64})\s*$/im) || plain.match(/\bpass(?:word|code)\b(?:[^\n:=]{0,60}[:=]\s*"?([^\s"]{3,64})|[^\n:=]{0,30}\sis\s+(?:"([^"\n]{3,64})"|(\S{3,64})\s*(?=$|\n)))/i) || [];
  return found[1] || found[2] || found[3] || '';
};
const extra = release => (/\b(dlc|update|patch|fix|cheats?|mods?)\b/i.test(release.label) && !/\bbase\b/i.test(release.label) ? 1 : 0);

// The hosts each connected account can fetch from: {torbox: ['example.com'], ...}.
export function hostLists(answer) {
  const lists = {};
  for (const [id] of SERVICES) lists[id] = ((answer[id] || {}).up || []).map(host => String(host).toLowerCase().replace(/^www\./, ''));
  return lists;
}

// Before the lists arrive TorBox is assumed to cover a host.
const serviceFor = (host, accounts, lists) => accounts.find(id => (lists && lists[id] && lists[id].length ? lists[id].includes(host) : id === 'torbox')) || '';

// items: [{source, data}]. The same release on several hosts is one entry, and its parts go together.
export function releases(items, accounts, lists) {
  const out = new Map();
  for (const {source, data} of items) {
    const listed = formatOf((String(data.description || '').match(/(?:^|[\n>])\s*Format:\s*([^\n<]{1,40})/i) || [])[1]);
    for (const link of data.downloadLinks || []) {
      const url = link && link.url, host = hostOf(url);
      if (!host) continue;
      const full = String(link.name || host), part = full.match(/^(.+?)[\s\u00b7-]+(?:part|pt\.?)\s*#?(\d+)(\s*\([\w ]+\))?$/i);
      const name = part ? part[1] + (part[3] || '') : full, cut = Math.max(name.lastIndexOf(' - '), name.lastIndexOf(' \u00b7 '));
      const label = cut > 0 ? name.slice(0, cut) : source, id = `${source}/${label}`;
      let release = out.get(id);
      if (!release) out.set(id, release = {id, label, source, version: data.version || '', size: data.sizeBytes || 0, password: passwordIn(data.description), format: formatOf(name) || listed, hosts: []});
      // Hosts can offer the same label twice, as different files. Only numbered parts belong together.
      let place = part ? release.hosts.find(other => other.host === host && other.parts) : null;
      if (!place) release.hosts.push(place = {host, parts: !!part, links: []});
      place.links.push({num: part ? +part[2] : 1, url});
    }
  }
  const order = ['fpkg', '', 'compressed', 'image', 'full'], list = [...out.values()];
  for (const release of list) {
    for (const place of release.hosts) {
      place.links.sort((a, b) => a.num - b.num);
      place.whole = place.links.every((link, at) => link.num === at + 1);
      place.via = place.whole ? serviceFor(place.host, accounts, lists) : '';
    }
    release.hosts = release.hosts.filter(place => place.whole).sort((a, b) => (a.via ? 0 : 1) - (b.via ? 0 : 1) || a.links.length - b.links.length);
  }
  return list.filter(release => release.hosts.length).sort((a, b) => order.indexOf(a.format) - order.indexOf(b.format) || extra(a) - extra(b));
}

// The one the main button gets: the first that an account reaches and that is a whole game, not an add-on.
export const best = list => list.find(release => release.hosts[0].via && !extra(release)) || null;

export function size(bytes) {
  if (!(bytes > 0)) return '';
  return bytes >= 1e12 ? `${(bytes / 1e12).toFixed(2)} TB` : bytes >= 1e9 ? `${(bytes / 1e9).toFixed(bytes >= 1e11 ? 0 : 1)} GB` : `${Math.max(1, Math.round(bytes / 1e6))} MB`;
}

export function time(seconds) {
  if (!(seconds > 0)) return '';
  return seconds < 60 ? `${Math.round(seconds)} sec` : seconds < 3600 ? `${Math.round(seconds / 60)} min` : `${Math.floor(seconds / 3600)} hr ${Math.round(seconds % 3600 / 60)} min`;
}

// Everything that moves or needs attention, the busiest first. With done, also what was just unpacked.
// titles: title ID to game name, for files that are only called by their ID.
export function transfers(state, installs, titles, done) {
  const out = [], add = (key, kind, item, name, status, live, got, total, more) => out.push({key, kind, id: item.id, state: item.state, name: shortName(name, titles), raw: name, status, live, done: got || 0, total: total || 0, speed: 0, left: 0, error: '', ...more});
  const stream = state.stream;
  if (stream && stream.state !== 'done' && stream.state !== 'cancelled') {
    const live = stream.state === 'probing' || stream.state === 'streaming';
    add('stream', 'stream', stream, stream.name, stream.state === 'probing' ? `Checking the ${stream.update ? 'update' : 'package'}` : live ? (stream.update ? 'Updating' : 'Installing') : stream.state === 'paused' ? 'Paused' : 'Stopped with an error', live, stream.inst_bytes, stream.size, {speed: stream.speed, left: stream.eta, error: stream.error, disk: stream.can_fallback, update: !!stream.update});
  }
  for (const item of installs || []) if (item.state !== 'done') add(`pkg${item.id}`, 'pkg', item, item.name || item.path, item.state === 'failed' ? 'Stopped with an error' : 'Installing', item.state !== 'failed', item.got, item.total, {error: item.error});
  for (const item of state.downloads || []) if (item.state !== 'done') {
    const words = {running: 'Downloading to the PS5', queued: 'Waiting its turn', paused: 'Paused'};
    add(`dl${item.id}`, 'downloads', item, item.name, words[item.state] || 'Stopped with an error', item.state === 'running' || item.state === 'queued', item.done, item.size, {speed: item.speed, left: item.eta, error: item.error});
  }
  for (const item of state.grabs || []) {
    const live = item.state !== 'failed';
    add(`get${item.id}`, 'get', item, item.name, !live ? 'Stopped with an error' : item.tried ? `That link did not work. Trying ${item.at + 1} of ${item.count}` : 'TorBox is fetching it', live, live ? item.progress * item.size : 0, live ? item.size : 0, {speed: item.speed, error: live ? '' : item.error});
  }
  for (const [id, name] of SERVICES) for (const item of state[id] || []) {
    const live = item.state === 'adding' || item.state === 'waiting';
    add(`${id}${item.id}`, id, item, item.name, live ? `${name} is fetching it` : item.state === 'choose' ? 'Choose what to get, on the Relay PS5 page' : 'Stopped with an error', live, (item.progress || 0) * (item.size || 0), item.size, {speed: item.speed, error: item.error});
  }
  const after = state.after, job = state.job;
  if (after && after.state === 'unpacking') add('after', 'after', after, after.title || after.name, 'Unpacking', true, job && job.op === 'extract' ? job.done : 0, job && job.op === 'extract' ? job.total : 0, {raw: after.name});
  else if (after && after.state === 'failed') add('after', 'after', after, after.title || after.name, REFUSED[after.code] || 'It could not be unpacked', false, 0, 0, {raw: after.name, error: after.error, code: after.code, path: after.path, file: after.name});
  else if (done && after) add('after', 'after', after, after.title || after.name, UNPACKED[after.kind] || UNPACKED.files, false, 0, 0, {raw: after.name});
  return out.sort((a, b) => (a.live ? 0 : 1) - (b.live ? 0 : 1));
}

const HOME = 'Unpacked. ShadowMountPlus adds it to your home screen';
const REFUSED = {password: 'It needs a password', open: 'Close the app first', sum: 'Not the file it should be', place: 'Unpacked, but not put in place'};
const UNPACKED = {app: 'Installed. New apps reach your home screen in about a minute', game: HOME, image: HOME, packages: 'Unpacked. The PS5 is installing it', files: 'Unpacked in its own folder'};

// What can be done about one of them, the likeliest first. sure: asks to press twice.
export function controls(item) {
  const {kind, id, state, live} = item, post = (label, path, more) => ({label, method: 'POST', path, ...more}), remove = (label, path, more) => ({label, method: 'DELETE', path, ...more});
  if (kind === 'stream') {
    const stop = post(item.update ? 'Stop update' : 'Stop install', '/api/stream/cancel', {sure: true});
    if (live) return [post('Pause', '/api/stream/pause'), stop];
    if (state === 'paused') return [post('Resume', '/api/stream/resume', {main: true}), stop];
    return [post('Try again', '/api/stream/retry', {main: true}), item.disk && post('Download first', '/api/stream/fallback'), post('Clear', '/api/stream/clear')].filter(Boolean);
  }
  if (kind === 'downloads') {
    const at = `/api/downloads/${id}`;
    return [state === 'paused' ? post('Resume', `${at}/resume`, {main: true}) : live ? post('Pause', `${at}/pause`) : post('Try again', `${at}/retry`, {main: true}), remove('Remove', at, {sure: true})];
  }
  if (kind === 'get') return [!live && post('Try again', `/api/get/${id}/retry`, {main: true}), remove('Remove', `/api/get/${id}`, {sure: true})].filter(Boolean);
  if (kind === 'pkg') return live ? [] : [remove('Clear', `/api/pkg/${id}`)];
  if (kind === 'after') {
    if (live) return [post('Stop', '/api/fs/job/cancel', {sure: true})];
    const clear = remove('Clear', '/api/unpack');
    if (item.code === 'password') return [{label: 'Enter password', main: true, password: true}, clear];
    return state === 'failed' && !['place', 'install', 'sum'].includes(item.code) ? [post('Try again', '/api/unpack', {main: true, body: {path: item.path, password: ''}}), clear] : [clear];
  }
  return [remove('Remove', `/api/${kind}/${id}`, {sure: true})];
}

export {ago} from './updates.js';

export function shortName(name, titles) {
  const file = String(name || 'Package').split('/').pop().replace(/\.(pkg|fpkg|rar|zip|7z)$/i, '').replace(/\.part\d+$/i, '');
  const short = file.replace(/^(?:\[[^\]]*\]|\([^)]*\))[-_ ]*/, '').replace(/[-_. [(]*(?:PPSA|CUSA)\d{5}.*$/i, '').replace(/[_.]+/g, ' ').trim();
  const id = (file.toUpperCase().match(/(?:PPSA|CUSA)\d{5}/) || [])[0];
  // What is left can be only a version number
  return /[a-z]{2}/i.test(short) && short !== file ? short : (id && titles && titles.get(id)) || (short.length > 2 ? short : file);
}
