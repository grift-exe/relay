// SPDX-License-Identifier: GPL-3.0-or-later
// The bar along the top: the sections, which L1 and R1 go through, and search.
import {FocusScope, Image, Text, View} from '@ps5-react/core';
import mark from './assets/mark.png';

export const PLACES = ['Discover', 'Homebrew', 'Library', 'Downloads'];

function Hint({children}) {
  return <View className="px-2 h-[22px] justify-center rounded bg-raised"><Text className="font-mono text-label text-muted">{children}</Text></View>;
}

// Without `go` it only says where the app is connected to.
// count: how many downloads there are now.
export function Header({status, place, go, search, settings, onFocus, count = 0}) {
  return (
    <View className="h-[64px] px-[58px] flex-row items-center gap-3 border-b border-line">
      <Image source={mark} resizeMode="contain" className="w-[26px] h-[28px]" />
      <Text className="font-title text-logo text-accent">RELAY</Text>
      {go && (
        <FocusScope row>
          <View className="flex-1 ml-6 flex-row items-center gap-2">
            <Hint>L1</Hint>
            {PLACES.map(name => (
              <View key={name} focusKey={`tab/${name}`} onPress={() => go(name)} className="px-3 h-[36px] flex-row items-center gap-2 rounded border-2 border-transparent focused:border-accent">
                <Text className={name === place ? 'font-strong text-body text-ink' : 'font-strong text-body text-muted'}>{name}</Text>
                {name === 'Downloads' && count > 0 && <View className="px-2 h-[18px] justify-center rounded bg-accent"><Text className="font-mono text-label text-canvas">{count}</Text></View>}
                {name === place && <View className="absolute left-3 right-3 bottom-0 h-[3px] bg-accent" />}
              </View>
            ))}
            <Hint>R1</Hint>
            <View className="flex-1" />
            {search && (
              <View focusKey="search" onPress={search} onFocus={() => onFocus('search')} className="px-4 h-[36px] flex-row items-center gap-3 rounded bg-raised border-2 border-raised focused:border-accent">
                <Text className="font-strong text-name text-ink">Search</Text>
                <Text className="font-mono text-label text-muted">Triangle</Text>
              </View>
            )}
            {settings && (
              <View focusKey="settings" onPress={settings} onFocus={onFocus && (() => onFocus('settings'))} className="px-4 h-[36px] flex-row items-center gap-3 rounded bg-raised border-2 border-raised focused:border-accent">
                <Text className="font-strong text-name text-ink">Settings</Text>
                <Text className="font-mono text-label text-muted">Options</Text>
              </View>
            )}
          </View>
        </FocusScope>
      )}
      {!go && <View className="flex-1" />}
      {(!go || !settings) && <Text className="font-mono text-label text-muted">{status}</Text>}
    </View>
  );
}
