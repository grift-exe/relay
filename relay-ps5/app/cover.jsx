// SPDX-License-Identifier: GPL-3.0-or-later
// A game as its cover and name, in a grid. The name shows on the cover's place until the picture is in.
import {memo} from 'react';
import {Image, Text, View} from '@ps5-react/core';

// What is known about it on this PS5: true, or the word to show.
export function Tag({mine}) {
  return mine ? <View className="absolute right-2 top-2 px-2 h-[20px] justify-center rounded bg-canvas/90"><Text className="font-mono text-label text-accent">{mine === true ? 'Installed' : mine}</Text></View> : null;
}

export const Cover = memo(function Cover({game, place, first, at, open, onFocus, mine}) {
  return (
    <View focusKey={place} autoFocus={first} onFocus={onFocus && (() => onFocus(at))} onPress={() => open(game, place)} className="w-[152px] gap-2 p-[3px] rounded-md border-2 border-transparent focused:border-accent">
      <View className="w-[142px] h-[142px] p-3 justify-end rounded bg-raised">
        <Text className="font-title text-name text-muted line-clamp-4">{game.name.toUpperCase()}</Text>
        {game.poster ? <Image source={{uri: game.poster}} resizeMode="cover" className="absolute left-0 top-0 w-[142px] h-[142px] rounded" /> : null}
        <Tag mine={mine} />
      </View>
      <Text className="font-strong text-name text-ink truncate">{game.name}</Text>
    </View>
  );
});
