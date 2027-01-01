// SPDX-License-Identifier: GPL-3.0-or-later
// Rest mode once the downloads are done: the switch on Downloads, and the notice before it happens.
import {useEffect, useRef, useState} from 'react';
import {FocusScope, Image, Text, View} from '@ps5-react/core';
import {ask} from './relay.js';
import dots from './assets/dots.png';
import runners from './assets/runners-cut.png';

// For this one time. Relay PS5 takes it back by itself when a game is open at the end.
export function RestSwitch({on, flip}) {
  return (
    <View focusKey="rest" onPress={flip} className="h-[40px] pl-4 pr-3 flex-row items-center gap-4 rounded bg-panel border-2 border-panel focused:border-accent">
      <Text className="font-strong text-name text-ink">Rest mode when done</Text>
      <View className={`w-[38px] h-[22px] px-[3px] flex-row items-center rounded-full ${on ? 'justify-end bg-accent' : 'justify-start bg-line'}`}>
        <View className={`w-[16px] h-[16px] rounded-full ${on ? 'bg-canvas' : 'bg-muted'}`} />
      </View>
    </View>
  );
}

const NOTICE = 120;     // seconds, as Relay PS5 gives (rest.c)

// Lies over everything for the last two minutes. Any way out of it keeps the PS5 on.
export function RestSoon({left, refresh}) {
  const [now, setNow] = useState(left), busy = useRef(false);
  useEffect(() => { setNow(left); }, [left]);
  useEffect(() => { const timer = setInterval(() => setNow(was => Math.max(0, was - 1)), 1000); return () => clearInterval(timer); }, []);
  const stay = async () => {
    if (busy.current) return;
    busy.current = true;
    try { await ask('POST', '/api/rest', {on: false}); await refresh(); } catch { /* still there to press again */ }
    busy.current = false;
  };
  return (
    <FocusScope trap autoFocus onBack={() => { stay(); return true; }}>
      <View className="absolute inset-0 bg-canvas">
        <Image source={runners} resizeMode="cover" className="absolute left-[87px] top-[44px] w-[1107px] h-[467px]" />
        <Image source={dots} resizeMode="cover" className="absolute inset-0 w-[1280px] h-[720px]" />
        <View className="absolute inset-x-[58px] bottom-[52px] flex-row items-end justify-between">
          <View className="gap-3">
            <Text className="font-title text-hero text-ink">EVERYTHING IS DONE</Text>
            <Text className="font-body text-body text-ink">The PS5 is about to go into rest mode.</Text>
          </View>
          <View className="flex-row items-center gap-8">
            <Text className="w-[230px] text-right font-title text-clock text-accent">{`${Math.floor(now / 60)}:${String(now % 60).padStart(2, '0')}`}</Text>
            <View autoFocus focusKey="stay" onPress={stay} className="px-6 h-[46px] justify-center rounded bg-accent border-2 border-accent focused:border-ink">
              <Text className="font-mono text-name text-canvas">Keep it on</Text>
            </View>
          </View>
        </View>
        <View className="absolute inset-x-0 bottom-0 h-[4px] bg-line"><View className="h-[4px] bg-accent" style={{width: `${(Math.min(1, now / NOTICE) * 100).toFixed(1)}%`}} /></View>
      </View>
    </FocusScope>
  );
}
