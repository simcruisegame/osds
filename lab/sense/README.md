# World Sense: the book, the pack and the two small nets

What it is and why: [ADR 0013](../../docs/adr/0013-world-sense.md). This page says how to change the data, how the nets are judged and what the scores were.

## The book

People edit `data/knowledge/sense/*.json`. Then:

```
python lab/sense/py/pack.py            # checks the book and writes sense.pack.txt
python lab/sense/py/pack.py --check    # exit 1 when the pack is not what the JSON makes
python lab/sense/py/test_pack.py       # breaks the book in each way that must be refused
```

| File | Holds |
|---|---|
| `classes.json` | what every object is: parent, ground, part of the lot, size; and the words the maps and asset files use for it |
| `laws.json` | the numbers of the laws (the tests are in C++) |
| `shares.json` | how often a thing is there, and how the place changes that |
| `relations.json` | which thing belongs where on a home lot |
| `scenes.json` | small groups, at most one in 64 m squares that win a lottery |
| `net/*.json` | the nets: inputs, scores and, only for a net that passed, weights |

Every row has a source: a key of the `sources` block, `measured:map-cache`, or `estimate`. A new `kind` in `carla.json` or `more.json` without a class is a warning, not an error: it works as before.

The pack is one record a line, fields split by tabs: `CLASS WORD LAW SHARE FACT MEMBER SCENE NET NETV`, first line `SENSE 1`, last line `END` and the number of lines between.

## The nets: the test, fixed before training

This part was written and committed before the first training run. A mark is not moved after a score is seen.

**Questions.** `use`: home, outbuilding or other. `roof`: flat or pitched, on homes. Each net sees 13 numbers about a building's outline and its neighbours, all from one zoom-16 map tile, as the game sees it.

**Rows.** Labels are real map tags only (OpenStreetMap through Overture). A building with no tag is not a "no", a Microsoft height is not truth, and the building inventory's frame is not a wall. At most 600 rows for each metro area and class.

- `use`: home = house, detached, semidetached, duplex, bungalow, terrace and similar; outbuilding = garage, shed, carport; other = everything else, apartments too.
- `roof`: only buildings the game would call a home (a mapped home use, or no use and 60 to 450 m2). Flat against any pitched form.

**Today's rule**, from `OsdsTileDetail.cpp` and `place-graph.json`, written again in Python.

- `use`: home when the house recipe fires (60 to 450 m2, low) or an added outline is under 350 m2; outbuilding under 45 m2; else other.
- `roof`: pitched with chance 0.85, or the place graph's chance where its rules change it.
- The rule gets fair odds: P(true class given the rule's answer), fitted on the training folds only. The net is compared with these odds, called the prior.

**Folds.** A metro group is a set of touching half-degree cells with buildings.

- Test 1: 5 folds of whole metro groups. Test 2: one Census region left out (Northeast, Midwest, South, West), each in turn.
- Size, strength and temperature are chosen on inner folds of the training part only.
- 5 seeds; the mean and the worst are reported.

**Pass marks**, for each net, on metro groups it never saw. All are needed.

1. Log loss at least 10 % lower than the prior's.
2. Balanced accuracy at least 3 points higher than today's rule.
3. Lower log loss in at least 70 % of the metro groups with 30 or more rows.
4. No region with 200 or more rows loses more than 2 points of balanced accuracy.
5. Calibration error (10 bins of equal count) at most 0.05.
6. With a region left out, the mean log loss is still lower than the prior's.
7. At least 200 rows and 5 metro groups in the test, and at least 100 rows of the rarest class.
8. On 40 real tiles the net changes the answer for at least 1 % of the buildings.

A net must also beat the simplest baseline, the most common answer in the region. A net that fails is written with `enabled` false and no weights.

## The scores (2026-12-22)

Data: Overture Maps release 2026-12-16, the parts the game had saved: 1,961 zoom-16 tiles, 117,728 buildings, 35 metro groups with labels. Labels: OpenStreetMap building tags.

**`use` passed all eight marks and ships.** 12,296 rows: 5,323 homes, 1,889 outbuildings, 5,084 other. Mean of 5 seeds.

| On places it never saw | Net | Today's rule | Most common answer in the region |
|---|---|---|---|
| Log loss, unseen metro groups | **0.557** (worst seed 0.565) | 0.747 | 1.109 |
| Balanced accuracy, unseen metro groups | **77.6 %** (worst 77.5 %) | 67.8 % | 27.4 % |
| Log loss, buildings not in town | **0.638** | 0.817 | 1.141 |
| Log loss, a whole region left out | **0.588** | 0.788 | 1.080 |
| Balanced accuracy, a whole region left out | **72.4 %** | 67.8 % | 31.5 % |

| Mark | Result | |
|---|---|---|
| 1 Log loss 10 % lower | 25 % lower | pass |
| 2 Balanced accuracy +3 points | +9.7 points | pass |
| 3 Lower loss in 70 % of metro groups | 23 of 23 | pass |
| 4 No region loses over 2 points | Northeast +1.0, South +7.0, Midwest +8.5, West +10.0 | pass |
| 5 Calibration error 0.05 | 0.043, worst seed 0.045 | pass, not by much |
| 6 Region left out | 0.588 against 0.788 | pass |
| 7 Enough rows | rarest class 1,889 | pass |
| 8 Changes at least 1 % of buildings | asked about 4,303 of 8,357 buildings on the 40 tiles, changed 492 (5.9 %) | pass |

What it changes: of the 492, 413 stop being houses and become outbuildings (median 57 m2, a larger building 17 m away), 50 houses become other, 19 other become houses, 10 the rest.

These counts are of the net alone, before the guard below.

What to know before trusting it:

- **One number does part of the job.** Today's rule with "under 85 m2 is an outbuilding" also reaches 76 % balanced accuracy, and 76.5 % with a region left out, where the net reaches 72.4 %. But it turns 715 of 5,323 tagged homes into outbuildings; the net turns 186. The net's overall accuracy is higher (79.6 % against 74.8 %; 77.0 % with a region left out) and only the net gives usable odds. `python lab/sense/py/simple.py` prints this.
- **It loses some homes.** It finds 83.6 % of tagged homes, today's rule 87.6 %: more homes are called other or outbuilding. It finds 70 % of outbuildings against 49 %, and 79 % of the rest against 67 %.
- **A check from outside.** On 16,580 untagged buildings that the building inventory calls a one or two family home, the net says home for 94.0 %, the rule for 96.9 %. The inventory is modelled, not truth. The net was not trained on it.
- **Tagged is not typical.** The rows are buildings somebody tagged, at most 600 of a kind in a metro group. The buildings the game asks about are the untagged ones. The Northeast has 23 outbuildings only. No rows for Phoenix, Los Angeles or New Orleans.
- **By balanced accuracy it loses in 9 of 23 metro groups** (one seed, shipped settings, whole groups kept out): the Miami group 61 against 79 %, Nashville 69 against 80, Austin 64 against 72, Daytona Beach 75 against 80, and by one to three points Seattle, Chicago, west Kansas, Carmel and the Hudson Valley. Mark 3 counts log loss only, where it wins all 23. In the shipped scores fold 1 is worse than the rule too (45.9 against 48.1 %).
- **Two places hold 1,120 of the 1,889 outbuilding rows**, Portland and Rawlins. With at most 150 rows of a class from one metro group (5,237 rows) the net still leads, 74.5 against 67.1 %, and loses in 7 of 23 groups.
- Not seen in the running game yet.

### Small homes, and the guard

Alone, the net turns small homes into sheds. `python lab/sense/py/guard.py` (one seed) prints this:

| Tagged homes found, by size | Homes | Today's rule | Net alone | Net with the guard |
|---|---|---|---|---|
| 45 to 75 m2 | 429 | 56.4 % | 43.8 % | 57.3 % |
| 75 to 90 m2 | 348 | 85.6 % | 74.1 % | 86.2 % |
| 90 to 150 m2 | 1,724 | 95.1 % | 93.9 % | 94.6 % |
| over 150 m2 | 2,758 | 89.9 % | 88.2 % | 88.4 % |

The guard (`UseHere` in the core): the net may call a building an outbuilding only under 45 m2, or under 75 m2 with odds of 0.7 or more and a clearly larger building within 25 m. Else today's rule answers. Homes made outbuildings fall from 180 to 63 (the rule: 45). The price: outbuildings found fall from 70 to 57 % (the rule: 49 %), balanced accuracy from 77.6 to 74.1 % (the rule: 67.8 %), and it is below the rule in 10 of 23 metro groups.

`min_sure` was set again with a lost home counted twice: 0 is still the cheapest (3,312 against 3,323 at 0.4 and 3,690 at 0.8), so it stays 0. The guard does that work.

**Bit 8 stays off.** The net was not trained again; its weights are the ones scored above.

**`roof` failed and is left out.** 414 rows, only 28 with a flat roof (100 were needed); log loss 0.298 against 0.215 for today's rule. Six of the seven marks it was measured on failed. It needs mapped roofs from more places.

### What was assumed about today's rule

- In the code the house recipe also fires under 60 m2 (`size:small`), so the rule here says home for every low building up to 450 m2 with no shop, school or office in it, and outbuilding under 45 m2 and 5 m.
- A missing height counts as low. A height, from any source, is used by the rule only; the nets never see one.
- `building=residential` says neither house nor apartments: such rows are left out.
- The roof chance follows the recipe and climate rules of `place-graph.json` with the region boxes. It is 0.67 to 0.97 on the rows; the plain 0.85 is almost never reached.
- Named places come from the saved map. Dated neighbours, open building records and the area reading of the local AI are left out.
- The net is mixed with the odds of the game's yes or no (`prior_yes`, `prior_no`). It is judged against the rule's three answers, which is harder.

## Lots, measured

`python lab/sense/py/measure_lots.py`: 8,907 homes of 60 to 600 m2, at most 400 a metro group, on tiles with 8 or more. Metres, from outline to outline.

| Region | Homes | Gap beside: middle (quarter to three quarters) | Room behind: middle (quarter to three quarters) |
|---|---|---|---|
| Northeast | 744 | 12.5 (3.0 to 30+) | 28.9 (9.7 to 60+) |
| Midwest | 2,282 | 9.8 (4.4 to 30+) | 36.6 (12.2 to 60+) |
| South | 3,577 | 12.4 (5.1 to 30+) | 41.6 (16.1 to 60+) |
| West | 2,304 | 8.2 (3.6 to 24.9) | 21.7 (8.5 to 43.1) |

- `side_max_m` 12: where there is a neighbour, half the gap is under 12.6 m for 95 in 100.
- `back_max_m` 25: where there is a building behind, the half-way line is under 22.4 m for 9 in 10.
- `row_gap_m` 1.2: gaps are either 0 (1,141 of 16,668 touch) or mostly over 1.2 m; only 319 lie between 0.4 and 1.2 m.
- An alley behind stands 17.7 m (8.3 to 24.2) from the back wall to its middle line, where there is one.

So the three start values stay, now with a source. Outlines are drawn on a grid of about half a metre, so nothing finer can be read from them.

## Making it again

```
set OSDS_SENSE_WORK=<an empty scratch folder>    # rows and map data go there, never into git
python lab/sense/py/rows.py           # labelled rows from the saved map (read only)
python lab/sense/py/train.py          # both tests, 5 seeds
python lab/sense/py/export.py         # a candidate net
set OSDS_SENSE_NET=%OSDS_SENSE_WORK%\candidate-use.json
python lab/sense/py/reach.py          # mark 8
python lab/sense/py/export.py --ship  # writes net/*.json; a net that failed gets no weights
python lab/sense/py/pack.py
python lab/sense/py/guard.py          # the net as the game asks it, by size and by metro group
python lab/sense/py/golden.py         # made-up buildings: C++ must give the same numbers
python lab/sense/py/export_tiles.py   # 40 tiles for sense_audit
```

numpy only. The `use` net is 547 numbers and its scaling, a few kilobytes in the pack: no model file, no library.
