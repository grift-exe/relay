// SPDX-License-Identifier: GPL-3.0-or-later
// The Library: the games on this PS5, what they take up, updating them and deleting one.
import {memo, useCallback, useEffect, useMemo, useRef, useState} from 'react';
import {FileSystem, FocusScope, Image, ScrollView, Text, useFocusActions, View} from '@ps5-react/core';
import {ask, RELAY} from './relay.js';
import {size} from './downloads.js';
import {kept, kindOf, ordered, sizeOf} from './library.js';
import {news, offer, plainly, summary, tagOf} from './updates.js';

const measured = new Map();   // title ID to bytes: a game folder takes a moment to add up, so once is enough

const Game = memo(function Game({game, bytes, first, going, pick, at, tag}) {
  return (
    <View focusKey={`game/${game.title_id}`} autoFocus={first} onFocus={() => { at.current = `game/${game.title_id}`; }} onPress={() => pick(game)} className="px-3 h-[72px] flex-row items-center gap-4 rounded-md bg-panel border-2 border-panel focused:border-accent">
      <View className="w-[52px] h-[52px] rounded bg-raised">{game.icon && <Image source={{uri: `${RELAY}/api/pkg/icon?title_id=${game.title_id}`}} resizeMode="cover" className="w-[52px] h-[52px] rounded" />}</View>
      <View className="flex-1 gap-1">
        <Text className="font-strong text-body text-ink truncate">{game.name}</Text>
        <Text className="font-mono text-label text-muted">{going ? 'Deleting' : [kindOf(game), game.version && `Version ${plainly(game.version)}`].filter(Boolean).join('   ')}</Text>
      </View>
      {tag ? <View className="px-2 h-[22px] justify-center rounded bg-raised"><Text className="font-mono text-label text-accent">{tag}</Text></View> : null}
      <Text className="font-mono text-name text-ink">{bytes > 0 ? size(bytes) : ''}</Text>
    </View>
  );
});

const ACROSS = 7;

// The same game as a cover. The name shows on the cover's place while there is no picture.
const Tile = memo(function Tile({game, bytes, first, going, pick, at, tag}) {
  return (
    <View focusKey={`game/${game.title_id}`} autoFocus={first} onFocus={() => { at.current = `game/${game.title_id}`; }} onPress={() => pick(game)} className="w-[152px] gap-1 px-[3px] pt-[3px] pb-2 rounded-md border-2 border-transparent focused:border-accent">
      <View className="w-[142px] h-[142px] mb-1 p-3 justify-end rounded overflow-hidden bg-raised">
        <Text className="font-title text-name text-muted line-clamp-4">{game.name.toUpperCase()}</Text>
        {game.icon && <Image source={{uri: `${RELAY}/api/pkg/icon?title_id=${game.title_id}`}} resizeMode="cover" className="absolute left-0 top-0 w-[142px] h-[142px] rounded" />}
        {tag ? <View className="absolute right-2 top-2 px-2 h-[20px] justify-center rounded bg-canvas/90"><Text className="font-mono text-label text-accent">{tag}</Text></View> : null}
        {going && <View className="absolute inset-0 items-center justify-center bg-canvas/80"><Text className="font-mono text-label text-accent">Deleting</Text></View>}
      </View>
      <Text className="font-strong text-name text-ink truncate">{game.name}</Text>
      <Text className="font-mono text-label text-muted">{bytes > 0 ? size(bytes) : ' '}</Text>
    </View>
  );
});

// How the Library was last looked at, for the next time.
const VIEW = `${FileSystem.dataDir}/library-view`;
const seen = () => { try { return String(FileSystem.readFile(VIEW) || ''); } catch { return ''; } };
const keep = (grid, bySize) => { try { FileSystem.writeFile(VIEW, `${grid ? 'grid' : 'list'} ${bySize ? 'size' : 'name'}`); } catch { /* it starts as a grid again */ } };

function Hint({button, children}) {
  return (
    <View className="flex-row items-center gap-2">
      <View className="px-2 h-[22px] justify-center rounded bg-raised"><Text className="font-mono text-label text-muted">{button}</Text></View>
      <Text className="font-mono text-label text-muted">{children}</Text>
    </View>
  );
}

function Choice({first, main, label, onPress}) {
  return (
    <View autoFocus={first} onPress={onPress} className={`px-6 h-[46px] justify-center rounded border-2 ${main ? 'bg-accent border-accent focused:border-ink' : 'bg-raised border-raised focused:border-accent'}`}>
      <Text className={main ? 'font-mono text-name text-canvas' : 'font-mono text-name text-ink'}>{label}</Text>
    </View>
  );
}

// Over the games: whether something newer is out. It only asks when pressed.
const Updates = memo(function Updates({title, text, label, part, busy, check}) {
  return (
    <View focusKey="updates" onPress={check} className="mb-1 px-5 h-[64px] flex-row items-center gap-5 rounded-md overflow-hidden bg-panel border-2 border-panel focused:border-accent">
      <View className="flex-1 gap-1">
        <Text className="font-strong text-body text-ink">{title}</Text>
        <Text className="font-body text-name text-muted truncate">{text}</Text>
      </View>
      {label ? <Text className="font-mono text-label text-accent">{label}</Text> : null}
      {busy && <View className="absolute left-0 bottom-0 h-[3px] bg-accent" style={{width: `${Math.round(part * 100)}%`}} />}
    </View>
  );
});

// Keep is in focus: a second press on the same button must not delete anything.
function Sheet({game, bytes, page, remove, close, about, update}) {
  const why = kept(game);
  return (
    <FocusScope autoFocus onBack={() => { close(); return true; }}>
      <View className="absolute inset-0 items-center justify-center bg-canvas/90">
        <View className="w-[680px] p-8 gap-4 rounded-lg bg-panel border border-line">
          <Text className="font-title text-logo text-ink line-clamp-2">{game.name.toUpperCase()}</Text>
          {about ? <Text className="font-body text-body text-ink">{about}</Text> : null}
          <Text className="font-body text-body text-muted">{why || `Deleting it removes the game from this PS5${bytes > 0 ? ` and frees ${size(bytes)}` : ''}.`}</Text>
          <FocusScope row>
            <View className="pt-2 flex-row gap-3">
              <Choice first label={why || update ? 'Close' : 'Keep'} onPress={close} />
              {update && <Choice main label="Update" onPress={update} />}
              {page && <Choice label="Game page" onPress={page} />}
              {!why && <Choice main={!update} label="Delete game" onPress={remove} />}
            </View>
          </FocusScope>
        </View>
      </View>
    </FocusScope>
  );
}

export function Library({relay, games, find, open, reload, header, close, watch}) {
  const {state, free, refresh, offline} = relay;
  const [view, setView] = useState(() => { const was = seen(); return {grid: !was.includes('list'), bySize: was.includes('size')}; }), {grid, bySize} = view;
  const [picked, setPicked] = useState(null);
  const [said, setSaid] = useState('');
  const [asked, setAsked] = useState('');   // being deleted, before Relay PS5 says so itself
  const [, count] = useState(0);
  const [updates, setUpdates] = useState(null), starting = useRef(''), checking = !!updates && updates.state !== 'idle';
  // Relay PS5 is asked what it knows; only a press makes it ask Sony.
  const look = useCallback(async () => {
    const now = await ask('GET', '/api/updates', null, 8000);
    setUpdates(was => (JSON.stringify(was) === JSON.stringify(now) ? was : now));
    if (!starting.current || now.state === 'starting') return;
    starting.current = '';
    if (now.error) setSaid(now.error); else { await refresh().catch(() => {}); watch(); }
  }, [refresh, watch]);
  useEffect(() => {
    look().catch(() => {});
    const timer = setInterval(() => { look().catch(() => {}); }, checking ? 1000 : 8000);
    return () => clearInterval(timer);
  }, [look, checking]);
  const check = useCallback(async () => {
    setSaid('');
    try { await ask('POST', '/api/updates/check'); await look(); } catch (problem) { setSaid(String(problem.message || problem)); }
  }, [look]);
  const {focus} = useFocusActions(), last = useRef(''), at = useRef(''), jump = useRef('');
  const pick = useCallback(game => { last.current = `game/${game.title_id}`; setPicked(game); }, []);
  const shut = () => setPicked(null);
  const turn = action => {
    const next = action === 'square' ? {grid, bySize: !bySize} : action === 'triangle' ? {grid: !grid, bySize} : null;
    if (!next || picked) return false;
    // The other view keeps the place; another order starts from the top.
    jump.current = action === 'triangle' ? at.current : 'top';
    keep(next.grid, next.bySize);
    setView(next);
    return true;
  };
  useEffect(() => { if (!picked && last.current) focus(last.current); }, [picked, focus]);
  useEffect(() => { reload(); }, [reload]);

  useEffect(() => {
    let here = true;
    (async () => {
      for (const game of games || []) {
        if (!here) return;
        if (game.kind !== 'folder' || measured.has(game.title_id)) continue;
        try { measured.set(game.title_id, (await ask('GET', `/api/library/${game.title_id}`)).size); } catch { continue; }
        if (here) count(now => now + 1);
      }
    })();
    return () => { here = false; };
  }, [games]);

  // The payload says how the deleting went; that is shown once and cleared.
  const work = state && state.library, removing = !!work && work.state === 'removing', going = removing ? work.title_id : asked;
  const result = work && !removing ? `${work.title_id}/${work.state}` : '';
  useEffect(() => {
    if (!result) return;
    const game = (games || []).find(one => one.title_id === work.title_id);
    measured.delete(work.title_id);
    setSaid(work.state === 'done' ? `${game ? game.name : 'The game'} is deleted.` : work.error);
    last.current = '';
    setAsked('');
    ask('DELETE', '/api/library').then(refresh).catch(() => {});
    reload();
  }, [result]);

  const remove = async () => {
    const {title_id: id} = picked;
    shut();
    if (going) return setSaid('Another game is being deleted.');
    setSaid('');
    setAsked(id);
    try { await ask('DELETE', `/api/library/${id}`); await refresh(); } catch (problem) { setAsked(''); setSaid(String(problem.message || problem)); }
  };
  const update = async () => {
    const {title_id: id, name} = picked;
    shut();
    setSaid(`Starting the update of ${name}`);
    try { await ask('POST', `/api/updates/${id}`); starting.current = id; await look(); } catch (problem) { setSaid(String(problem.message || problem)); }
  };
  const tags = useMemo(() => new Map((games || []).map(game => [game.title_id, tagOf(updates, find(game), game)])), [games, updates, find]);
  // What can be updated comes first.
  const list = useMemo(() => { const all = ordered(games || [], measured, bySize), ready = game => tags.get(game.title_id) === 'Update'; return [...all.filter(ready), ...all.filter(game => !ready(game))]; }, [games, tags, bySize, bySize && measured.size]);
  const strip = list.length ? summary(updates, list, Date.now()) : null;
  useEffect(() => {
    const to = jump.current === 'top' ? list[0] && `game/${list[0].title_id}` : jump.current;
    jump.current = '';
    if (to) focus(to);
  }, [view, focus]);
  const taken = list.reduce((sum, game) => sum + sizeOf(game, measured), 0);
  const match = picked && find(picked);
  const rows = [];
  for (let from = 0; grid && from < list.length; from += ACROSS) rows.push(list.slice(from, from + ACROSS));

  return (
    <FocusScope autoFocus onBack={() => { close(); return true; }} onAction={turn}>
      <View className="w-screen h-screen bg-canvas">
        <FocusScope inert={!!picked}>
          <View className="w-screen h-screen">
            {header}
            <View className="px-[58px] pt-7 pb-4 flex-row items-end gap-6">
              <Text className="font-title text-hero text-ink">LIBRARY</Text>
              <Text className="flex-1 pb-2 font-body text-name text-muted truncate">{offline ? 'Lost contact with Relay PS5. This fills in again by itself.' : said || (games ? `${list.length} games` : 'Looking for games')}</Text>
              <View className="pb-2 flex-row gap-5">
                <Hint button="Square">{bySize ? 'By name' : 'By size'}</Hint>
                <Hint button="Triangle">{grid ? 'List' : 'Grid'}</Hint>
              </View>
              <View className="pb-1 items-end">
                <Text className="font-strong text-body text-ink">{free > 0 ? `${size(free)} free` : ''}</Text>
                <Text className="font-mono text-label text-muted">{taken > 0 ? `${size(taken)} in games` : ''}</Text>
              </View>
            </View>
            <ScrollView className="flex-1">
              <View key={grid ? 'grid' : 'list'} className={grid ? 'pl-[53px] pr-[58px] pb-[70px] gap-3' : 'px-[58px] pb-[70px] gap-2'}>
                {strip && <View className={grid ? 'pl-[5px]' : ''}><Updates {...strip} check={strip.busy ? undefined : check} /></View>}
                {rows.map((row, y) => (
                  <View key={y} className="flex-row gap-3">
                    {row.map((game, x) => <Tile key={game.title_id} game={game} bytes={sizeOf(game, measured)} first={!x && !y} going={going === game.title_id} pick={pick} at={at} tag={tags.get(game.title_id)} />)}
                  </View>
                ))}
                {!grid && list.map((game, y) => <Game key={game.title_id} game={game} bytes={sizeOf(game, measured)} first={!y} going={going === game.title_id} pick={pick} at={at} tag={tags.get(game.title_id)} />)}
                {!list.length && (
                  <View autoFocus onPress={close} className="px-5 py-5 gap-1 rounded-md bg-panel border-2 border-panel focused:border-accent">
                    <Text className="font-strong text-head text-ink">{games ? 'No games yet' : 'Looking for games'}</Text>
                    <Text className="font-body text-name text-muted">The games on this PS5 show up here.</Text>
                  </View>
                )}
              </View>
            </ScrollView>
          </View>
        </FocusScope>
        {picked && <Sheet game={picked} bytes={sizeOf(picked, measured)} page={match ? () => { shut(); open(match, last.current); } : null} remove={remove} close={shut} about={news(updates, match, picked, Date.now(), size)} update={(offer(updates, picked) || {}).state === 'ready' && !checking ? update : null} />}
      </View>
    </FocusScope>
  );
}
