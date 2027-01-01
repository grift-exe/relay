// SPDX-License-Identifier: GPL-3.0-or-later
// The on-screen keyboard's keys, and its form for passwords: both cases, digits and signs.
import {useState} from 'react';
import {FocusScope, Text, View} from '@ps5-react/core';

export function Key({label, wide, first, onPress}) {
  return (
    <View autoFocus={first} onPress={onPress} className={`${wide ? 'w-[102px]' : 'w-[48px]'} h-[46px] items-center justify-center rounded bg-raised border-2 border-raised focused:border-accent`}>
      <Text className={wide ? 'font-mono text-label text-ink' : 'font-strong text-head text-ink'}>{label}</Text>
    </View>
  );
}

const LETTERS = 'abcdefghijklmnopqrstuvwxyz0123456789'.match(/.{6}/g);
const SIGNS = '.-_@!?()[]{}#$%&*+=/\\:;,\'"<>|~^`'.match(/.{1,6}/g);
const TITLE = 'absolute left-[58px] w-[1000px]';

// Asks for an archive's password. Capital letters matter in one, so what is typed shows exactly.
export function Password({name, wrong, send, close}) {
  const [text, setText] = useState('');
  const [upper, setUpper] = useState(false);
  const [signs, setSigns] = useState(false);
  const type = letter => setText(now => (now.length < 64 ? now + letter : now));
  const erase = () => setText(now => now.slice(0, -1));
  const act = action => {
    if (action === 'square') erase();
    else if (action === 'triangle') { setSigns(false); setUpper(!upper); }
    else return false;
    return true;
  };
  const rows = signs ? SIGNS : LETTERS;
  return (
    <FocusScope trap autoFocus onAction={act} onBack={() => { close(); return true; }}>
      <View className="absolute inset-0 bg-canvas">
        <View className={`${TITLE} top-[56px] gap-2`}>
          <Text className="font-title text-hero text-ink">ARCHIVE PASSWORD</Text>
          <Text className="font-body text-body text-muted truncate">{name}</Text>
        </View>
        <View className="absolute left-[58px] top-[190px] w-[318px] gap-[6px]">
          {rows.map((row, line) => (
            <View key={line} className="flex-row gap-[6px]">
              {[...row].map((letter, at) => <Key key={at} label={upper ? letter.toUpperCase() : letter} first={line === 0 && at === 0} onPress={() => type(upper ? letter.toUpperCase() : letter)} />)}
            </View>
          ))}
          <View className="flex-row gap-[6px]">
            <Key wide label={upper ? 'abc' : 'ABC'} onPress={() => { setSigns(false); setUpper(!upper); }} />
            <Key wide label={signs ? 'Letters' : 'Signs'} onPress={() => setSigns(!signs)} />
            <Key wide label="Delete" onPress={erase} />
          </View>
        </View>
        <View className="absolute left-[440px] top-[190px] w-[782px] gap-6">
          <View className="h-[56px] justify-center border-b-2 border-b-accent">
            <Text className={text ? 'font-mono text-head text-ink' : 'font-body text-body text-muted'}>{text ? `${text}_` : 'Type the password'}</Text>
          </View>
          <Text className="w-[640px] font-body text-body text-muted">
            {wrong ? 'That password did not work. Capital letters and brackets count.' : "Relay tried the one in the game's listing, the ones that worked before and the usual ones. Look for it where the download is listed."}
          </Text>
          <View className="flex-row gap-3">
            <View onPress={() => { if (text) send(text); }} className={`px-6 h-[46px] justify-center rounded border-2 focused:border-ink ${text ? 'bg-accent border-accent' : 'bg-raised border-raised'}`}>
              <Text className={text ? 'font-mono text-name text-canvas' : 'font-mono text-name text-muted'}>Unpack</Text>
            </View>
            <View onPress={close} className="px-6 h-[46px] justify-center rounded bg-raised border-2 border-raised focused:border-accent">
              <Text className="font-mono text-name text-ink">Cancel</Text>
            </View>
          </View>
          <Text className="font-body text-label text-muted">Square deletes, Triangle switches capitals, Circle goes back. Relay remembers a password that works.</Text>
        </View>
      </View>
    </FocusScope>
  );
}
