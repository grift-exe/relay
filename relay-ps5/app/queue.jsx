// SPDX-License-Identifier: GPL-3.0-or-later
// The Downloads screen: everything that moves or needs attention, what can be done about it, and what came before.
import {memo, useCallback, useEffect, useMemo, useRef, useState} from 'react';
import {FocusScope, Image, ScrollView, Text, View} from '@ps5-react/core';
import {ask} from './relay.js';
import {ago, controls, shortName, size, time, transfers} from './downloads.js';
import {details} from './games.js';
import {Password} from './keys.jsx';
import {RestSwitch} from './rest.jsx';
import dots from './assets/dots.png';
import runners from './assets/runners-cut.png';

function Action({id, first, label, main, onPress, onBlur}) {
  return (
    <View focusKey={id} autoFocus={first} onPress={onPress} onBlur={onBlur} className={`px-4 h-[40px] justify-center rounded border-2 ${main ? 'bg-accent border-accent focused:border-ink' : 'bg-raised border-raised focused:border-accent'}`}>
      <Text className={main ? 'font-mono text-label text-canvas' : 'font-mono text-label text-ink'}>{label}</Text>
    </View>
  );
}

const partOf = item => (item.total > 0 ? Math.min(1, item.done / item.total) : 0);
const figuresOf = item => [item.total > 0 && `${size(item.done) || '0 MB'} of ${size(item.total)}`, item.live && item.speed > 0 && `${size(item.speed)}/s`, item.live && item.left > 0 && `${time(item.left)} left`].filter(Boolean).join('   ');

function Actions({item, first, sure, unsure, run}) {
  const list = controls(item);
  return (
    <FocusScope row>
      <View className="flex-row gap-3">
        {list.length ? list.map((control, at) => {
          const id = `${item.key}/${at}`;
          return <Action key={at} id={id} first={first && at === 0} main={control.main} label={sure === id ? 'Press again' : control.label} onPress={() => run(item, control, id)} onBlur={unsure} />;
        }) : <Action id={`${item.key}/0`} first={first} label="Working" onPress={() => {}} />}
      </View>
    </FocusScope>
  );
}

// A screenshot: the other wide pictures carry the game's name, which would sit under ours. Then those, then the cover. '' until known.
const pictures = new Map();
function useArt(game, sources) {
  const [, seen] = useState(0), key = game ? game.key : '';
  useEffect(() => {
    if (!game || pictures.has(key)) return undefined;
    let here = true;
    Promise.all(game.rows.slice(0, 6).map(([source, at]) => ask('GET', `/api/catalog/item?s=${source}&at=${at}`).then(data => ({source: sources[source], data}), () => null)))
      .then(items => { const {shots, art} = details(items.filter(Boolean)); return shots[0] || art; }, () => '')
      .then(art => { pictures.set(key, art || game.poster); if (here) seen(count => count + 1); });
    return () => { here = false; };
  }, [key]);
  return pictures.get(key) || '';
}

// The first one, over its game's picture, the way Discover shows a game.
function Lead({item, game, sources, ...rest}) {
  const art = useArt(game, sources), part = partOf(item);
  return (
    <View scrollAnchor className="h-[300px] rounded-lg overflow-hidden bg-panel">
      {art ? <Image source={{uri: art}} resizeMode="cover" className="absolute left-0 top-0 w-[1164px] h-[300px] rounded-lg" /> : null}
      <Image source={dots} resizeMode="cover" className="absolute left-0 top-0 w-[1164px] h-[300px] rounded-lg" />
      <View className="absolute inset-0 bg-gradient-to-r from-canvas via-canvas/70 to-transparent rounded-lg" />
      <View className="absolute inset-x-0 bottom-0 h-[170px] bg-gradient-to-t from-canvas to-transparent" />
      <View className="absolute left-[36px] right-[36px] bottom-[32px] flex-row items-end gap-6">
        <View className="flex-1 gap-3">
          <Text className="font-mono text-label text-accent">{item.status}</Text>
          <Text className="font-title text-hero text-ink line-clamp-2">{(game ? game.name : item.name).toUpperCase()}</Text>
          {item.error ? <Text className="font-body text-body text-ink line-clamp-2">{item.error}</Text> : null}
          <Text className="font-mono text-label text-ink">{figuresOf(item) || ' '}</Text>
        </View>
        <View className="items-end gap-4">
          {item.total > 0 ? <Text className="font-title text-hero text-ink">{`${Math.floor(part * 100)}%`}</Text> : null}
          <Actions item={item} first {...rest} />
        </View>
      </View>
      <View className="absolute inset-x-0 bottom-0 h-[6px] bg-line"><View className="h-[6px] bg-accent" style={{width: `${(part * 100).toFixed(1)}%`}} /></View>
    </View>
  );
}

function Row({item, game, ...rest}) {
  const part = partOf(item), figures = [item.total > 0 && `${Math.floor(part * 100)}%`, figuresOf(item)].filter(Boolean).join('   ');
  return (
    <View scrollAnchor className="h-[104px] rounded-md overflow-hidden bg-panel">
      <View className="h-[101px] flex-row items-center gap-5 pr-5">
        <View className="w-[101px] h-[101px] bg-raised">
          {game && game.poster ? <Image source={{uri: game.poster}} resizeMode="cover" className="w-[101px] h-[101px]" /> : <Image source={dots} resizeMode="cover" className="absolute right-0 top-0 w-[1164px] h-[400px]" />}
        </View>
        <View className="flex-1 gap-1">
          <Text className="font-strong text-head text-ink truncate">{game ? game.name : item.name}</Text>
          <Text className={item.error ? 'font-body text-name text-ink truncate' : 'font-body text-name text-muted truncate'}>{item.error || item.status}</Text>
          {figures ? <Text className="font-mono text-label text-muted">{figures}</Text> : null}
        </View>
        <Actions item={item} {...rest} />
      </View>
      <View className="h-[3px] bg-line"><View className="h-[3px] bg-accent" style={{width: `${(part * 100).toFixed(1)}%`}} /></View>
    </View>
  );
}

// What came before, each game once, as covers. A listed one opens its page.
const Earlier = memo(function Earlier({list, open}) {
  return (
    <View className="pt-5 gap-3">
      <Text className="font-title text-head text-ink">EARLIER</Text>
      <View className="flex-row flex-wrap gap-3 ml-[-5px]">
        {list.map(({key, name, game, note}) => (
          <View key={key} focusKey={`old/${key}`} focusable onPress={game ? () => open(game, `old/${key}`) : undefined} className="w-[152px] gap-1 p-[3px] rounded-md border-2 border-transparent focused:border-accent">
            <View className="w-[142px] h-[142px] mb-1 p-3 justify-end rounded overflow-hidden bg-raised">
              <Text className="font-title text-name text-muted line-clamp-4">{name.toUpperCase()}</Text>
              {game && game.poster ? <Image source={{uri: game.poster}} resizeMode="cover" className="absolute left-0 top-0 w-[142px] h-[142px] rounded" /> : null}
            </View>
            <Text className="font-strong text-name text-ink truncate">{name}</Text>
            <Text className="font-mono text-label text-muted truncate">{note}</Text>
          </View>
        ))}
      </View>
    </View>
  );
});

function Nothing({close}) {
  return (
    <View autoFocus focusKey="none" onPress={close} className="h-[300px] rounded-lg overflow-hidden bg-canvas border-2 border-line focused:border-accent">
      <Image source={runners} resizeMode="cover" className="absolute right-[44px] top-[20px] w-[607px] h-[256px]" />
      <Image source={dots} resizeMode="cover" className="absolute left-[4px] top-[4px] w-[1152px] h-[288px]" />
      <View className="absolute left-[36px] bottom-[32px] gap-3">
        <Text className="font-title text-hero text-ink">ALL CLEAR</Text>
        <Text className="font-body text-body text-ink">Nothing is downloading. Pick a game and press Get game.</Text>
      </View>
    </View>
  );
}

export function Queue({relay, titles, match, sources, open, header, close}) {
  const {state, installs, offline, refresh} = relay;
  const [history, setHistory] = useState([]);
  const [sure, setSure] = useState('');
  const [said, setSaid] = useState('');
  const [locked, setLocked] = useState(null);
  const busy = useRef(false);
  const all = state ? transfers(state, installs, titles, true) : [];
  // A finished download moves to the list below, so that is asked for again whenever the count changes.
  const count = all.length;
  useEffect(() => { ask('GET', '/api/history').then(answer => setHistory(answer.history || [])).catch(() => {}); }, [count]);
  const unsure = useCallback(() => setSure(''), []);

  const send = async (method, path, body) => {
    if (busy.current) return;
    busy.current = true;
    setSaid('');
    try { await ask(method, path, body); await refresh(); } catch (problem) { setSaid(String(problem.message || problem)); }
    busy.current = false;
  };
  const run = (item, control, id) => {
    if (control.password) return setLocked(item);
    if (control.sure && sure !== id) return setSure(id);
    setSure('');
    return send(control.method, control.path, control.body);
  };
  // Offered while something moves. Relay PS5 says whether it is asked for.
  const resting = !!(state && state.rest && state.rest.state !== 'off'), moving = all.some(item => item.live);
  const unlock = password => { const {path} = locked; setLocked(null); send('POST', '/api/unpack', {path, password}); };
  const earlier = useMemo(() => {
    const now = Math.floor(Date.now() / 1000), once = new Map();
    for (const item of history) {
      const name = shortName(item.name, titles), game = match(item.name, name), key = game ? game.key : name;
      if (!once.has(key)) once.set(key, {key, game, name: game ? game.name : name, note: [size(item.size), ago(now - item.time)].filter(Boolean).join('  ')});
    }
    return [...once.values()].slice(0, 21);
  }, [history, titles, match]);

  return (
    <FocusScope autoFocus onBack={() => { close(); return true; }}>
      <View className="w-screen h-screen bg-canvas">
        <FocusScope inert={!!locked}>
          <View className={locked ? 'hidden' : 'w-screen h-screen'}>
            {header}
            <View className="px-[58px] pt-7 pb-4 flex-row items-end gap-6">
              <Text className="font-title text-hero text-ink">DOWNLOADS</Text>
              <Text className="flex-1 pb-2 font-body text-name text-muted truncate">{offline ? 'Lost contact with Relay PS5. This fills in again by itself.' : said || (resting ? 'The PS5 rests when everything is done, unless a game is open.' : moving ? 'You can leave Relay. This keeps going, but not in rest mode.' : '')}</Text>
              {state && state.rest && (moving || resting) ? <RestSwitch on={resting} flip={() => send('POST', '/api/rest', {on: !resting})} /> : null}
            </View>
            <ScrollView className="flex-1">
              <View className="px-[58px] pb-[60px] gap-3">
                {all.map((item, at) => {
                  const shared = {item, game: match(item.raw, item.name), sure, unsure, run};
                  return at ? <Row key={item.key} {...shared} /> : <Lead key={item.key} {...shared} sources={sources} />;
                })}
                {!count && <Nothing close={close} />}
                {earlier.length ? <Earlier list={earlier} open={open} /> : null}
              </View>
            </ScrollView>
          </View>
        </FocusScope>
        {locked && <Password name={locked.file} wrong={/did not work/.test(locked.error)} send={unlock} close={() => setLocked(null)} />}
      </View>
    </FocusScope>
  );
}
