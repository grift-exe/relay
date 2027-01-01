// SPDX-License-Identifier: GPL-3.0-or-later
// Chooses a game's package with the desktop app's own rules: recommend.js here is a copy of the one at the top of the repository.
import './url.js';
import chooser from './recommend.js';
import {connected, hostOf, hostLists, passwordIn} from './downloads.js';

const formatIn = data => (String(data.description || '').match(/(?:^|[\n>])\s*Format:\s*([^\n<]{1,40})/i) || [])[1];

// A game's listings, as the desktop reads them (catalog.js, parse).
export const variantsOf = items => items.map(({source, data}) => ({
  source,
  bytes: Number(data.sizeBytes) > 0 ? Number(data.sizeBytes) : null,
  format: (formatIn(data) || '').trim() || null,
  links: (data.downloadLinks || []).filter(link => link && hostOf(link.url)).map(link => ({name: link.name, url: link.url})),
}));

// What can start on this PS5, from the payloads running now. null is "can't tell", which is not "no".
export function capabilities({known, names = []}) {
  const has = pattern => names.some(name => pattern.test(name)), sure = found => (found ? true : known ? false : null);
  return {
    fakePackage: sure(has(/^kstuff(\.elf)?$/i)),
    compressedGames: has(/ampr.*emu|emu.*ampr/i) ? true : null,
    shadowMount: sure(has(/shadowmount(plus|\+)?(\.elf)?$/i)),
  };
}

// Where Relay PS5 finds the file behind a page by itself (src/resolve.c).
const OPEN = ['pixeldrain.com', 'mediafire.com'];

// ask(method, path, body) answers from Relay PS5. What it can't answer only makes the choice more careful.
export async function choose(game, items, state, ask) {
  const all = variantsOf(items), accounts = connected(state);
  // Without an account only a file's own address works here: the sites' pages need a browser, whatever their links end in.
  const variants = accounts.length ? all : all.map(variant => ({...variant, links: variant.links.filter(link => covered(link.url, OPEN))}));
  const [hosts, payloads, held] = await Promise.all([
    accounts.length ? ask('GET', '/api/debrid/hosters').catch(() => ({})) : {},
    ask('GET', '/api/payloads').catch(() => ({})),
    accounts.includes('torbox') ? ask('POST', '/api/torbox/held', {urls: [...new Set(variants.flatMap(v => v.links.map(link => link.url)))]}).then(answer => answer.held).catch(() => []) : [],
  ]);
  const lists = hostLists(hosts);
  const choice = chooser.recommend(variants, {
    fw: state.firmware, gameId: game.id, held, capabilities: capabilities(payloads), domains: accounts.length ? accounts.flatMap(id => lists[id]) : OPEN,
  });
  return {choice, lists, safe: !!choice && choice.fit.status !== 'blocked' && !(choice.direct && choice.held && choice.fit.status !== 'supported')};
}

const covered = (url, domains) => { const host = hostOf(url); return (domains || []).some(domain => host === domain || host.endsWith(`.${domain}`)); };
const passwordFor = (items, url) => {
  const listing = items.find(({data}) => (data.downloadLinks || []).some(link => link && link.url === url));
  return listing ? passwordIn(listing.data.description) : '';
};

// The requests that fetch a choice. Through TorBox, Relay PS5 gets every place worth trying and moves on by itself when one
// fails; the desktop does the same with the same list. Otherwise every part goes through the account that reaches it, or
// straight from the site.
export function requests(name, choice, items, accounts, lists, dir) {
  const byTorBox = option => option.held || option.items.every(item => covered(item.url, lists.torbox));
  if (accounts.includes('torbox') && byTorBox(choice)) {
    const seen = new Set(), links = route => route.items.map(item => item.url).join(' ');
    const fresh = route => !seen.has(links(route)) && seen.add(links(route));   // two catalogs can list the same link
    const routes = [choice, ...(choice.routes || []).filter(byTorBox)].filter(fresh).map(route => ({
      host: route.host, format: route.format || '', password: passwordFor(items, route.items[0].url), links: route.items.map(item => item.url),
    }));
    return [['/api/get', {name, dir, routes}]];
  }
  const via = accounts.find(id => choice.items.every(item => covered(item.url, lists[id])));
  return choice.items.map(({url}) => {
    if (via) return [`/api/${via}`, {link: url, dir, password: passwordFor(items, url)}];
    return /\.pkg$/i.test(new URL(url).pathname) ? ['/api/stream', {url, dir}] : ['/api/downloads', {url, dir}];
  });
}
