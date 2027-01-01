// SPDX-License-Identifier: GPL-3.0-or-later
// Talks to the Relay PS5 payload on this console.
import {useCallback, useEffect, useRef, useState} from 'react';
import {Http} from '@ps5-react/core';

export const RELAY = 'http://127.0.0.1:8135';
export const FOLDER = '/data/homebrew';

// A request on its own goes on trying for 30 s, also when nothing listens. This gives up after so many ms.
async function within(time, path, options) {
  let abort = null;
  const signal = {aborted: false, addEventListener: (name, listener) => { abort = listener; }, removeEventListener: () => { abort = null; }};
  const timer = setTimeout(() => { signal.aborted = true; if (abort) abort(); }, time);
  try { return await Http.request(RELAY + path, {...options, signal}); } finally { clearTimeout(timer); }
}

export const alive = () => within(1500, '/ping', {}).then(response => response.ok, () => false);

export async function ask(method, path, body, time = 60000) {
  const response = await within(time, path, {method, maxBytes: 4 * 1024 * 1024,
    ...(body && {headers: {'Content-Type': 'application/json'}, body: JSON.stringify(body)})});
  let answer = null;
  try { answer = await response.json(); } catch { /* not every answer is JSON */ }
  if (!response.ok || !answer || answer.ok === false) throw new Error((answer && answer.error) || `Relay PS5 answered ${response.status}`);
  return answer;
}

// Relay PS5's state, asked for every few seconds. refresh() asks now.
export function useRelay() {
  const [relay, setRelay] = useState({state: null, installs: [], free: 0, offline: false});
  const last = useRef('');
  const refresh = useCallback(async () => {
    let next;
    try {
      const [state, packages] = await Promise.all([ask('GET', '/api/state', null, 8000), ask('GET', '/api/pkg', null, 8000).catch(() => ({}))]);
      next = {state, installs: packages.installs || [], free: packages.free || 0, offline: false};
    } catch (error) {
      setRelay(now => (now.offline ? now : {...now, offline: true}));
      last.current = '';
      throw error;
    }
    // uptime changes on every answer; nothing on screen shows it
    const text = JSON.stringify([{...next.state, uptime: 0, torrent: 0}, next.installs, Math.round(next.free / 1e8)]);
    if (text !== last.current) { last.current = text; setRelay(next); }
    return next.state;
  }, []);
  useEffect(() => {
    // One at a time: unanswered ones would hold up everything else asked meanwhile.
    let waiting = false;
    const timer = setInterval(() => {
      if (waiting) return;
      waiting = true;
      refresh().catch(() => {}).then(() => { waiting = false; });
    }, 2000);
    return () => clearInterval(timer);
  }, [refresh]);
  return {...relay, refresh};
}
