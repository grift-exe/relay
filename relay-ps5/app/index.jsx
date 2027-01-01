// SPDX-License-Identifier: GPL-3.0-or-later
// Relay for the PS5's Games tab: the desktop app's look, on top of the Relay PS5 payload.
import {memo, useCallback, useEffect, useMemo, useRef, useState} from 'react';
import {AppRegistry, FileSystem, FocusScope, Image, ReleaseImages, ScrollView, Text, useFocusActions, View} from '@ps5-react/core';
import {day, find, gather, genres, matcher, shelves} from './games.js';
import {ask, useRelay} from './relay.js';
import {connected, transfers} from './downloads.js';
import {ready} from './start.js';
import {GamePage} from './game.jsx';
import {Search} from './search.jsx';
import {Settings} from './settings.jsx';
import {Queue} from './queue.jsx';
import {Dock} from './dock.jsx';
import {Header, PLACES} from './header.jsx';
import {Library} from './library.jsx';
import {Listing} from './listing.jsx';
import {Shelf} from './shelf.jsx';
import {RestSoon} from './rest.jsx';
import {Homebrew, HomebrewPage} from './homebrew.jsx';
import {collect, standing} from './homebrew.js';
import dots from './assets/dots.png';
import runners from './assets/runners.png';

function Hero({game}) {
  const facts = [game.votes > 0 && `${game.score.toFixed(2)} / 5`, game.votes > 0 && `${String(game.votes).replace(/\B(?=(\d{3})+$)/g, ',')} ratings`, game.release.slice(0, 4)].filter(Boolean);
  return (
    <View className="mx-[58px] h-[286px] rounded-lg overflow-hidden bg-panel">
      <Image source={{uri: game.poster}} resizeMode="cover" className="absolute inset-0 w-[1164px] h-[286px] rounded-lg" />
      <Image source={dots} resizeMode="cover" className="absolute inset-0 w-[1164px] h-[286px] rounded-lg" />
      <View className="absolute inset-0 bg-gradient-to-r from-canvas via-canvas/70 to-transparent rounded-lg" />
      <View className="absolute left-[44px] bottom-[30px] w-[680px] gap-3">
        <Text className="font-mono text-label text-accent">{facts.join('   ')}</Text>
        <Text className="font-title text-hero text-ink line-clamp-3">{game.name.toUpperCase()}</Text>
        <Text className="font-body text-body text-ink">{game.genre.replace(/_/g, " ").replace(/,\s*/g, ", ")}</Text>
      </View>
    </View>
  );
}

function Notice({title, text, retry}) {
  return (
    <View className="flex-1 items-center justify-center gap-5">
      <Text className="font-title text-hero text-ink">{title.toUpperCase()}</Text>
      <Text className="font-body text-body text-muted">{text}</Text>
      {retry && (
        <View autoFocus onPress={retry} className="px-6 py-3 rounded bg-ink border-2 border-ink focused:border-accent">
          <Text className="font-mono text-label text-canvas">Try again</Text>
        </View>
      )}
    </View>
  );
}

// The same picture the PS5 shows while the app starts, so the intro holds until the games are in.
function Intro({words}) {
  return (
    <View className="w-screen h-screen bg-canvas">
      <Image source={runners} resizeMode="cover" className="absolute inset-0 w-[1280px] h-[720px]" />
      <View className="absolute inset-x-0 bottom-[56px] items-center">
        <Text className="font-mono text-label text-muted">{words}</Text>
      </View>
    </View>
  );
}

function Genres({genre, choose, at}) {
  return (
    <FocusScope row>
      <ScrollView horizontal className="ml-[21px] h-[40px]">
        <View className="self-start flex-row gap-1 pl-[25px] pr-[53px]">
          {['', ...genres].map(name => (
            <View key={name} focusKey={`genre/${name}`} onPress={() => choose(name)} onFocus={() => { at.current = `genre/${name}`; }} className="px-3 h-[36px] justify-center rounded border-2 border-transparent focused:border-accent">
              <Text className={name === genre ? 'font-strong text-name text-accent' : 'font-strong text-name text-muted'}>{name || 'Everything'}</Text>
            </View>
          ))}
        </View>
      </ScrollView>
    </FocusScope>
  );
}

// Its own component, so that progress and an open game never redraw the rows.
const Home = memo(function Home({all, today, open, list, mine, at: here}) {
  const [genre, setGenre] = useState('');
  const rows = useMemo(() => shelves(all, today, genre, 210), [all, today, genre]);
  const [featured, setFeatured] = useState(rows[0].games[0]);
  // What to come back to when something opened before anything here had the focus: the setup screen.
  useEffect(() => { here.current ||= `${rows[0].title}/${rows[0].games[0].key}`; }, []);
  const show = useCallback((game, place) => { here.current = place; if (game) setFeatured(game); }, [here]);
  const choose = useCallback(name => { setGenre(name); setFeatured(shelves(all, today, name)[0].games[0]); }, [all, today]);
  const whole = useCallback(shelf => list(genre ? `${genre}: ${shelf.title}` : shelf.title, shelf.games), [genre, list]);
  return (
    <View className="flex-1 pt-5 gap-4">
      <Hero game={featured} />
      <ScrollView className="flex-1">
        <View className="gap-4 pb-[60px]">
          {/* The room a ScrollView leaves over the focused shelf stays empty of these. */}
          <View className="pb-[18px]"><Genres genre={genre} choose={choose} at={here} /></View>
          {rows.map((shelf, at) => <Shelf key={`${genre}/${shelf.title}`} shelf={shelf} first={!genre && at === 0} show={show} open={open} all={whole} mine={mine} />)}
        </View>
      </ScrollView>
    </View>
  );
});

// Setting up is offered once by itself; after "Not now" it waits in Settings.
const ASKED = `${FileSystem.dataDir}/setup-asked`;
const asked = () => { try { return !!FileSystem.readFile(ASKED); } catch { return false; } };
const answered = () => { try { FileSystem.writeFile(ASKED, '1'); } catch { /* it asks again next time */ } };

function App() {
  const relay = useRelay(), {refresh} = relay;
  const [today, setToday] = useState('');
  const [all, setAll] = useState([]);
  const [sources, setSources] = useState([]);
  const [games, setGames] = useState(null);
  const installed = useMemo(() => new Map((games || []).map(one => [one.title_id, one.name])), [games]);
  const owned = useMemo(() => new Set((games || []).map(one => one.name.toLowerCase())), [games]);
  const mine = useCallback(game => installed.has(game.id) || owned.has(game.name.toLowerCase()), [installed, owned]);
  const reload = useCallback(() => ask('GET', '/api/pkg/installed').then(answer => setGames(answer.games)).catch(() => {}), []);
  // The homebrew list: null until it is in. Relay PS5 fetches it once the app asks, so it can take a moment.
  const [brew, setBrew] = useState(null), [brewless, setBrewless] = useState(''), fetching = useRef(false);
  const stock = useCallback(async () => {
    if (fetching.current) return;
    fetching.current = true;
    setBrewless('');
    try {
      let now = await ask('GET', '/api/homebrew');
      for (let turn = 0; now.busy && turn < 40; turn++) { await new Promise(go => setTimeout(go, 1000)); now = await ask('GET', '/api/homebrew'); }
      if (!now.updated) throw new Error(now.error || 'The homebrew catalog did not answer');
      setBrew(collect(await ask('GET', '/api/homebrew/index')));
    } catch (problem) { setBrewless(String(problem.message || problem)); }
    fetching.current = false;
  }, []);
  const everything = useMemo(() => [...all, ...(brew || [])], [all, brew]);
  const present = useMemo(() => new Map((games || []).map(one => [one.title_id, one])), [games]);
  const brewed = useCallback(app => standing(app, present.get(app.id)), [present]);
  const titles = useMemo(() => new Map([...everything.map(one => [one.id, one.name]), ...installed].filter(one => one[0] && one[1])), [everything, installed]);
  const [game, setGame] = useState(null);
  const from = useRef(''), {focus} = useFocusActions();
  const open = useCallback((next, place) => { from.current = place; setGame(next); }, []);
  // Back on the rows: the game that was opened is the one in focus.
  useEffect(() => { if (!game && from.current) focus(from.current); }, [game, focus]);
  const [problem, setProblem] = useState(null);
  const [words, setWords] = useState('Loading games');
  const [searching, setSearching] = useState(false);
  const [listing, setListing] = useState(null);
  const [place, setPlace] = useState('Discover');
  const [settings, setSettings] = useState('');   // 'open', or 'setup' the first time
  const openSettings = useCallback(() => setSettings('open'), []);
  // A game opened from Downloads lies over it; one that Downloads was opened from lies under it.
  const [over, setOver] = useState(false);
  const queueing = place === 'Downloads' && !over, shelved = place === 'Library', brewing = place === 'Homebrew';
  // here: what is in focus on Discover. kept: what was, when something opened over it; coming back moves the focus first.
  const here = useRef(''), kept = useRef('');
  // Downloads opened from a game's page goes back to the section that page was opened in.
  const under = useRef('Discover');
  const queue = useCallback(() => setPlace(now => { under.current = now; return 'Downloads'; }), []);
  const home = useCallback(() => setPlace('Discover'), []);
  const match = useMemo(() => matcher(everything), [everything]);
  const revisit = useCallback((next, place) => { setOver(true); open(next, place); }, [open]);
  const shutGame = useCallback(() => { setGame(null); setOver(false); }, []);
  const list = useCallback((title, games) => setListing({title, games}), []);
  const known = useMemo(() => new Map([...(brew || []), ...all].map(one => [one.id, one])), [all, brew]);
  // The listed game an installed one is: by its ID, or else by exactly its name.
  const listed = useCallback(one => known.get(one.title_id) || find(all, one.name, 1).found.filter(game => game.name.toLowerCase() === one.name.toLowerCase())[0], [all, known]);
  const search = useCallback(() => setSearching(true), []);
  const leave = () => { from.current = ''; setSearching(false); };
  // Out of search: back to what was in focus before it.
  useEffect(() => { if (!searching && !listing && place === 'Discover' && kept.current) focus(kept.current); }, [searching, listing, focus]);

  // Out of the other sections: back to the game's page, or to what was in focus before.
  const back = useRef('');
  back.current = game ? 'main' : kept.current;
  useEffect(() => { if ((place === 'Discover' || (game && place !== 'Downloads')) && back.current) focus(back.current); }, [place, focus]);
  const covered = !!game || searching || !!listing || place !== 'Discover' || !!settings;
  useEffect(() => { if (covered) kept.current = here.current; }, [covered]);
  const rows = all.length > 0;
  // L1 and R1 go through the sections, unless something is open over them.
  const turn = action => {
    if (action === 'options' && rows && !settings) { openSettings(); return true; }
    const step = action === 'l1' ? -1 : action === 'r1' ? 1 : 0, next = PLACES[PLACES.indexOf(place) + step];
    if (!step || !rows || game || searching || listing || settings) return false;
    if (next) setPlace(next);
    return true;
  };

  const load = useCallback(async () => {
    setProblem(null);
    let title = "Relay PS5 isn't answering";
    try {
      const first = await ready(refresh, setWords);
      setWords('Loading games');
      title = "Can't show games";
      const index = await ask('GET', '/api/catalog/index');
      const games = gather(index), now = day(Date.now());
      if (!shelves(games, now).length) throw new Error('Relay PS5 has no games listed yet. Give it a minute, then try again.');
      if (!connected(first).length && !asked()) setSettings('setup');
      setSources(index.sources);
      setToday(now);
      setAll(games);
      reload();
    } catch (error) {
      setProblem({title, text: String(error.message || error)});
    }
  }, [refresh, reload]);
  useEffect(() => { load(); }, [load]);
  useEffect(() => { if (rows && !brew) stock(); }, [rows, stock]);
  // It stopped while the app was open, after rest mode for one: started again, a few times at most.
  const again = useRef(0), away = relay.offline && rows;
  useEffect(() => {
    if (!away || again.current > 2) return undefined;
    const timer = setTimeout(() => { again.current++; ready(refresh).catch(() => {}); }, 8000);
    return () => clearTimeout(timer);
  }, [away, refresh]);

  // Out of settings: back to the game's page or the section it was opened from.
  const shut = useRef(() => {});
  shut.current = () => { if (!settings) { if (game) focus('main'); else if (place === 'Discover' && kept.current) focus(kept.current); } };
  useEffect(() => { shut.current(); }, [settings]);

  if (!rows && !problem) return <Intro words={words} />;
  const status = relay.offline || !relay.state ? 'Not connected' : `Relay PS5 ${relay.state.version}   Firmware ${relay.state.firmware}`;
  const aside = !!game || searching || !!listing || !!settings;   // something lies over the section
  // The last two minutes before rest mode: that lies over everything, and the way out of it is to stay on.
  const resting = !relay.offline && !!relay.state && !!relay.state.rest && relay.state.rest.state === 'soon';
  const count = relay.state ? transfers(relay.state, relay.installs, titles).length : 0;
  const bar = game || problem ? <Header status={status} /> : <Header status={status} place={place} go={setPlace} settings={openSettings} count={count} />;
  return (
    <View className="w-screen h-screen bg-canvas">
    <FocusScope onAction={turn} inert={resting}>
    <View className={resting ? 'hidden' : 'w-screen h-screen bg-canvas'}>
      <ReleaseImages when={covered}>
        <FocusScope autoFocus inert={covered} onAction={action => (action === 'triangle' && rows ? (search(), true) : action === 'square' && rows ? (queue(), true) : false)}>
          <View className={covered ? 'hidden' : 'w-screen h-screen'}>
            {problem ? <Header status={status} /> : <Header status={status} place={place} go={setPlace} count={count} search={search} settings={openSettings} onFocus={id => { here.current = id; }} />}
            {problem ? <Notice title={problem.title} text={problem.text} retry={load} /> : <Home mine={mine} all={all} today={today} open={open} list={list} at={here} />}
          </View>
        </FocusScope>
      </ReleaseImages>
      {brewing && (
        <ReleaseImages when={aside}>
          <FocusScope inert={aside}>
            <View className={aside ? 'hidden' : 'absolute inset-0'}><Homebrew apps={brew} problem={brewless} retry={stock} under={aside} open={open} list={list} search={search} queue={queue} reload={reload} close={home} mine={brewed}
              header={onFocus => <Header status={status} place={place} go={setPlace} count={count} search={brew ? search : undefined} settings={openSettings} onFocus={onFocus} />} /></View>
          </FocusScope>
        </ReleaseImages>
      )}
      {searching && (
        <ReleaseImages when={!!game || !!settings}>
          <FocusScope inert={!!game || !!settings}>
            <View className={game || settings ? 'hidden' : 'absolute inset-0'}><Search mine={brewing ? brewed : mine} games={brewing ? brew : all} apps={brewing} open={open} close={leave} header={<Header status={status} />} /></View>
          </FocusScope>
        </ReleaseImages>
      )}
      {listing && (
        <ReleaseImages when={!!game || !!settings}>
          <FocusScope inert={!!game || !!settings}>
            <View className={game || settings ? 'hidden' : 'absolute inset-0'}><Listing mine={brewing ? brewed : mine} title={listing.title} games={listing.games} open={open} close={() => setListing(null)} header={<Header status={status} />} /></View>
          </FocusScope>
        </ReleaseImages>
      )}
      {shelved && (
        <ReleaseImages when={!!game || !!settings}>
          <FocusScope inert={!!game || !!settings}>
            <View className={game || settings ? 'hidden' : 'absolute inset-0'}><Library relay={relay} games={games} find={listed} open={open} reload={reload} header={bar} close={home} watch={queue} /></View>
          </FocusScope>
        </ReleaseImages>
      )}
      {game && (
        <ReleaseImages when={queueing || !!settings}>
          <FocusScope inert={queueing || !!settings} onAction={action => action === 'square' && ((over ? shutGame : queue)(), true)}>
            <View className={queueing || settings ? 'hidden' : 'absolute inset-0'}>
              {game.app ? <HomebrewPage key={game.key} app={game} have={present.get(game.id)} relay={relay} titles={titles} header={<Header status={status} />} back={shutGame} watch={over ? shutGame : queue} reload={reload} /> : <GamePage key={game.key} game={game} sources={sources} state={relay.state} installed={mine(game)} header={<Header status={status} />} back={shutGame} refresh={refresh} connect={openSettings} />}
            </View>
          </FocusScope>
        </ReleaseImages>
      )}
      {place === 'Downloads' && (
        <ReleaseImages when={over || !!settings}>
          <FocusScope inert={over || !!settings}>
            <View className={over || settings ? 'hidden' : 'absolute inset-0'}><Queue relay={relay} titles={titles} match={match} sources={sources} open={revisit} header={bar} close={game ? () => setPlace(under.current) : home} /></View>
          </FocusScope>
        </ReleaseImages>
      )}
      {settings && <View className="absolute inset-0"><Settings relay={relay} setup={settings === 'setup'} header={<Header status={status} />} close={() => { answered(); setSettings(''); }} /></View>}
      {!queueing && !settings && <Dock relay={relay} titles={titles} />}
    </View>
    </FocusScope>
    {resting && <RestSoon left={relay.state.rest.left} refresh={refresh} />}
    </View>
  );
}

AppRegistry.registerComponent('relay', () => App);
