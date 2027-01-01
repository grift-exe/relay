// SPDX-License-Identifier: GPL-3.0-or-later
// The homebrew catalog as shelves, and how each app stands on this PS5. No screen code here, so it can be tested alone.
import {above} from './updates.js';

// The catalog's categories, the small ones joined.
const GROUPS = [['Console ports', 'console-ports'], ['PC ports', 'pc-ports'], ['Homebrew games', 'homebrew-games', 'showcases'], ['Emulators', 'emulators'], ['Video and music', 'video', 'music'], ['Streaming', 'streaming'], ['Tools', 'utilities', 'tools', 'ai'], ['Stores', 'store']];
const groupOf = category => (GROUPS.find(group => group.includes(category, 1)) || ['More'])[0];

// Apps in the shape of Relay's games, so shelves, covers and search take both. Only what Relay can install.
export function collect(index) {
  const seen = new Set();
  return [...(index.apps || []), ...(index.shared || [])].filter(app => app.status === 'available' && app.format === 'zip' && /^PPSA\d{5}$/.test(app.titleid) && app.id && app.name && !seen.has(app.id) && seen.add(app.id)).map(app => ({
    key: `app/${app.id}`, app: app.id, id: app.titleid, name: app.name, poster: app.icon_small || '', icon: (app.icon_small || '').replace(/-256\.png/, '.png'),
    about: app.description || '', author: app.author || app.owner || '', version: app.version || '', newest: app.content_version || '', bytes: app.size || 0, votes: app.downloads || 0,
    updated: String(app.updated || app.released || '').slice(0, 10), group: groupOf(app.category), reach: app.sandbox || '', twins: (app.conflicts_with || []).length > 0,
    rows: [[0, 0, app.titleid, app.content_version || '']],
  }));
}

const by = value => (a, b) => (value(a) < value(b) ? 1 : value(a) > value(b) ? -1 : 0);
export function groups(apps) {
  const order = [...apps].sort(by(app => app.votes)), names = [...GROUPS.map(group => group[0]), 'More'];
  return [
    {title: 'Most downloaded', games: order.filter(app => app.group !== 'Stores')},   // other stores have their own shelf, the last
    {title: 'Just updated', games: [...apps].sort(by(app => app.updated))},
    ...names.map(title => ({title, games: order.filter(app => app.group === title)})),
  ].filter(shelf => shelf.games.length);
}

// '' when it isn't here, 'Update' when the catalog has a newer one, or else 'Installed'. have: the installed game with its ID.
export const standing = (app, have) => (!have ? '' : !app.twins && app.newest && /^\d+\.\d+\.\d+$/.test(have.version || '') && above(app.newest, have.version) ? 'Update' : 'Installed');

export const ACCESS = {stays: 'Its own files only', leaves: 'The whole PS5'};
