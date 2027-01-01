// SPDX-License-Identifier: GPL-3.0-or-later
// What is newer than the installed games: the rules and words of Relay PS5's own page (web/index.html).
export const plainly = version => String(version).replace(/^v?0*(?=\d)/i, '');
export function above(a, b) {
  const x = plainly(a).split('.'), y = plainly(b).split('.');
  for (let at = 0; at < 3; at++) if (+x[at] !== +y[at]) return +x[at] > +y[at];
  return false;
}

// What Sony's servers said about an installed game, until it is that new.
export function offer(updates, game) {
  const found = updates && (updates.games || []).find(one => one.title_id === game.title_id);
  return found && game.version && above(found.next, game.version) ? found : null;
}

// A newer version among the listed downloads. Some lists shorten versions, and those can't be compared.
export function newer(listed, game) {
  if (!listed || !game.version || game.kind === 'store') return '';
  const found = listed.rows.filter(([, , id, version]) => id === game.title_id && /^v?\d+\.\d+\.\d+$/i.test(version) && above(version, game.version)).map(row => plainly(row[3]));
  return found.sort((a, b) => (above(a, b) ? -1 : 1))[0] || '';
}

export const tagOf = (updates, listed, game) => ((offer(updates, game) || {}).state === 'ready' ? 'Update' : newer(listed, game) ? 'Newer' : '');

export const ago = seconds => (seconds < 120 ? 'just now' : seconds < 3600 ? `${Math.floor(seconds / 60)} min ago` : seconds < 86400 ? `${Math.floor(seconds / 3600)} hr ago` : seconds < 172800 ? 'yesterday' : `${Math.floor(seconds / 86400)} days ago`);

// One sentence for a game, or ''. size: how to write a number of bytes.
export function news(updates, listed, game, now, size) {
  const found = offer(updates, game), there = newer(listed, game), next = found ? `Version ${plainly(found.next)}` : '';
  if (found && found.state === 'ready') return `${next} is out${found.size > 0 ? `, up to ${size(found.size)} to download from PlayStation` : ''}.`;
  if (found && found.state === 'firmware') return `${next} is out, but it needs system software ${found.needs}.`;
  if (found && found.state === 'base') return `${next} is out, but for another edition of this game. Your PS5 would refuse it.`;
  if (there) return `Version ${there} is listed on its game page.`;
  if (found) return `${next} is out, but PlayStation's updates only fit games from its store. No download of that version is listed yet.`;
  return updates && updates.at && /^PPSA/.test(game.title_id) ? `Up to date when Relay last checked, ${ago(now / 1000 - updates.at)}.` : '';
}

// The line over the games.
export function summary(updates, games, now) {
  if (!updates) return null;
  if (updates.state === 'checking') return {title: 'Checking for updates', text: updates.of > 0 ? `${updates.done} of ${updates.of} games` : 'Asking PlayStation', part: updates.of > 0 ? updates.done / updates.of : 0, busy: true};
  const bad = updates.state === 'idle' && !updates.title_id ? updates.error : '';
  if (!updates.at) return {title: 'Are your games up to date?', text: bad || "Relay asks PlayStation's update servers about your PS5 games. Nothing updates until you choose it.", label: 'Check for updates'};
  const ready = games.filter(game => (offer(updates, game) || {}).state === 'ready').length;
  return {title: ready ? `${ready} ${ready === 1 ? 'update' : 'updates'} ready` : 'No updates ready', text: bad || `Checked ${ago(now / 1000 - updates.at)}`, label: 'Check again'};
}
