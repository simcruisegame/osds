# Race cars: research (started 2026-12-13)

Generic, unbranded race cars for track mode. Each car is a class, not a make: the game name is plain ("Stock car", "Oval open-wheel car", "Le Mans prototype"), with no series, team, sponsor or tyre marks. Every number below names its source or is marked (estimate). Nothing here is on the bench yet: the bench waits until 3.2 is released.

## Models (none downloaded yet)

Rules: CC0 or CC BY, no `noai` tag, made by the uploader, not from a game or a game mod, no real liveries. Checked through the Sketchfab API (`v3/models/<uid>`) and the uploader's other models on 2026-12-13.

| Class | Model | Uploader | Licence | Faces | Why it passes |
|---|---|---|---|---|---|
| Stock car | `1154e18cb5c8404faa0285b713d3a7a2` Custom Gen 4 Stock Car | SpeedX06 | CC BY 4.0 | 133,919 | tagged generic; uploader posts only own tracks and own cars; plain white body |
| Oval open-wheel | `d158463844f44f6595644b3ce3ea68f7` Fictional American Formula Oval | CarlosCG31 | CC BY 4.0 | 79,746 | uploader's own series of generic formula cars |
| F1-style | `de780743451748d6b5567b1e190c7908` Formula F222 Ultimate | CarlosCG31 | CC BY 4.0 | 59,884 | as above |
| F1-style | `885d67926c1f4397bebd4efd6b5a3f73` Generic 2022 F1 car | mpdevteam | CC BY 4.0 | 172,260 | described as generic, own steering wheel design |
| Prototype | `8f711f4dc62648fb8b9d5b3c6c1ec931` Le Mans Prototype | mudkipz321 | CC BY 4.0 | 41,880 | made in Inventor, "my own imagination", allows commercial use in the text; preview shows lettering to remove |
| GT1-style | `9231bfaf8f084c079873ffdd01307e88` 2000's GT1 Race Car | Exotic_Artist | CC BY 4.0 | 34,886 | made in Blender, own design after three real GT1 cars |

Refused: `571aa077` (NR2003 mod meshes), `6f639e8f` (noai tag), `449ad2cd` (re-upload of a NonCommercial original), `9e0bb104` (re-upload with a real livery), uploads by supranakamura (game and AI-made sources), Swiss_Fox (fan art of game cars), Tyler_Dave / JUSTGAME / sohyalebret (Gran Turismo sources). Left out as risky: `cd4cdf51` Dallara DW12 (a real maker's chassis design), toddeppe's GT3 cars (real cars, built on other uploaders' models, maker and tyre logos).

Before a fetch: ask each uploader to confirm they made the model, and keep the answer and a capture of the licence box in `licenses/model-proof/`.

## Stock car (the body is a 2000s "Gen 4" shape)

| Item | Value | Source |
|---|---|---|
| Wheelbase | 110 in (2.794 m) | Wikipedia, Generation 4 (NASCAR), infobox |
| Engine | 358 cu in (5.86 L) 90° pushrod V8, carburettor | same |
| Race weight | 3,400 lb with driver | Wikipedia, comparison in the second-tier series article |
| Power | over 700 hp (Gen 4 era); 850 hp, more than 500 lb-ft, 8,000 rpm for a 2019 unrestricted Cup engine | Wikipedia; Road & Track, "NASCAR Versus the World", Oct 2019 (reprinted by Gaunt Brothers Racing) |
| Gearbox | 4-speed manual, H pattern | Road & Track 2019 |
| Rear axle | solid axle on truck arms, locking differential that unlocks only after a big throttle lift | Road & Track 2019 |
| Brakes | iron discs, rotor up to 12.72 in | Wikipedia, NASCAR Cup Series (current rule; check it held in the 2000s) |
| Wheels | 15 in steel, five lugs | Wikipedia, Next Gen (NASCAR), on what the 18 in wheel replaced |
| Handling notes | not enough brake, tyre or rear grip for the power; overheats its rear tyres in one corner; heavily boosted light steering; dislikes trail braking | Road & Track 2019 |

Still to find, with a source each: gear ratios and the rear gear range, tyre size and width, track widths, weight split (left and front), drag and downforce at speed, spring and bar ranges. No magazine has published 0-60, braking or skidpad for a Cup car that I could find (Road & Track 2019 prints "varies with gearing"), so the bench targets will be derived from lap and trap speeds and marked as derived.

For comparison, the current car (Next Gen): 193.4 x 78.6 x 50.4 in, 110 in wheelbase, 3,200 lb without driver and fuel (3,400 lb with), 670 hp (510 hp on superspeedways), 5-speed sequential transaxle, independent rear suspension, 18 x 12 in aluminium wheels, rear diffuser (Wikipedia Next Gen; racer.com series guide; speedsport.com).

## Oval open-wheel car (Indy-style)

Reference: the current Indy-type spec car (Wikipedia, Dallara DW12 infobox; indycar.com "Anatomy of an INDYCAR").

- Wheelbase 117.5-121.5 in adjustable; width 75.5-76.5 in; length 201.7 in (road) or 197.3 in (speedway); height 40 in.
- Weight 1,650 lb (speedways), 1,680 lb (short ovals), 1,690 lb (road and street), without driver and fuel.
- 2.2 L twin-turbo V6: 550 hp on speedways, 575 hp on 1.5-mile ovals, 650 hp on short ovals and road courses, plus 50 hp push-to-pass.
- 6-speed sequential paddle shift; carbon brakes; slick tyres.

Still to find: gear ratios, tyre sizes, downforce and drag by aero kit, weight split.

## Le Mans prototype (LMP2-style)

Reference: Oreca 07 (Wikipedia infobox, from the maker's media kit) and Gibson GK428 (Wikipedia, from gibsontech.co.uk).

- 4,745 x 1,895 x 1,045 mm, wheelbase 3,005 mm, track 1,570 / 1,550 mm, 930 kg.
- 4.2 L V8: 603 hp (2017-2020), 536 hp (2021 on), 410 lb-ft, 9,000 rpm redline.
- 6-speed sequential; wheels 12.5 x 18 front, 13 x 18 rear (ultimatecarpage.com).

Still to find: gear ratios, downforce and drag, weight split, tyre sizes.

## GT1-style car (late 1990s)

Reference for the class: Mercedes-Benz CLK GTR race car (Wikipedia infobox): 4,855 x 1,950 x 1,100 mm, wheelbase 2,670 mm, track 1,610 / 1,650 mm, 1,000 kg, 6.0 L V12 about 600 hp, 6-speed sequential, carbon brakes. The model is one person's blend of three GT1 cars, so the data will be a class average and say so.

## F1-style cars

Not researched yet. The two models are 2022-rule shapes.

## Rolling start

- The initial start and all restarts begin inside a marked restart zone; the leader is the control car, holds pace car speed and chooses when to go inside the zone; if the leader has not gone by the end of the zone, the starter starts the race (NASCAR, "Restart rules re-emphasized in drivers meeting", 20 Sept 2015).
- Double file (NASCAR, 2009 double-file restart rule).
- Indy-type racing also uses a pace car for parade and pace laps with its lights on (indycar.com, "Starts and Restarts").
- Plan for the game: a start type on the race. Rows of two behind a pace car, one pace lap at pit road speed (estimate: 45-55 mph by track size), the pace car turns its lights off and leaves before the last corner, the leader goes inside the zone, no passing before the line (the jump-start penalty already exists). Ovals default to rolling; road courses keep the standing start with rolling as an option. The pace car is one of the game's road cars with amber roof lights.
