// SPDX-License-Identifier: GPL-3.0-or-later
// Settings: TorBox, connected with a code from a phone or computer, what happens to downloads, and the way to the page
// that does the rest. Nothing to type on the PS5. Connecting TorBox is also the first screen of a new setup.
import {memo, useMemo, useState} from 'react';
import {FocusScope, Image, Text, View} from '@ps5-react/core';
import {ask} from './relay.js';
import {qr, runs} from './qr.js';
import signup from './assets/signup.png';   // torboxReferralUrl of project-config.json, drawn by app-build/build.sh

function Button({id, first, main, label, onPress, onBlur}) {
  return (
    <View focusKey={id} autoFocus={first} onPress={onPress} onBlur={onBlur} className={`px-5 h-[42px] justify-center rounded border-2 ${main ? 'bg-accent border-accent focused:border-ink' : 'bg-raised border-raised focused:border-accent'}`}>
      <Text className={main ? 'font-mono text-label text-canvas' : 'font-mono text-label text-ink'}>{label}</Text>
    </View>
  );
}

// The switches of Relay PS5's own page (web/index.html), in the same words.
const SWITCHES = [
  ['pkg_stream_install', 'Install while downloading', 'Needs space for the game only. Turn off to download the package first.'],
  ['pkg_auto_install', 'Install finished downloads', 'Starts the install when a package has downloaded.'],
  ['pkg_auto_delete', 'Delete packages after installing', 'Frees the space the package used.'],
  ['arc_auto_extract', 'Unpack archives', 'Opens zip, rar and 7z files when they finish.'],
  ['arc_auto_delete', 'Delete archives after unpacking', 'Frees the space the archive used.'],
];

// Bytes a second, in the order that pressing goes through them. 0 is no limit.
const LIMITS = [0, 50e6, 25e6, 10e6, 5e6];
const limitWords = limit => (limit > 0 ? `${Math.round(limit / 1e5) / 10} MB/s` : 'Off');

function Switch({id, name, text, on, value, onPress}) {
  return (
    <View focusKey={id} onPress={onPress} className="px-5 h-[52px] flex-row items-center gap-5 rounded-md bg-panel border-2 border-panel focused:border-accent">
      <View className="flex-1">
        <Text className="font-strong text-body text-ink">{name}</Text>
        <Text className="font-body text-name text-muted truncate">{text}</Text>
      </View>
      {value ? <Text className={`font-mono text-name ${on ? 'text-accent' : 'text-muted'}`}>{value}</Text> : (
        <View className={`w-[46px] h-[26px] px-[4px] flex-row items-center rounded-full ${on ? 'justify-end bg-accent' : 'justify-start bg-line'}`}>
          <View className={`w-[18px] h-[18px] rounded-full ${on ? 'bg-canvas' : 'bg-muted'}`} />
        </View>
      )}
    </View>
  );
}

// In short what README.md says under Copyright and sources.
const NOTICE = "Relay doesn't host any games. Its links lead to outside sites, and game names and covers belong to their owners.";

const CREDIT = 'Game updates build on PatchDL \u00b7 Copyright \u00a9 2026 Knutwurst   https://github.com/knutwurst/ps5-patchdl';

const share = cells => `${(cells / 33 * 100).toFixed(3)}%`;   // of the code's 25 cells and the 4 left blank on each side
const Code = memo(function Code({text}) {
  const pieces = useMemo(() => { const cells = qr(text); return cells && runs(cells); }, [text]);
  if (!pieces) return null;
  return (
    <View className="w-[264px] h-[264px] rounded bg-ink">
      {pieces.map(([row, column, wide]) => <View key={`${row}/${column}`} className="absolute bg-canvas" style={{left: share(column + 4), top: share(row + 4), width: share(wide), height: share(1)}} />)}
    </View>
  );
});

export function Settings({relay, setup, header, close}) {
  const {state, refresh} = relay, settings = (state && state.settings) || {}, auth = state && state.torbox_auth;
  const [joining, setJoining] = useState(false), [flipped, setFlipped] = useState({});
  const [busy, setBusy] = useState(false), [sure, setSure] = useState(false), [said, setSaid] = useState('');
  const on = !!settings.torbox, waiting = !on && !!auth && auth.state === 'waiting', days = settings.torbox_days;
  const send = async (path, body) => {
    if (busy) return;
    setBusy(true);
    setSaid('');
    try { await ask('POST', `/api/torbox/${path}`, body); await refresh(); } catch (problem) { setSaid(String(problem.message || problem)); }
    setBusy(false);
  };
  const leave = () => { if (!sure) return setSure(true); setSure(false); return send('key', {key: ''}); };
  // It shows as switched at once; Relay PS5's own answer takes over after.
  const limit = flipped.limit ?? settings.limit ?? 0;
  const flip = async id => {
    const next = id === 'limit' ? LIMITS[(LIMITS.indexOf(limit) + 1) % LIMITS.length] : !(flipped[id] ?? settings[id]);
    setFlipped(now => ({...now, [id]: next}));
    setSaid('');
    try { await ask('POST', '/api/settings', {[id]: next}); await refresh(); } catch (problem) { setSaid(String(problem.message || problem)); }
    setFlipped(({[id]: done, ...others}) => others);
  };
  const account = (
    <View className={`px-5 h-[84px] flex-row items-center gap-5 rounded-md bg-panel border-l-[3px] ${on ? 'border-l-accent' : 'border-l-line'}`}>
      <View className="flex-1 gap-1">
        <Text className="font-strong text-body text-ink">TorBox</Text>
        <Text className="font-body text-name text-muted">
          {on ? `Connected${days > 0 ? `, ${days} days left on your plan` : ''}` : waiting ? `On your phone or computer, open ${(auth.friendly || auth.url).replace(/^https?:\/\//, '')} and enter this code.` : (auth && auth.error) || 'Have an account? Connect it with a code from your phone.'}
        </Text>
      </View>
      {waiting && <Text className="font-title text-hero text-accent">{auth.code}</Text>}
      {on ? <Button id="torbox" first label={sure ? 'Press again' : 'Disconnect'} onPress={leave} onBlur={() => setSure(false)} />
        : waiting ? <Button id="torbox" first label="Cancel" onPress={() => send('auth/cancel')} />
          : <Button id="torbox" first main label={busy ? 'Getting a code' : 'Connect'} onPress={() => send('auth/start')} />}
      {!on && !waiting && <Button id="join" label="New to TorBox?" onPress={() => setJoining(true)} />}
    </View>
  );
  if (!setup && !joining) return (
    <FocusScope autoFocus onBack={() => { close(); return true; }}>
      <View className="w-screen h-screen bg-canvas">
        {header}
        <View className="px-[58px] pt-7 pb-4 flex-row items-end gap-6">
          <Text className="font-title text-hero text-ink">SETTINGS</Text>
          <Text className="flex-1 pb-2 font-body text-name text-muted truncate">{relay.offline ? 'Lost contact with Relay PS5. This fills in again by itself.' : said}</Text>
        </View>
        <View className="px-[58px] flex-row gap-5">
          <View className="flex-1 gap-2">
            {account}
            {SWITCHES.map(([id, name, text]) => <Switch key={id} id={id} name={name} text={text} on={!!(flipped[id] ?? settings[id])} onPress={() => flip(id)} />)}
            <Switch id="limit" name="Speed limit" text="For all downloads together, so others can use your internet too." on={limit > 0} value={limitWords(limit)} onPress={() => flip('limit')} />
          </View>
          <View className="w-[360px] h-[444px] px-6 pt-6 gap-4 rounded-md bg-panel">
            {state && state.address ? <Code text={state.address} /> : null}
            <View className="gap-2">
              <Text className="font-strong text-head text-ink">Manage from your phone</Text>
              <Text className="font-body text-name text-muted">{state && state.address ? 'On the same Wi-Fi, scan this to browse, add links and follow downloads.' : 'Connect your PS5 to your network to open Relay on your phone.'}</Text>
              <Text className="font-mono text-name text-accent">{(state && state.address || '').replace(/^https?:\/\//, '')}</Text>
            </View>
          </View>
        </View>
        <View className="px-[58px] pt-4 gap-2">
          <Text className="font-mono text-label text-muted">{state ? `Relay PS5 ${state.version}   Firmware ${state.firmware}` : ''}</Text>
          <Text className="font-body text-label text-muted">{NOTICE}</Text>
          <Text className="font-body text-label text-muted">{CREDIT}</Text>
        </View>
      </View>
    </FocusScope>
  );
  const done = setup ? close : () => setJoining(false);
  return (
    <FocusScope autoFocus onBack={() => { done(); return true; }}>
      <View className="w-screen h-screen bg-canvas">
        {header}
        <View className="px-[58px] pt-7 gap-3">
          <Text className="font-title text-hero text-ink">CONNECT TORBOX</Text>
          <Text className="w-[760px] pb-3 font-body text-body text-muted">
            Most games are on sites that only work in a web browser. TorBox fetches them for your PS5. It is a separate service with its own plans.
          </Text>
          <View className={`px-6 py-5 flex-row items-center gap-6 rounded-md bg-panel border-l-[3px] ${on ? 'border-l-accent' : 'border-l-line'}`}>
            <View className="flex-1 gap-1">
              <Text className="font-strong text-head text-ink">TorBox</Text>
              <Text className="font-body text-name text-muted">
                {on ? `Connected${days > 0 ? `, ${days} days left on your plan` : ''}` : waiting ? `On your phone or computer, open ${(auth.friendly || auth.url).replace(/^https?:\/\//, '')} and enter this code.` : said || (auth && auth.error) || 'Have an account? Connect it with a code from your phone.'}
              </Text>
            </View>
            {waiting && <Text className="font-title text-hero text-accent">{auth.code}</Text>}
            {on ? <Button id="torbox" first label={sure ? 'Press again' : 'Disconnect'} onPress={leave} onBlur={() => setSure(false)} />
              : waiting ? <Button id="torbox" first label="Cancel" onPress={() => send('auth/cancel')} />
                : <Button id="torbox" first main label={busy ? 'Getting a code' : 'Connect'} onPress={() => send('auth/start')} />}
          </View>
          {!on && (
            <View className="px-6 py-5 flex-row items-center gap-6 rounded-md bg-panel border-l-[3px] border-l-line">
              <Image source={signup} resizeMode="contain" className="w-[148px] h-[148px]" />
              <View className="flex-1 gap-2">
                <Text className="font-strong text-head text-ink">New to TorBox?</Text>
                <Text className="font-body text-name text-ink">Scan this with your phone to sign up, then come back and press Connect.</Text>
                <Text className="font-body text-name text-muted">Relay may earn TorBox subscription time if you use this referral link.</Text>
                <Text className="font-body text-name text-muted">No TorBox? Relay on your computer downloads without it.</Text>
              </View>
            </View>
          )}
          <View className="pt-4 flex-row">
            <Button id="done" main={setup && on} label={!setup ? 'Back' : on ? 'Browse games' : 'Not now'} onPress={done} />
          </View>
          <Text className="pt-3 font-body text-label text-muted">{NOTICE}</Text>
        </View>
      </View>
    </FocusScope>
  );
}
