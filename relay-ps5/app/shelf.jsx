// SPDX-License-Identifier: GPL-3.0-or-later
// A row of games or apps that goes sideways, and the card at its end that opens all of them.
import {useState} from 'react';
import {FocusScope, Image, ScrollView, Text, View} from '@ps5-react/core';
import {Tag} from './cover.jsx';
import dots from './assets/dots.png';

function Card({game, first, show, open, place, mine}) {
  return (
    <View focusKey={place} onPress={() => open(game, place)} autoFocus={first} onFocus={() => show(game, place)}
      className="w-[152px] gap-2 p-[3px] rounded-md border-2 border-transparent focused:border-accent">
      <View className="w-[142px] h-[142px] rounded bg-raised">
        <Image source={{uri: game.poster}} resizeMode="cover" className="w-[142px] h-[142px] rounded" />
        <Tag mine={mine} />
      </View>
      <Text className="font-strong text-name text-ink truncate">{game.name}</Text>
    </View>
  );
}

// The end of a shelf: the next four games of its list, under the dots, and how many there are.
function SeeAll({shelf, count, show, all}) {
  const [lit, setLit] = useState(false), place = `${shelf.title}/all`, more = shelf.games.slice(count, count + 4);
  return (
    <View focusKey={place} onPress={() => all(shelf)} onFocus={() => { setLit(true); show(null, place); }} onBlur={() => setLit(false)}
      className="w-[152px] gap-2 p-[3px] rounded-md border-2 border-transparent focused:border-accent">
      <View className="w-[142px] h-[142px] rounded overflow-hidden bg-raised">
        {more.map((game, at) => (
          <View key={game.key} className="absolute w-[71px] h-[71px]" style={{left: at % 2 ? '50%' : 0, top: at > 1 ? '50%' : 0}}>
            <Image source={{uri: game.poster}} resizeMode="cover" className="w-[71px] h-[71px]" />
          </View>
        ))}
        <Image source={dots} resizeMode="cover" className="absolute left-0 top-0 w-[1164px] h-[400px]" />
        <View className={lit ? 'absolute inset-0 bg-canvas/40' : 'absolute inset-0 bg-canvas/70'} />
        <View className="absolute left-0 right-0 bottom-0 h-[90px] bg-gradient-to-t from-canvas to-transparent" />
        <View className="absolute left-3 bottom-3">
          <Text className="font-title text-logo text-accent">SEE</Text>
          <Text className="font-title text-logo text-accent">ALL</Text>
        </View>
      </View>
      <Text className="font-strong text-name text-ink truncate">{`${shelf.games.length} ${shelf.games[0].app ? 'apps' : 'games'}`}</Text>
    </View>
  );
}

// count: how many of them it shows; the rest of the list is behind See all.
export function Shelf({shelf, first, show, open, all, mine, count = 18}) {
  return (
    <View scrollAnchor className="gap-2">
      <Text className="ml-[58px] font-title text-head text-ink">{shelf.title.toUpperCase()}</Text>
      <FocusScope row>
        <ScrollView horizontal className="ml-[21px] h-[184px]">
          {/* self-start: a stretched row is only as wide as the screen, and the shelf would not scroll.
              32 px is the room a ScrollView leaves beside the focused card, so the first one rests under the heading. */}
          <View className="self-start flex-row gap-3 pl-[32px] pr-[53px]">
            {shelf.games.slice(0, count).map((game, at) => <Card key={game.key} game={game} first={first && at === 0} show={show} open={open} place={`${shelf.title}/${game.key}`} mine={mine(game)} />)}
            {shelf.games.length > count && <SeeAll shelf={shelf} count={count} show={show} all={all} />}
          </View>
        </ScrollView>
      </FocusScope>
    </View>
  );
}
