# Race rules by track type: what the real series do, and what OSDS does

Research for the race gameplay team, 2026-12-13. Every rule names its source; a value with no source is marked "(estimate)". Rule books were read in their current issue; where a rule book could not be read, the line says so and the rule is taken from a secondary source and marked.

## Sources read

| Tag | Document | How it was read |
| --- | --- | --- |
| FIA | FIA 2026 Formula 1 Regulations, Section B Sporting, Issue 07, 25 June 2026 (`api.fia.com/system/files/documents/fia_2026_f1_regulations_-_section_b_sporting_-_iss_07_-_2026-06-25.pdf`) | Full text |
| INDYCAR | NTT INDYCAR SERIES Rulebook, 9.10.2026 (`epaddock.indycar.com/docs/default-source/rules-regulations-and-policies/indycar-rulebook.pdf`) | Full text |
| IMSA-B | IMSA WeatherTech driver briefing, Sebring 2026, and Michelin Pilot Challenge briefing, Mid-Ohio 2026 (`imsa.results.alkamelcloud.com/Results_NoticeBoard/26-2026/...DRIVER BRIEFING.pdf`) | Full text (slides) |
| WP-RS | Wikipedia, "Rolling start" (edited 7 Jan 2026) | Secondary |
| WP-FP | Wikipedia, "Free pass (NASCAR)" (edited 4 Sep 2026) | Secondary |
| WP-GWC | Wikipedia, "Green-white-checkered finish" (edited 28 Jun 2026) | Secondary |
| WP-PS | Wikipedia, "Pit stop" | Secondary |
| WP-FL | Wikipedia, "Racing flags" | Secondary |

Not read: the NASCAR Rule Book (not public), the IMSA Sporting Regulations (the site refuses automated reading) and the SCCA General Competition Rules (the file is over the reader's size limit). NASCAR rules below are from the secondary sources and are marked so. To do: read the SCCA GCR 6.1, 6.5 and 6.6 from a local copy.

## 1. Starts

### Standing start (formula cars on road and street courses)

- Grid: staggered, one car a row, rows 16 m apart (FIA B5.1.3), so a car every 8 m down the grid. OSDS's grid already has a car every 8 m (`GridSlotM`).
- Five red lights come on one a second; they go out after a time the starter chooses (FIA B5.7.1 b).
- False start: the car must stand still in its slot from the third red light until the lights go out. Penalty at the stewards' choice: 5 s, 10 s, drive-through or stop-and-go (FIA B5.11). OSDS gives 5 s today, which is the lightest of those.
- Aborted start: the race is one lap shorter for each one (FIA B5.9.5).

### Rolling start (ovals, sports cars, club racing)

- The field goes round behind the pace car in its start order: two abreast in NASCAR, IMSA and INDYCAR (WP-RS; IMSA-B "pair up out of T1"), three abreast at the Indianapolis 500 (WP-RS; indycar.com, "Three-wide starts at Pocono, Fontana", 2013). The pole car is on the inside of the front row (INDYCAR 7.6).
- The pace car runs its flashing lights on the parade and pace laps. When the lights go off, the race starts the next time across the line; the pace car pulls off (INDYCAR 7.6).
- Every car keeps its place until green (INDYCAR 7.6). On a road course no car may pass until it crosses the line (FIA B5.10.9 b; IMSA-B: the green is at the start line); on an oval, until the green is declared (INDYCAR 7.7.1.3).
- The leader holds at least pace speed to the restart zone, then accelerates smoothly inside it; that is the green. If the leader has not gone by the end of the zone, the green is declared there. Speeding up early, braking or playing with the pace is penalised (INDYCAR 7.7.1.3; the same idea as the IMSA "acceleration point (polesitters)").
- Start faults IMSA reviews: gaps, early acceleration, out of line, passing in the column, changing lanes (IMSA-B).
- An inside-row car may not pass the outside-row car beside it before the line (WP-RS).
- IMSA runs two or more formation laps (IMSA-B). OSDS runs one pace lap, or half a lap where the lap is over 3 km, so the wait stays under about two minutes (estimate: a game choice, not a rule).
- Pace speed: NASCAR's pace car laps at pit road speed so drivers can set their pit speed by the rev counter, and pit road speed is 35 to 55 mph by track size (WP-PS; the pace-at-pit-speed line is from a summary of Wikipedia "Safety car"). IMSA's pit speed is 60 km/h (IMSA-B). OSDS: 45 mph on a short oval (under 1 mile), 55 mph on other ovals, 50 mph on a road course (estimates inside the 35 to 55 mph range).
- The restart zone's length is not published in any source read. OSDS: it begins 150 m before the line and ends 50 m before it (estimate).

### Which start OSDS uses

| Track kind (`data/tracks/tracks.json`) | Default | Choice in the track menu |
| --- | --- | --- |
| oval (22 tracks) | Rolling, two abreast behind the pace car | none: ovals always roll |
| road (13) | Standing, five lights | Rolling, two abreast (sports car rules) |
| street (1) | Standing, five lights | Rolling |

The car class moves the default too: a stock car or prototype/GT on a road course rolls (NASCAR and IMSA do), a formula car stands (FIA; INDYCAR used standing starts only in 2013-14). Indianapolis with oval open-wheel cars forms three abreast.

## 2. Cautions and restarts (ovals first)

- Yellow: the field is frozen in the order it had when the yellow came out; no racing back to the line (WP-GWC, WP-FP).
- The pace car picks up the leader; cars form one line and close up (INDYCAR 7.1.3).
- Free pass: the first car a lap down gets its lap back, and goes to the back of the line (WP-FP). Wave-around: cars between the pace car and the leader are waved by and join the back (INDYCAR 7.7.1.1; WP-FP).
- One lap to go: the pace car's lights go off. NASCAR restarts two abreast and the leader picks the lane (WP-RS: double-file restarts since June 2009); INDYCAR restarts in one line with no gaps (INDYCAR 7.7.1.2).
- Restart: as the rolling start, with the restart zone (INDYCAR 7.7.1.3).
- Overtime (NASCAR): a late yellow adds a restart with two laps to go; once the leader takes the white flag the next flag ends the race (WP-GWC).
- Road courses: a full course yellow closes the pits, the leader runs at safety car speed, the field packs up, lapped cars are waved by, then the restart (IMSA-B). Formula One also has a virtual safety car: every car slows to a set lap-time delta and no one passes (FIA B5.12). Safety car queue: no more than ten car lengths between cars (FIA B5.13.2 b).

OSDS has no pits yet, so a caution is: frozen order, pace car, one line, free pass, restart. What brings a yellow out in a game with no marshals: a race car stopped on the racing surface for more than 5 s, or a car facing the wrong way on it (estimate; to be tuned on drives).

## 3. Flags OSDS shows

Green (start, restart), yellow (caution), white (last lap: North American use), chequered, black and white diagonal (track limits warning, already in), blue (a faster car is about to lap you), red (not used: nothing stops a race yet). Meanings from WP-FL; the white flag means last lap in North America and a slow vehicle in FIA racing, and OSDS uses the North American meaning because every OSDS track is in the US.

## 4. Lap timing

Race laps are timed on the frame clock today; hot laps moved to the physics-step clock (PR 238). A race lap at 60 frames a second is good to about 17 ms, and two cars a nose apart at 80 m/s are 60 ms apart, so the order is right but the printed gap is not good to the thousandth it shows. To do: time race crossings on the physics step as the hot lap does.

## 5. The start beacon

Every track in `tracks.json` (36) gets a lap gate, and the start box and beacon are made wherever there is a gate, so all 36 have one. A raceway that is only on the map (a local short track or kart track that is not in `tracks.json`) has no gate and so no beacon: that is the gap for "every race track needs a beacon". Fix: make a gate for any closed raceway loop from the map data, the line on its longest straight (estimate where the map has no start line).

The beacon stays lit while a lap is being timed. It is now off while the lap timer is running (`osds.Track.BeaconOnLap 1` puts it back), and it is always off in a race.

Faults seen in the data: Long Beach has no course and no width, so its box falls back to the line's bearing; the Charlotte Roval and the Indianapolis road course use the oval's loop as their course.

## 6. Build order

1. The rule, pure C++ with tests: start type by track kind and car class, the formation, the rolling start's phases and faults (`OsdsRaceStart`).
2. The pace car: an existing game car with amber roof lights (decided 2026-12-13), driven by the race driver at pace speed; it leaves at the pit entry or, with no pits, pulls to the inside and stops.
3. The rolling start in `UOsdsRaceSubsystem`, ovals first; the HUD's pace board.
4. Cautions and restarts on ovals.
5. Beacons for map-only raceways.
6. Race laps on the physics clock.

## 4.3: rules by series (read 2026-12-21)

The game's race control (`FOsdsRaceControl`, `data/racing/series.json`) follows these official texts; each rule in
series.json names its section. Copies were kept outside the repository (D:\osds-race-docs).

- FIA 2026 Formula 1 Sporting Regulations, Issue 09 (1 Oct 2026): B2.5.2 distance (whole laps past 305 km, Monaco 260),
  B5.11 false start, B5.12 VSC, B5.13 safety car (B5.13.4 c lapped cars, B5.13.6 "in this lap"), B5.14-15 red flag and
  resumption, B1.9.6-7 penalties (drive-through 20 s, stop-go 30 s when not served). FIA Appendix H 2026, 2.5.5 flags.
- INDYCAR Rulebook 9.10.2026: 7.1.3 yellow (local 7.1.3.2, full course 7.1.3.3), 7.1.4 red, 7.2 flags (7.2.5.1 command
  blue on road courses, 7.2.6 white's two meanings), 7.6 start, 7.7 restarts (7.7.1.1 wave-by, 7.7.1.2 lapped cars to the
  rear late, 7.7.2.1 order after a red), 9.2.2 penalties.
- SCCA General Competition Rules 2026 (December): 6.1.1 flags, 6.5.3 A rolling start, 6.6.2 full course yellow, 6.8 restart.
- IMSA WeatherTech driver briefing, Sebring 2026 (full course yellow, local yellows, "stop plus" penalties). The IMSA
  Sporting Regulations themselves could not be fetched (imsa.com refuses scripts).
- NASCAR: the Cup rule book is not public. Official extracts used: 2025 Cup stage lengths sheet; 2025 pit road penalty card
  (rule 8.5.3.3.2 order frozen at the caution, yellow-flag offences to the tail); nascar.com on the August 2026 stage-break
  rule, the 2026 Talladega stages and overtime (unlimited attempts, the start/finish line as the overtime line). The free
  pass, choose rule and double-file order are from Wikipedia's rules pages (secondary).
- Race lengths: `data/racing/events.json` (mostly the 2026 race pages on Wikipedia, NASCAR's own sheet for stages).
