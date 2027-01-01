# PS5 port compatibility research

Research snapshot, 2026-12-29. No console tests or archive inspections. IDs and setup requirements come from upstream. A listing alone does not establish availability, firmware support or a working install.

## Reviewed projects

| Title and developer instructions | PS5 ID | Setup after obtaining a prebuilt port | Relay decision |
| --- | --- | --- | --- |
| [Wave Race 64](https://github.com/Marice/wave-race-64-ps5) | PPSA69424 | USA Rev A only. Put the ROM beside eboot.bin. First launch imports it and compiles shaders. | Pilot. Developer reports one test system on firmware 13.60 with ShadowMountPlus. |
| [Rush 2](https://github.com/Marice/rush2-ps5) | PPSA69423 | USA ROM beside eboot.bin. PS5 imports it. Additional Rush ROMs unlock optional content. | Second fixture. Base game only. |
| [Ghostship](https://github.com/griches/PS5_Ghostship) | PPSA99310 | US or JP Super Mario 64 in big-endian .z64. Press Cross to generate sm64.o2r on PS5. | Decompilation port. Protect userdata. |
| [Sunshine](https://github.com/griches/PS5_Sunshine) | PPSA99312 | USA GMSE01 revision 0 disc image in title root. | Decompilation port. Validate disc revision and format. |
| [Perfect Eye](https://github.com/thesmokesession-bit/perfect-eye) | PPSA64007 and PPSA64008 | Perfect Dark USA Rev 1 for the first tile. GoldenEye tile needs both games. | Separate multi-title workflow. Never upload the entire wrapper as one game. |
| [Majora’s Mask](https://github.com/mshivam019/tmm64-ps5) | PPSA99621 | Desktop 2Ship 5.0.1 extracts mm.o2r for assets/. | Desktop conversion. No user compilation in documented path. |
| [GTA IV](https://github.com/elripalda/gta4-ps5) | PPSA94004 | USA Xbox 360 ISO plus matching Title Update 8 in install/. In-app installation needs about 17 GB free per developer. | Defer until multiple inputs and space checks work. |

[Wave Race releases](https://github.com/Marice/wave-race-64-ps5/releases) and [Rush 2 releases](https://github.com/Marice/rush2-ps5/releases) document the archives and companion SHA-256 files in recomp recipes. Both accept three N64 byte orders with lowercase extensions. Use the big-endian hash for identification. Neither requires a desktop compiler to install. Release files and digests still need independent verification.

## Discovery inventory

The [RecompStore Games directory](https://recompstore.com/games) returned 269 listings including unrelated homebrew, original projects and decompilation ports. These are discovery leads only. Numbers below are snapshot positions, never stable keys. Check the developer repository and release before adding a recipe.

1. Max Payne 3 RePrescribed
2. Grand Theft Auto IV
3. Mortal Kombat Komplete Edition
4. Crackdown: ReActivated
5. Ghost Recon: Future Soldier
6. Def Jam: Fight for NY REMASTERED
7. Dragon Ball Z: Budokai 3
8. GoldenEye 007
9. Perfect Dark
10. WWE All Stars
11. SmackDown vs. Raw 2008
12. NBA Street Homecourt
13. FIFA Street
14. Skate 3
15. NBA Jam: On Fire Edition
16. WWE 2K14
17. WWE '13
18. SmackDown vs. Raw 2007
19. SmackDown vs. Raw 2011
20. Ecco the Dolphin: Defender of the Future
21. Spider-Man: Edge of Time
22. The Simpsons Game
23. Unleashed Recompiled
24. Wind Waker
25. Dusklight
26. Super Mario Sunshine
27. Super Mario 64
28. DOOM
29. OpenRCT2
30. Quake III Arena
31. vkQuake
32. Diablo
33. Eternal Darkness: Sanity's Requiem
34. Rush 2 Recompiled
35. Wave Race 64: Recompiled
36. Ship of Harkinian (Ocarina of Time)
37. ReKHCoM
38. SuperTuxKart
39. Celeste Classic
40. Syobon Action
41. Raptor: Call of the Shadows
42. Middle Ages Ping Pong
43. Ninja Gaiden II (Ninja's Dawn)
44. Halo: Combat Evolved
45. Final Fantasy Tactics Advance
46. Majora's Mask (2 Ship 2 Harkinian)
47. Animal Crossing
48. Link's Awakening
49. Morrowind (OpenMW)
50. Pulse
51. Half-Life (XashPS5)
52. PokeMMO
53. Doom 3 BFG
54. Blur (Sahin)
55. Burnout 3: Takedown
56. Blur5
57. FUTBOL13
58. Policenauts
59. GETSU-SAN (GTA San Andreas)
60. Naughty Bear Recompiled
61. Naruto: Rise of a Ninja
62. reSOT - The Sands of Time
63. James Pond 2: Codename RoboCod
64. Geometry Wars 2
65. JSRF Unleashed
66. SpeedBreaker
67. The Legend of Dragoon
68. Lost Odyssey
69. Need for Speed: Underground (reUndr)
70. Metal Gear Rising: Revengeance RePlatinum
71. Burnout Revenge
72. The Sims 2
73. Splinter Cell: Blacklist
74. Army of Two: The Devil's Cartel
75. Parasite Eve PS5
76. Subway Surfers
77. Infinity Blade
78. Infinity Blade II
79. Infinity Blade III
80. reUndr 2
81. Second Coat: London (The Getaway PS2)
82. Blue Dragon
83. PROTOTYPE: ReEvolution
84. Ninja Gaiden II - IzunaRecomp
85. BattleShip Remix
86. TNA iMPACT! Reloaded
87. Stranglehold: ReLoaded
88. DK64 Rekongpiled
89. Conker's Bad Fur Day
90. Dantes Inferno
91. Playmuth
92. Soulcalibur II HD Online for PS5
93. Kart PS5
94. OpenGOAL
95. Wario Land Shake It!
96. Forgotten Warrior Remastered
97. Bounce Tales
98. The Darkness
99. ClanBomber
100. Tekken Tag Tournament 2
101. NetHack
102. Brogue CE
103. Dungeon Crawl Stone Soup
104. osu!
105. Class of '09
106. Class of '09: The Re-Up
107. Class of '09: The Flip Side
108. GETSU SOTF
109. GETSU RAIDER
110. Forza Horizon for PS5
111. Source Port (alpha)
112. I Wanna Be The Guy: Remastered Tribute Edition
113. Bedlam 2: Absolute Bedlam (PS5)
114. DevilutionX
115. A2 Racer II
116. Apotris
117. ReSkate
118. Twilight Princess (Dusklight)
119. NFS Most Wanted
120. Shining Force III
121. inFAMOUS: ReCharged
122. Grand Theft Auto: Vice City Stories Reloaded
123. Civilization Revolution: ReNaissance
124. SAINTS ROW: ReInstated
125. Dead Space 2
126. Conker's Bad Fur Day Recompiled
127. CT5 HD-2D
128. Parasite Eve 2 PS5
129. Marvel vs. Capcom 2: New Age of Heroes
130. CannonBall PS5
131. OutRunners PS5
132. Frequency
133. ICO
134. DiRT 2
135. Captain Claw
136. Moto Racer
137. Gears of War 2
138. Unreal Tournament
139. Fable II
140. Mario Kart World: Pit Stop
141. ProsperoPuzzles
142. Codename Engine (PS5 port)
143. The 3rd Birthday
144. Lantern Miner
145. Xenoblade Chronicles
146. Breath of the Wild
147. ProsperoCraft
148. Might and Magic VI: The Mandate of Heaven
149. 4 Wins
150. PSteroid5
151. SudokuZen
152. Wind Waker HD
153. Cyberworld Endless
154. New Blitz 2027
155. RingOut
156. Pokopia PS5
157. Tron Evolution
158. Interstate 76 (I26)
159. The Need for Speed SE
160. Motorhead
161. Soul Calibur PS5
162. Metal Gear Solid: The Twin Snakes
163. sm64coopdx
164. Call of Duty 3
165. Kid Icarus Uprising
166. Drakengard 3 Recompiled
167. Unreal Tournament 2004
168. Unreal Gold
169. MDK
170. Sonic Dream Team
171. Re-Volt
172. Super Mario Odyssey (Super Odyssey)
173. SmashStation Ultimate
174. BarrelRollPS64 (Star Fox)
175. Super Mario World
176. Lighthouse (Banjo-Kazooie)
177. Monster Hunter Generations Ultimate
178. TMNT IV: Turtles in Time
179. Daytona USA
180. Daytona USA 2
181. Scud Race
182. Sega Rally Championship
183. OutRun 2006: Coast 2 Coast
184. Chrono Cross
185. The Nightmare Before Christmas: Oogie's Revenge
186. Motocross Madness 2 (OpenMCM2)
187. GTA: Liberty City Stories
188. GTA: San Andreas (Xbox)
189. Zork I, II & III
190. FL 27 & PES 21
191. Suds & Sorcery
192. MCVR (Minecraft Java)
193. Engstrom (Juiced)
194. Yamagi Quake II
195. ProsperoLichess
196. World of Padman
197. Homebrew Mania
198. Among Us
199. ProsperoBlox (Roblox)
200. Geometry Dash Lite
201. Crossy Road
202. Sonic Dash
203. Sonic Boom
204. Shadow Fight 2
205. Jetpack Joyride
206. Temple Run 2
207. Fruit Ninja
208. Cut the Rope
209. Crimson Skies: High Road to Revenge
210. Unreal Tournament 3
211. Roblox
212. Pokémon Prosperous Platinum
213. Towelket
214. ProsperoWake
215. Mario & Luigi Dream Team PS5
216. Super Mario 3D Land PS5
217. Paper Mario Sticker Star Remastered
218. Mario Kart: Double Dash!!
219. Clan Bomber 3:D
220. GridClash
221. Hand in Hand
222. Not Even a Mouse
223. Perihelion
224. Super Mario Galaxy 2 (FaceShip)
225. Metroid Dread
226. MotorStorm
227. Eternal Sonata Reprise
228. Legend of Legaia
229. MUGEN Unleashed
230. Grainfall
231. DragonFight
232. Fare Frenzy
233. Coverline: Pier 9
234. Might and Magic VII: For Blood and Honor
235. Diddy Kong Racing Recompiled
236. Monster Hunter 4 Ultimate
237. Breath of the Wild (Wild2Recomp)
238. Splatoon Raiders (Squid2Recomp)
239. Minecraft Bedrock
240. GoldenNote
241. The Bigs 2
242. Red Dead Redemption 2 PS5 Port
243. GNU FreeDink
244. LittleBigPlanet
245. LOTR: The Return of the King
246. The Simpsons: Hit & Run
247. Guitar Hero: Warriors of Rock
248. Every Extend Extra Extreme
249. Fatal Frame (MikuPan)
250. Fatal Frame III (ReiPan)
251. Dr. Robotnik's Ring Racers
252. Rind Rush
253. Rockstar Games Presents Table Tennis
254. TimeSplitters 2
255. Scarface-The World is Yours PS5 Port
256. The Sims
257. MotorStorm: Apocalypse
258. Super Smash Bros. Melee
259. Tony Hawk's Project 8
260. MechanizedRecomp
261. Little Big Adventure 2
262. Asura's Wrath
263. Yoshi and the Mysterious Book
264. Pandemonium!
265. NiGHTS into Dreams
266. Pokke Hunters Forever
267. HotelSuite3
268. SSX 3
269. NFL 2K28
