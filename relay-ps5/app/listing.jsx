// SPDX-License-Identifier: GPL-3.0-or-later
// One order of games in full, from the last card of a shelf. More of it comes as the focus goes down.
import {useCallback, useState} from 'react';
import {FocusScope, ScrollView, Text, View} from '@ps5-react/core';
import {Cover} from './cover.jsx';

const ACROSS = 7, STEP = 28;

export function Listing({title, games, open, close, header, mine}) {
  const [count, setCount] = useState(STEP);
  const near = useCallback(at => setCount(now => (at >= now - ACROSS * 2 ? Math.min(games.length, now + STEP) : now)), [games]);
  const rows = [];
  for (let at = 0; at < Math.min(count, games.length); at += ACROSS) rows.push(games.slice(at, Math.min(count, at + ACROSS)));
  return (
    <FocusScope autoFocus onBack={() => { close(); return true; }}>
      <View className="w-screen h-screen bg-canvas">
        {header}
        <View className="px-[58px] pt-7 pb-3"><Text className="font-title text-hero text-ink">{title.toUpperCase()}</Text></View>
        <ScrollView className="flex-1">
          <View className="pl-[53px] pt-1 pb-[70px] gap-3">
            {rows.map((row, y) => (
              <View key={row[0].key} className="flex-row gap-3">
                {row.map((game, x) => <Cover key={game.key} game={game} mine={mine(game)} place={`list/${game.key}`} first={!x && !y} at={y * ACROSS + x} open={open} onFocus={near} />)}
              </View>
            ))}
          </View>
        </ScrollView>
      </View>
    </FocusScope>
  );
}
