// SPDX-License-Identifier: GPL-3.0-or-later
// One game: its art, what it is, the package Relay would pick, and everything else on offer.
import {useEffect, useMemo, useRef, useState} from 'react';
import {FocusScope, Image, ScrollView, Text, View} from '@ps5-react/core';
import {ask, FOLDER} from './relay.js';
import {connected, FORMAT_TEXT, releases, serviceName, size} from './downloads.js';
import {details} from './games.js';
import {choose, requests} from './pick.js';

const KIND = {fpkg: 'FPKG', compressed: 'Compressed', image: 'Disk image', full: 'Full-size release'};
const VERDICT = {supported: 'Checks passed', uncertain: 'Needs a check', blocked: 'Blocked'};

function Button({label, main, first, onPress}) {
  return main ? (
    <View autoFocus={first} focusKey="main" onPress={onPress} className="px-6 h-[46px] justify-center rounded bg-accent border-2 border-accent focused:border-ink">
      <Text className="font-mono text-name text-canvas">{label}</Text>
    </View>
  ) : (
    <View autoFocus={first} onPress={onPress} className="px-6 h-[46px] justify-center rounded bg-raised border-2 border-raised focused:border-accent">
      <Text className="font-mono text-name text-ink">{label}</Text>
    </View>
  );
}

function Fact({name, value}) {
  return (
    <View className="flex-row justify-between py-2 border-t border-line">
      <Text className="font-mono text-label text-muted">{name}</Text>
      <Text className="font-mono text-label text-ink">{value}</Text>
    </View>
  );
}

function Pick({pick, choice, account}) {
  return (
    <View className="absolute right-[58px] top-[92px] w-[320px] px-5 pt-4 pb-4 gap-3 rounded-md bg-panel border-t-[3px] border-t-accent">
      {!pick ? <Text className="font-body text-body text-muted">Choosing a package</Text> : !choice ? (
        <>
          <Text className="font-strong text-body text-ink">{account ? 'No clear pick' : 'Needs TorBox'}</Text>
          <Text className="font-body text-name text-muted">
            {account ? 'Nothing here clearly suits this PS5. See all downloads to choose one yourself.' : "This game's files are on sites Relay reaches through TorBox. Connect it and Relay picks the right package for you. Relay on your computer works without it."}
          </Text>
        </>
      ) : (
        <>
          <Text className="font-strong text-head text-ink">{KIND[choice.format] || 'Package'}</Text>
          <View>
            <Fact name="Fits this PS5" value={VERDICT[choice.fit.status]} />
            {choice.size ? <Fact name="Size" value={size(choice.size)} /> : null}
            <Fact name="Firmware" value={choice.requirement ? `${choice.requirement} or later` : 'Not listed'} />
            <Fact name="Source" value={choice.held ? 'Ready on TorBox' : choice.host} />
            {choice.items.length > 1 ? <Fact name="Parts" value={String(choice.items.length)} /> : null}
          </View>
          <Text className="font-body text-label text-muted">{choice.fit.reasons.join('. ')}</Text>
        </>
      )}
    </View>
  );
}

function Everything({list, close, take}) {
  return (
    <FocusScope trap autoFocus onBack={() => { close(); return true; }}>
      <View className="absolute inset-0 bg-canvas/70">
        <View className="absolute right-0 top-0 w-[640px] h-[720px] bg-panel border-l border-line pt-8 px-8 gap-5">
          <Text className="font-title text-head text-ink">ALL DOWNLOADS</Text>
          {list.length ? (
            <ScrollView className="flex-1">
              <View className="gap-2 pb-8">
                {list.flatMap(release => release.hosts.map((place, at) => (
                  <View key={`${release.id}/${place.host}/${at}`} focusable onPress={place.via ? () => take(release, place) : undefined}
                    className="px-4 py-3 gap-1 rounded bg-raised border-2 border-raised focused:border-accent">
                    <Text className={place.via ? 'font-strong text-name text-ink truncate' : 'font-strong text-name text-muted truncate'}>{release.label}</Text>
                    <Text className="font-mono text-label text-muted truncate">
                      {[place.host, place.via ? `through ${serviceName(place.via)}` : 'not covered by your account', release.version, size(release.size), place.links.length > 1 && `${place.links.length} parts`].filter(Boolean).join(', ')}
                    </Text>
                    <Text className="font-mono text-label text-accent">{FORMAT_TEXT[release.format]}</Text>
                  </View>
                )))}
              </View>
            </ScrollView>
          ) : (
            <View focusable><Text className="font-body text-body text-muted">No complete download is listed for this game.</Text></View>
          )}
        </View>
      </View>
    </FocusScope>
  );
}

export function GamePage({game, sources, state, installed, header, back, refresh, connect}) {
  const [items, setItems] = useState(null);
  const [pick, setPick] = useState(null);
  const [error, setError] = useState('');
  const [said, setSaid] = useState('');
  const [open, setOpen] = useState(false);
  const [shot, setShot] = useState('');
  const [turn, setTurn] = useState(0);
  const busy = useRef(false), firmState = useRef(state);
  firmState.current = state;

  useEffect(() => {
    let here = true;
    (async () => {
      setError('');
      try {
        const listings = await Promise.all(game.rows.slice(0, 12).map(async ([source, at]) => ({source: sources[source], data: await ask('GET', `/api/catalog/item?s=${source}&at=${at}`)})));
        if (!here) return;
        setItems(listings);
        const chosen = await choose(game, listings, firmState.current, ask);
        if (here) setPick(chosen);
      } catch (problem) { if (here) setError(problem.message); }
    })();
    return () => { here = false; };
  }, [game, turn, connected(state).join()]);

  const info = useMemo(() => (items ? details(items) : {art: '', shots: [], about: '', age: ''}), [items]);
  const accounts = connected(state).join();
  const list = useMemo(() => (items && pick ? releases(items, accounts.split(',').filter(Boolean), pick.lists) : []), [items, pick, accounts]);
  const choice = pick && pick.choice;
  const facts = [game.release.slice(0, 4), game.votes > 0 && `${game.score.toFixed(2)} / 5`, info.age, game.genre.split(',')[0].replace(/_/g, ' ').toLowerCase(), installed && 'on this PS5'].filter(Boolean);

  const send = async list => {
    if (busy.current) return;
    busy.current = true;
    setSaid('Asking Relay PS5');
    try {
      for (const [path, body] of list) await ask('POST', path, body);
      setSaid('Added. Square opens Downloads.');
      refresh().catch(() => {});
    } catch (problem) { setSaid(problem.message); }
    busy.current = false;
  };
  const get = () => send(requests(game.name, choice, items, connected(state), pick.lists, FOLDER));
  const take = (release, place) => {
    setOpen(false);
    send(place.links.map(link => [`/api/${place.via}`, {link: link.url, dir: FOLDER, password: release.password}]));
  };
  // Relay PS5 ran out of places to try for this game
  const stopped = ((state && state.grabs) || []).find(grab => grab.name === game.name && grab.state === 'failed');
  const clear = () => ask('DELETE', `/api/get/${stopped.id}`).then(() => { setSaid(''); return refresh(); }).catch(problem => setSaid(problem.message));
  const art = shot || info.art || game.poster;

  return (
    <FocusScope autoFocus onBack={() => { back(); return true; }}>
      <View className="absolute inset-0 bg-canvas">
        <Image source={{uri: art}} layer resizeMode="cover" className="absolute inset-0 w-[1280px] h-[720px]" />
        <View className="absolute inset-0 bg-gradient-to-r from-canvas via-canvas/75 to-canvas/20" />
        <View className="absolute inset-x-0 bottom-0 h-[380px] bg-gradient-to-t from-canvas via-canvas/70 to-transparent" />
        <View className="absolute left-[58px] top-[92px] w-[720px] gap-4">
          <Text className="font-mono text-label text-accent">{facts.join('   ')}</Text>
          <Text className="font-title text-hero text-ink line-clamp-3">{game.name.toUpperCase()}</Text>
          <Text className="w-[620px] font-body text-body text-ink line-clamp-4">{info.about}</Text>
          <FocusScope row>
          <View className="flex-row gap-3 pt-2">
            {error ? <Button key="again" first main label="Try again" onPress={() => setTurn(turn + 1)} />
              : !pick ? <Button key="wait" first label="Choosing a package" onPress={() => {}} />
                : pick.safe ? <Button key="get" first main label={`${stopped ? 'Try again' : installed ? 'Get again' : choice.direct && choice.held ? 'Install' : 'Get game'}${choice.size ? `  ${size(choice.size)}` : ''}`} onPress={get} /> : null}
            {stopped && <Button key="clear" label="Clear error" onPress={clear} />}
            {pick && !accounts && <Button key="connect" first={!pick.safe} main={!pick.safe} label="Connect TorBox" onPress={connect} />}
            {pick && <Button key="all" first={!pick.safe && !!accounts} label="All downloads" onPress={() => setOpen(true)} />}
          </View>
          </FocusScope>
          <Text className="font-body text-name text-muted">{error || (stopped ? `${stopped.error}${stopped.tried > 1 ? `. Relay tried ${stopped.tried} links` : ''}` : said)}</Text>
        </View>
        {!error && <Pick pick={pick} choice={choice} account={!!accounts} />}
        <FocusScope row>
          <View className="absolute left-[55px] bottom-[84px] flex-row gap-3">
            {info.shots.slice(0, 6).map(url => (
              <View key={url} focusable onFocus={() => setShot(url)} onBlur={() => setShot('')} className="p-[3px] rounded-md border-2 border-transparent focused:border-accent">
                <Image source={{uri: url}} resizeMode="cover" className="w-[172px] h-[97px] rounded bg-raised" />
              </View>
            ))}
          </View>
        </FocusScope>
        <View className="absolute inset-x-0 top-0">{header}</View>
        {open && <Everything list={list} close={() => setOpen(false)} take={take} />}
      </View>
    </FocusScope>
  );
}
