// SPDX-License-Identifier: GPL-3.0-or-later
// Homebrew: the open PS5 catalog's apps on shelves, and the page of one of them.
import {useCallback, useEffect, useMemo, useRef, useState} from 'react';
import {FocusScope, Image, ScrollView, Text, useFocusActions, View} from '@ps5-react/core';
import {ask, FOLDER} from './relay.js';
import {size, transfers} from './downloads.js';
import {day} from './games.js';
import {ACCESS, groups, standing} from './homebrew.js';
import {Shelf} from './shelf.jsx';
import dots from './assets/dots.png';

const SHOWN = 12;
const many = count => String(count).replace(/\B(?=(\d{3})+$)/g, ',');

// The app in focus: what it is, which a cover alone doesn't say.
function Lead({app}) {
  return (
    <View className="mx-[58px] h-[196px] rounded-lg overflow-hidden bg-panel">
      <Image source={dots} resizeMode="cover" className="absolute left-0 top-0 w-[1164px] h-[400px]" />
      <View className="absolute inset-0 bg-gradient-to-r from-canvas via-canvas/80 to-transparent rounded-lg" />
      <View className="absolute left-[44px] top-0 bottom-0 w-[800px] justify-center gap-2">
        <Text className="font-mono text-label text-accent">{[app.group, app.author, app.votes > 0 && `${many(app.votes)} downloads`].filter(Boolean).join('   ')}</Text>
        <Text className="font-title text-hero text-ink truncate">{app.name.toUpperCase()}</Text>
        <Text className="font-body text-body text-ink line-clamp-3">{app.about}</Text>
      </View>
      <Image key={app.key} source={{uri: app.poster}} resizeMode="cover" className="absolute right-[32px] top-[28px] w-[140px] h-[140px] rounded-md" />
    </View>
  );
}

export function Homebrew({apps, problem, retry, under, open, list, search, queue, reload, close, mine, header}) {
  const rows = useMemo(() => groups(apps || []), [apps]);
  const [lead, setLead] = useState(null), at = useRef(''), {focus} = useFocusActions();
  const show = useCallback((app, place) => { at.current = place; if (app) setLead(app); }, []);
  const all = useCallback(shelf => list(shelf.title, shelf.games), [list]);
  const bar = header(useCallback(id => { at.current = id; }, []));
  useEffect(() => { reload(); }, [reload]);
  // Something lay over it: back to what was in focus.
  const was = useRef(false);
  useEffect(() => { if (was.current && !under && at.current) focus(at.current); was.current = under; }, [under, focus]);
  const act = action => {
    if (action === 'triangle' && apps) search();
    else if (action === 'square') queue();
    else return false;
    return true;
  };
  return (
    <FocusScope autoFocus onAction={act} onBack={() => { close(); return true; }}>
      <View className="w-screen h-screen bg-canvas">
        {bar}
        {rows.length ? (
          <View className="flex-1 pt-5 gap-4">
            <Lead app={lead || rows[0].games[0]} />
            <ScrollView className="flex-1">
              <View className="gap-4 pt-2 pb-[70px]">
                {rows.map((shelf, y) => <Shelf key={shelf.title} shelf={shelf} count={SHOWN} first={!y} show={show} open={open} all={all} mine={mine} />)}
                <Text className="px-[58px] font-body text-label text-muted">This list is the open PS5 homebrew catalog at prosperostore.net. The apps are made by their authors and come from their GitHub pages.</Text>
              </View>
            </ScrollView>
          </View>
        ) : (
          <View className="flex-1 items-center justify-center gap-5">
            <Text className="font-title text-hero text-ink">{problem ? "CAN'T SHOW HOMEBREW" : 'GETTING HOMEBREW'}</Text>
            <Text className="font-body text-body text-muted">{problem || 'The list comes from prosperostore.net.'}</Text>
            <View autoFocus onPress={problem ? retry : close} className="px-6 py-3 rounded bg-ink border-2 border-ink focused:border-accent">
              <Text className="font-mono text-label text-canvas">{problem ? 'Try again' : 'Back'}</Text>
            </View>
          </View>
        )}
      </View>
    </FocusScope>
  );
}

function Fact({name, value}) {
  return (
    <View className="flex-row justify-between py-2 border-t border-line">
      <Text className="font-mono text-label text-muted">{name}</Text>
      <Text className="max-w-[190px] font-mono text-label text-ink truncate">{value}</Text>
    </View>
  );
}

export function HomebrewPage({app, have, relay, titles, header, back, watch, reload}) {
  const {state, installs, refresh} = relay, [said, setSaid] = useState(''), busy = useRef(false);
  const stands = standing(app, have);
  // Its download, or what became of it. Relay names the file by the app's ID.
  const going = state ? transfers(state, installs, titles, true).find(item => item.raw && item.raw.includes(app.id)) : null;
  const live = !!going && going.live, ended = going && going.kind === 'after' && !live ? going.state : '';
  useEffect(() => { reload(); }, [reload]);
  // What became of it replaces what the button said.
  const halted = going && !live ? `${going.key}/${going.state}` : '';
  useEffect(() => { if (halted) setSaid(''); }, [halted]);
  // A new app takes about a minute to reach the home screen, and to count as installed.
  useEffect(() => {
    if (ended !== 'done') return undefined;
    reload();
    const timer = setInterval(reload, 15000);
    return () => clearInterval(timer);
  }, [ended, reload]);
  const install = async () => {
    if (busy.current) return;
    busy.current = true;
    setSaid('Asking the catalog');
    try {
      await ask('DELETE', '/api/unpack').then(refresh).catch(() => {});
      await ask('POST', '/api/homebrew/install', {id: app.app, dir: FOLDER});
      let job = null;
      for (let turn = 0; turn < 60 && (!job || job.state === 'starting'); turn++) { await new Promise(go => setTimeout(go, 700)); job = (await ask('GET', '/api/homebrew')).job; }
      if (!job || job.state === 'starting') throw new Error('The catalog is slow to answer. Look in Downloads in a moment');
      if (job.state === 'failed') throw new Error(job.error);
      setSaid('Added. Square opens Downloads.');
      await refresh();
    } catch (problem) { setSaid(String(problem.message || problem)); }
    busy.current = false;
  };
  const part = live && going.total > 0 ? `  ${Math.floor(Math.min(1, going.done / going.total) * 100)}%` : '';
  const finished = ended === 'done' && stands !== 'Update';
  const label = finished ? 'Done' : live ? `${going.kind === 'after' ? 'Unpacking' : 'Downloading'}${part}` : `${stands === 'Update' ? 'Update' : stands ? 'Install again' : 'Install'}${app.bytes ? `  ${size(app.bytes)}` : ''}`;
  const words = (!live && said) || (going ? going.error || going.status : stands === 'Update' ? `You have version ${have.version}. Close the app before you update it.` : said);
  const today = day(Date.now());
  return (
    <FocusScope autoFocus onBack={() => { back(); return true; }}>
      <View className="absolute inset-0 bg-canvas">
        <Image source={dots} resizeMode="cover" className="absolute inset-0 w-[1280px] h-[720px]" />
        <View className="absolute inset-0 bg-gradient-to-r from-canvas via-canvas/85 to-canvas/40" />
        <View className="absolute left-[58px] top-[116px] w-[720px] gap-4">
          <Text className="font-mono text-label text-accent">{[app.group, app.votes > 0 && `${many(app.votes)} downloads`, stands && (stands === 'Update' ? 'update ready' : 'on this PS5')].filter(Boolean).join('   ')}</Text>
          <Text className="font-title text-hero text-ink line-clamp-3">{app.name.toUpperCase()}</Text>
          <Text className="w-[620px] font-body text-body text-ink line-clamp-5">{app.about}</Text>
          <View className="flex-row pt-2">
            <View autoFocus focusKey="main" onPress={finished ? back : live ? watch : install} className="px-6 h-[46px] justify-center rounded bg-accent border-2 border-accent focused:border-ink">
              <Text className="font-mono text-name text-canvas">{label}</Text>
            </View>
          </View>
          <Text className="w-[620px] font-body text-name text-muted line-clamp-3">{words}</Text>
          {app.twins && <Text className="w-[620px] font-body text-name text-muted">Another app uses the same ID. A PS5 holds one of the two.</Text>}
        </View>
        <View className="absolute right-[58px] top-[116px] w-[320px] px-5 pt-5 pb-4 gap-4 rounded-md bg-panel border-t-[3px] border-t-accent">
          <Image source={{uri: app.icon}} resizeMode="cover" className="w-[280px] h-[280px] rounded bg-raised" />
          <View>
            <Fact name="Made by" value={app.author} />
            <Fact name="Version" value={app.version} />
            {app.updated ? <Fact name="Updated" value={app.updated === today ? 'Today' : app.updated} /> : null}
            <Fact name="Access" value={ACCESS[app.reach] || 'Not listed'} />
          </View>
        </View>
        <View className="absolute inset-x-0 top-0">{header}</View>
      </View>
    </FocusScope>
  );
}
