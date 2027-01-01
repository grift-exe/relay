// SPDX-License-Identifier: GPL-3.0-or-later
// What is downloading or installing, along the foot of every screen.
import {Text, View} from '@ps5-react/core';
import {size, time, transfers} from './downloads.js';

export function Dock({relay, titles}) {
  if (!relay.state) return null;
  const all = transfers(relay.state, relay.installs, titles), first = all[0];
  if (!first) return null;
  const part = first.total > 0 ? Math.min(1, first.done / first.total) : 0;
  const words = relay.offline ? 'Lost contact with Relay PS5' : first.code === 'password' ? 'It needs a password. Open Downloads to type it' : first.error || first.status;
  const figures = [first.total > 0 && `${Math.floor(part * 100)}%`, first.live && first.speed > 0 && `${size(first.speed)}/s`, first.live && first.left > 0 && `${time(first.left)} left`, all.length > 1 && `${all.length - 1} more`].filter(Boolean);
  return (
    <View className="absolute inset-x-0 bottom-0 h-[56px] bg-panel">
      <View className="h-[3px] bg-line"><View className="h-[3px] bg-accent" style={{width: `${(part * 100).toFixed(1)}%`}} /></View>
      <View className="flex-1 px-[58px] flex-row items-center gap-5">
        <Text className="max-w-[460px] font-strong text-name text-ink truncate">{first.name}</Text>
        <Text className="flex-1 font-mono text-label text-muted truncate">{words}</Text>
        <Text className="font-mono text-label text-ink">{figures.join('   ')}</Text>
      </View>
    </View>
  );
}
