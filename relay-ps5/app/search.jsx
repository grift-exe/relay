// SPDX-License-Identifier: GPL-3.0-or-later
// Finding a game by name. The PS5 gives apps no keyboard here, so this has its own: letters left, results right.
import {memo, useCallback, useMemo, useState} from 'react';
import {FocusScope, ScrollView, Text, View} from '@ps5-react/core';
import {find} from './games.js';
import {Cover} from './cover.jsx';
import {Key} from './keys.jsx';

const KEYS = 'abcdefghijklmnopqrstuvwxyz0123456789'.match(/.{6}/g);
const ACROSS = 5;

const Keyboard = memo(function Keyboard({type, erase, clear}) {
  return (
    <View className="gap-[6px]">
      {KEYS.map(row => (
        <View key={row} className="flex-row gap-[6px]">
          {[...row].map(letter => <Key key={letter} label={letter.toUpperCase()} first={letter === 'a'} onPress={() => type(letter)} />)}
        </View>
      ))}
      <View className="flex-row gap-[6px]">
        <Key wide label="Space" onPress={() => type(' ')} />
        <Key wide label="Delete" onPress={erase} />
        <Key wide label="Clear" onPress={clear} />
      </View>
    </View>
  );
});

// apps: the homebrew section's, and the words that go with them.
export function Search({games, open, close, header, mine, apps}) {
  const [query, setQuery] = useState('');
  const type = useCallback(letter => setQuery(now => (now.length < 32 && (letter !== ' ' || (now && !now.endsWith(' '))) ? now + letter : now)), []);
  const erase = useCallback(() => setQuery(now => now.slice(0, -1)), []);
  const clear = useCallback(() => setQuery(''), []);
  const {found, total} = useMemo(() => find(games, query), [games, query]);
  const rows = [];
  for (let at = 0; at < found.length; at += ACROSS) rows.push(found.slice(at, at + ACROSS));
  const act = action => {
    if (action === 'square') erase();
    else if (action === 'triangle') type(' ');
    else return false;
    return true;
  };
  return (
    <FocusScope autoFocus onAction={act} onBack={() => { close(); return true; }}>
      <View className="w-screen h-screen bg-canvas">
        {header}
        <View className="flex-1 flex-row">
          <View className="ml-[58px] w-[318px] pt-7 gap-5">
            <View className="h-[56px] justify-center border-b-2 border-b-accent">
              <Text className={query ? 'font-title text-head text-ink truncate' : 'font-title text-head text-muted'}>{query ? `${query.toUpperCase()}_` : apps ? 'FIND AN APP' : 'FIND A GAME'}</Text>
            </View>
            <Keyboard type={type} erase={erase} clear={clear} />
            <Text className="font-body text-label text-muted">Square deletes, Triangle adds a space, Circle goes back.</Text>
          </View>
          <View className="flex-1 pt-7">
            <View className="ml-[38px] h-[56px] justify-center">
              <Text className="font-title text-head text-ink">{!query.trim() ? (apps ? 'MOST DOWNLOADED' : 'MOST RATED') : `${total || 'NO'} ${apps ? 'APP' : 'GAME'}${total === 1 ? '' : 'S'}`}</Text>
            </View>
            {found.length ? (
              <ScrollView key={query} className="flex-1">
                <View className="pl-[34px] pt-2 pb-[70px] gap-3">
                  {rows.map(row => <View key={row[0].key} className="flex-row gap-3">{row.map(game => <Cover key={game.key} game={game} mine={mine(game)} place={`search/${game.key}`} open={open} />)}</View>)}
                </View>
              </ScrollView>
            ) : <Text className="ml-[38px] font-body text-body text-muted">Nothing has that name. Try fewer letters.</Text>}
          </View>
        </View>
      </View>
    </FocusScope>
  );
}
