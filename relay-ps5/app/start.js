// SPDX-License-Identifier: GPL-3.0-or-later
// Relay PS5 comes with this app: started when it is not running, and brought up to date when it is older.
import {Payloads} from '@ps5-react/core';
import {BUILD} from './payload.js';
import {alive} from './relay.js';

const wait = time => new Promise(resolve => setTimeout(resolve, time));

// 1 while a restart would cut something short.
export const busy = state => !!(state.pkg_active || (state.job && state.job.state === 'running') || (state.after && state.after.state === 'unpacking') ||
  (state.library && state.library.state === 'removing') ||
  (state.stream && !['done', 'cancelled', 'failed'].includes(state.stream.state)) ||
  (state.downloads || []).some(one => one.state === 'running' || one.state === 'queued') ||
  (state.grabs || []).some(one => one.state !== 'failed') ||
  ['torbox', 'realdebrid', 'alldebrid'].some(id => (state[id] || []).some(one => one.state === 'adding' || one.state === 'waiting')));

// Resolves once Relay PS5 answers. refresh() gives its state or throws; say() tells what is going on.
export async function ready(refresh, say = () => {}) {
  let state = null;
  if (await alive() || await alive()) state = await refresh().catch(() => null);
  if (state && (state.build >= BUILD || busy(state))) return state;
  say(state ? 'Updating Relay PS5' : 'Starting Relay PS5');
  await wait(100);  // sending holds the screen for a moment: show the words first
  const sent = Payloads.send('/app0/relay-ps5.elf');
  if (!sent.ok) {
    if (state) return state;
    throw new Error("Relay PS5 could not be started, because your PS5's payload loader did not answer. Start your jailbreak's loader, then try again.");
  }
  for (let turn = 0; turn < 25; turn++) {
    await wait(750);
    const now = await alive() ? await refresh().catch(() => null) : null;
    if (now && now.build >= BUILD) return now;
  }
  if (state && (state = await refresh().catch(() => null))) return state;
  throw new Error('Relay PS5 was sent to your PS5, but it has not answered. Wait a moment, then try again.');
}
