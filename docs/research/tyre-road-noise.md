# Tyre and road noise: real-world reference and the 4.3 sound

The Owner played 4.2 and said the tyre noise "sounds cheap and like a tin can". Claude cannot hear, so this page compares numbers: published measurements of real cars against the synth (`FOsdsRoadNoiseSynth`), rendered offline. Octave bands are unweighted and relative to the loudest band unless marked.

## Reference (published measurements)

### In the cabin (driver's ear)

| Octave (Hz) | 31.5 | 63 | 125 | 250 | 500 | 1k | 2k | 4k | 8k |
|---|---|---|---|---|---|---|---|---|---|
| dB | -4 | 0 | -8 | -15 | -23 | -27 | -31 | -36 | -42 |

Source: Bederna and Saemann (Continental), "Contributions to a better understanding of tire cavity noise", NAG/DAGA 2009, Fig. 1 (narrowband dB(A), smooth and coarse asphalt), converted to unweighted octaves (estimate; 4k and 8k extrapolated). https://www.pub.dega-akustik.de/NAG_DAGA_2009/data/articles/000341.pdf

- The peak sits at 30-100 Hz: the body's fore-aft mode (about 30 Hz) and the tyre's first vertical mode (about 90 Hz). This is structure-borne; it leads below 400-500 Hz, airborne noise above.
- The tyre's air cavity rings at about c / circumference: 180-270 Hz with tyre size; 227 Hz for a 1.5 m mean circumference. It splits by about +-the wheel's turn rate when rolling (207 and 234 Hz at 100 km/h). Same source; Volvo XC90 example in Carlsson and Idoffsson, Chalmers MSc thesis 2022.
- Coarse asphalt is 3-5 dB louder than smooth from 300 to 1500 Hz (Bederna, Fig. 1).

### Outside, next to the tyre (OBSI), 97 km/h

| Surface | 500 | 1k | 2k | 4k | dB(A) |
|---|---|---|---|---|---|
| Dense-graded asphalt | -2 | 0 | -11 | -19 | 100.1 |
| Chip seal | -1.5 | 0 | -12 | -21 | 105.0 |
| Longitudinal tined concrete | -8 | 0 | -7 | -19 | 103.5 |
| Uniform transverse tine | -12 | 0 | -10 | -21 | 107.1 |

Source: Donavan, "Comparative Measurements of Tire/Pavement Noise in Europe and the US (NITE)", Caltrans FHWA/CA/MI-2006/09, appendix tables (1/3-octave dB(A), converted to unweighted octaves). https://dot.ca.gov/-/media/dot-media/programs/environmental-analysis/documents/env/nite-study-a11y.pdf

- The peak stays at 800-1000 Hz at 35 and 60 mph; above it the level falls 8-12 dB an octave.
- Speed: about 31-32 log v (7.6 dB from 35 to 60 mph, same report); ISO 11819-2 uses 30 for asphalt and 35 for concrete.
- Pass-by at 15 m has the same shape, about 24 dB lower (Lodico and Donavan, Caltrans "Quieter Pavement", 2018).

### Cornering squeal

- Squeal peaks lie in 500-1500 Hz; it is first heard at about 3 deg of slip, clear at 6 deg (Kitazaki et al., Yokohama, US7672772, 2010).
- A fundamental near 800 Hz with a harmonic near 1600 Hz (NOISE-CON 2019 stick-slip paper; summary only).
- Stick-slip vibrates only where friction falls with sliding speed; at full sliding it turns to broadband skid noise (Kroeger and Moldenhauer, ISMA 2010).
- Cornering adds up to about 10 dB at 5-8 kHz (Sandberg and Ejsmont 2002, quoted in Li 2018, Designs 2(4):38).
- Not found: how far the squeal stands over its floor, its bandwidth or its wobble. The values in the synth are estimates.

### Tread pattern

- The tread pattern sounds at speed / pitch: about 500 Hz at 56 km/h (Iwao and Yamazaki 1996, quoted in Li 2018), a pitch near 31 mm.
- Makers use 3-9 pitch lengths (longest/shortest 1.4-1.6) in a random order to spread the tone (Williams 1995, quoted in Li 2018; US4474223).

## The 4.2 sound against it (why it sounds like a tin can)

Offline renders (lab build of `OsdsRoadNoiseSynth.cpp`, tyres and road only, no wind):

| Octave (Hz) | 31.5 | 63 | 125 | 250 | 500 | 1k | 2k | 4k | 8k |
|---|---|---|---|---|---|---|---|---|---|
| Cabin 100 km/h, 4.2 | -12 | -4 | -1 | 0 | -5 | -6 | -10 | -20 | -39 |
| Cabin, measured | -4 | 0 | -8 | -15 | -23 | -27 | -31 | -36 | -42 |
| Outside 100 km/h, 4.2 | -21 | -13 | -9 | -6 | -1 | 0 | -2 | -4 | -6 |
| Outside, measured | | | | | -2 | 0 | -11 | -19 | |

1. Inside, the 4.2 sound sits in a box from 125 Hz to 1 kHz: 500 Hz to 1 kHz are 17-21 dB too loud against 63 Hz, and the 63 Hz roar is 4 dB under the 250 Hz band instead of leading it. Mid-heavy, bass-light sound is what a tin can or a small speaker does.
2. Outside, the tread hiss is a band-pass with Q about 0.6 on white noise: its octaves are flat to 8 kHz (2k -2, 4k -4) where tyres fall (-11, -19). That is 9-15 dB too much hiss.
3. The squeal is white noise through a Q 5 band-pass at 550-650 Hz: only 2 dB over its own third octave, so a honk of filtered noise in the same boxy band, not a tone. Scrub starts at 60 % of the grip limit and is 13 dB over rolling noise at 90 % of it.
4. The noise is stationary white noise: no tread texture, no change from one patch of road to the next.

## The 4.3 sound (`osds.Audio.TyreSound 1`, the default)

- Tread: block impacts (three pitches 24/29/34 mm in random order, each block a little early or late) mixed half and half with air-pumping noise; one-pole high-pass at 0.6 x the peak, three low-pass poles near the 1 kHz peak; level ~ v^1.6.
- Structure-borne roar: noise through two poles at 60 Hz and a high-pass at 28 Hz, with a 50 Hz body mode; mostly in the cabin; level ~ v^1.5 (estimate); rough roads add to it.
- Slow road-texture wander of about +-1 dB (estimate).
- Scrub: brighter broadband noise from 80 % of the limit; squeal from the limit: a tone with two harmonics, its pitch wandering a few per cent, its level in stick-slip bursts, the two sides a few per cent apart; it gives way to skid hiss at large slip.
- Pass-by cars: two poles at 1 kHz over their band-pass, so they fall as measured.
- `osds.Audio.TyreSound 0` plays the 4.2 sound, sample for sample.

| Octave (Hz) | 31.5 | 63 | 125 | 250 | 500 | 1k | 2k | 4k | 8k |
|---|---|---|---|---|---|---|---|---|---|
| Cabin 100 km/h, 4.3 | -3 | 0 | -7 | -12 | -22 | -27 | -31 | -40 | -61 |
| Outside 100 km/h, 4.3 | -25 | -20 | -14 | -7 | -2 | 0 | -8 | -19 | -30 |

Squeal past the limit: a line 11-17 dB over its third octave at about 600 Hz with harmonics. In dB(A) the cabin is 3-4 dB under 4.2 and outside is within 1 dB. `OSDS.Audio.TyreSpectrum` checks these shapes.

Sound taste still needs the Owner's ears: listen for a deeper, steadier roar inside, less hiss outside, and a squeal that only comes at the limit.
