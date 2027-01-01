// SPDX-License-Identifier: GPL-3.0-or-later
// Turns Relay PS5's index into games, the way its own page does (web/index.html, gather).
const POSTERS = 'https://pegasus-dl.dev/api/posters/';
const same = name => name.toLowerCase().replace(/^\[exfat\]\s*/, '').replace(/[^\p{L}\p{N}]+/gu, '');

export function gather({games}) {
  const byName = new Map();
  for (const [source, at, title, id, poster, version, score, votes, release, genre, bytes, added] of games) {
    const key = same(title) || title;
    let game = byName.get(key);
    if (!game) byName.set(key, game = {key, name: title.replace(/^\[exfat\]\s*/i, ''), poster: '', score: 0, votes: 0, release: '', genre: '', added: '', id, bytes: 0, rows: []});
    game.rows.push([source, at, id, version]);
    if (bytes > game.bytes) game.bytes = bytes;
    if (votes > game.votes) Object.assign(game, {score, votes});
    if (added > game.added) game.added = added;
    game.poster ||= poster && (/^https:/.test(poster) ? poster : POSTERS + poster);
    game.release ||= release;
    game.genre ||= genre;
  }
  return [...byName.values()];
}

// Editions of one game share a shelf's place: the same poster, or the same name up to the edition.
const base = name => same(name.replace(/\(.*?\)/g, '').replace(/\s*[-:]?\s*\b(digital|deluxe|ultimate|complete|gold|premium|standard|definitive|special|launch|collector'?s|game of the year|goty)\b.*$/i, '')) || same(name);
function once(games, count = 18) {
  const seen = new Set(), kept = [];
  for (const game of games) {
    const name = base(game.name);
    if (seen.has(name) || seen.has(game.poster)) continue;
    seen.add(name).add(game.poster);
    if (kept.push(game) === count) break;
  }
  return kept;
}

const by = value => (a, b) => (value(a) < value(b) ? 1 : value(a) > value(b) ? -1 : 0);

// The sites' genres, joined where two mean the same and named the way people say them. Most games first.
const GENRES = [['Action', 'ACTION'], ['Adventure', 'ADVENTURE'], ['Role-playing', 'ROLE_PLAYING_GAMES'], ['Horror', 'HORROR'], ['Shooter', 'SHOOTER'], ['Sports', 'SPORTS'], ['Racing', 'RACING'], ['Simulation', 'SIMULATION', 'SIMULATOR'], ['Strategy', 'STRATEGY'], ['Fighting', 'FIGHTING'], ['Puzzle', 'PUZZLE'], ['Family', 'FAMILY', 'EDUCATIONAL'], ['Arcade', 'ARCADE', 'CASUAL'], ['Party', 'PARTY'], ['Music', 'MUSIC/RHYTHM']];
export const genres = GENRES.map(genre => genre[0]);
const isA = genre => { const names = GENRES.find(one => one[0] === genre).slice(1); return game => game.genre.split(/,\s*/).some(name => names.includes(name)); };

// The rows of Discover, for one genre or all of them. count is how much of each order to give.
export function shelves(games, today, genre = '', count = 18) {
  const seen = games.filter(game => game.poster).filter(genre ? isA(genre) : () => true);
  // A few glowing votes should not outrank thousands of good ones.
  const rank = game => (game.score * game.votes + 1600) / (game.votes + 400);
  return [
    {title: 'New releases', games: once(seen.filter(game => game.release && game.release <= today).sort(by(game => game.release)), count)},
    {title: 'Top rated', games: once([...seen].sort(by(rank)), count)},
    {title: 'Just added', games: once([...seen].sort(by(game => game.added)), count)},
  ].filter(shelf => shelf.games.length);
}

// Today as 2026-12-31. The app's JavaScript engine has Date.now() and no Date objects.
export function day(ms) {
  const days = Math.floor(ms / 86400000) + 719468, era = Math.floor(days / 146097), d = days - era * 146097;
  const y = Math.floor((d - Math.floor(d / 1460) + Math.floor(d / 36524) - Math.floor(d / 146096)) / 365);
  const n = d - (365 * y + Math.floor(y / 4) - Math.floor(y / 100)), m = Math.floor((5 * n + 2) / 153);
  const two = value => String(value).padStart(2, '0'), month = m < 10 ? m + 3 : m - 9;
  return `${y + era * 400 + (month < 3 ? 1 : 0)}-${two(month)}-${two(n - Math.floor((153 * m + 2) / 5) + 1)}`;
}

const PICTURES = ['SIXTEEN_BY_NINE_BANNER', 'GAMEHUB_COVER_ART', 'BACKGROUND_LAYER_ART', 'SCREENSHOT', 'FOUR_BY_THREE_BANNER', 'MASTER'];
const plain = text => String(text || '').replace(/<[^>]*>/g, ' ').replace(/&nbsp;/g, ' ').replace(/&quot;/g, '"').replace(/&#0?39;|&rsquo;|&apos;/g, "'").replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&amp;/g, '&').replace(/\s+/g, ' ').trim();

// One Text holds 255 bytes: whole sentences when enough of them fit, or else whole words.
function brief(text) {
  if (!text) return '';
  let end = 0, bytes = 0;
  for (; end < text.length && bytes <= 245; end++) bytes += text.charCodeAt(end) < 128 ? 1 : 3;
  if (end === text.length && /[.!?"')]$/.test(text)) return text;
  const part = text.slice(0, end), sentences = part.match(/^.{100,}[.!?](?=\s)/);
  return sentences ? sentences[0] : `${part.replace(/\s+\S*$/, '')}…`;
}

// The words and pictures of a game page, from its listings: [{source, data}].
export function details(items) {
  const images = items.map(item => (item.data.media || {}).images || []).find(list => list.length) || [];
  const first = items[0] ? items[0].data : {}, psn = first.psn || {};
  const about = plain(psn.description || psn.summary || items.map(({data}) => data.summary || data.synopsis).find(Boolean)
    || items.map(({data}) => String(data.description || '').replace(/^\s*(region|release note|format|password|version|size|variant|contributor|notes?|credits?)\s*:.*$/gim, '')).map(plain).find(text => text.length > 60));
  return {
    art: PICTURES.map(type => images.find(image => image.type === type)).filter(Boolean).map(image => image.url)[0] || '',
    shots: images.filter(image => image.type === 'SCREENSHOT').map(image => image.url),
    age: psn.minimumAge > 0 ? `${psn.minimumAge}+` : '',
    about: brief(about),
  };
}

// "Pokémon Legends: Z-A" as " pokemon legends z a", so words can be looked for by how they start.
const PLAIN = {a: 'àáâãäåā', c: 'çć', e: 'èéêëē', i: 'ìíîïī', n: 'ñ', o: 'òóôõöøō', u: 'ùúûüū', y: 'ýÿ', ss: 'ß', ae: 'æ', oe: 'œ'};
const LETTERS = new Map(Object.entries(PLAIN).flatMap(([to, from]) => [...from].map(letter => [letter, to])));
const words = text => ` ${[...text.toLowerCase().replace(/['’™®©]/g, '')].map(letter => LETTERS.get(letter) || letter).join('').replace(/[^\p{L}\p{N}]+/gu, ' ').trim()}`;
const names = new WeakMap();

// Which listed game a file is, by the ID in its name or else by the name. Editions share an ID: the one the file names, or the plainest.
export function matcher(games) {
  const ids = new Map(), keys = new Map(games.map(game => [game.key, game])), known = new Map();
  for (const game of games) if (game.id) ids.set(game.id, [...(ids.get(game.id) || []), game]);
  const look = (file, name) => {
    const id = (String(file).toUpperCase().match(/(?:PPSA|CUSA)\d{5}/) || [])[0], said = `${words(String(file))} `;
    const long = (a, b) => b.name.length - a.name.length, list = [...(ids.get(id) || [])].sort(long);
    return list.find(game => said.includes(`${words(game.name)} `)) || list[list.length - 1] || keys.get(same(String(name || ''))) || null;
  };
  return (file, name) => {
    const key = `${file}/${name}`;
    if (!known.has(key)) known.set(key, look(file, name));
    return known.get(key);
  };
}

// Games whose name has every word of the query, at the start of a word before inside one, then the most rated.
export function find(games, query, count = 30) {
  const asked = words(query).trim();
  const most = (a, b) => b.votes - a.votes;
  if (!asked) return {found: once(games.filter(game => game.poster).sort(most), count), total: games.length};
  const parts = asked.split(' '), joined = asked.replace(/ /g, ''), hits = [];
  for (const game of games) {
    let name = names.get(game);
    if (!name) names.set(game, name = words(game.name));
    let rank;
    if (name.startsWith(` ${asked}`)) rank = 0;
    else if (parts.every(part => name.includes(` ${part}`))) rank = 1;
    else if (joined.length > 2 && name.trim().split(' ').map(word => word[0]).join('').startsWith(joined)) rank = 1;   // GTA
    // "spiderman" finds Spider-Man; one or two letters inside words would find everything
    else if (joined.length > 2 && name.replace(/ /g, '').includes(joined)) rank = 2;
    else if (joined.length > 2 && parts.every(part => name.includes(part))) rank = 3;
    else continue;
    hits.push([rank, game]);
  }
  hits.sort((a, b) => a[0] - b[0] || most(a[1], b[1]));
  return {found: hits.slice(0, count).map(hit => hit[1]), total: hits.length};
}
