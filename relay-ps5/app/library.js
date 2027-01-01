// SPDX-License-Identifier: GPL-3.0-or-later
// What the Library shows of the installed games. No screen code here, so it can be tested alone.
export const SELF = 'PPSA98135';

const KINDS = {folder: 'Game folder', image: 'Game image', package: 'Package', store: 'PlayStation Store'};
export const kindOf = game => KINDS[game.kind] || 'Added another way';

// Why a game can't be deleted from here, or ''.
export const kept = game => (game.kind === 'store' ? "This one came from the PlayStation Store. Delete it from the PS5's home screen."
  : KINDS[game.kind] ? '' : "Relay can't tell where this game's files are. Delete it from the PS5's home screen.");

export const sizeOf = (game, sizes) => (game.size > 0 ? game.size : sizes.get(game.title_id) || 0);

const plain = name => name.toLowerCase().replace(/[^\p{L}\p{N}]+/gu, ' ').trim();
export function ordered(games, sizes, bySize) {
  const name = (a, b) => (plain(a.name) < plain(b.name) ? -1 : plain(a.name) > plain(b.name) ? 1 : 0);
  return games.filter(game => game.title_id !== SELF).sort(bySize ? (a, b) => sizeOf(b, sizes) - sizeOf(a, sizes) || name(a, b) : name);
}
