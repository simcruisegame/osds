# MetaSounds as host for our own synths

Question (4.3): would MetaSounds improve our engine, road, wind and tire sound? Answer: **little. Not ported.**

## What we have

- Our sound is C++ DSP in `Source/OSDS/Private/Audio`: an engine voice per car (synth, recorded loops or electric motor, with turbo), a road, wind and tire synth, and the car's acoustics.
- Each plays through an Unreal `USynthComponent`. That already gives it the engine's mixer, 3D placement, distance falloff, volume and the audio render thread.
- The synths take the real car state every frame. The engine voice glides it between frames, so the pitch does not step.
- Scrub, squeal and skid already follow each tire's slip, load and sliding speed. Wind already grows with the cube of the air speed (Curle, 1955).
- The synths are plain classes with no engine in them, so headless tests measure their level, pitch and bandwidth.

## What a port would bring

- A node graph a sound designer can edit without C++. We have no such person working on it today.
- Ready filters, envelopes and wave players. We have the ones we need.
- Sample-accurate triggers. Our synths are sample-accurate inside already.

## What it would cost

- Our synths would have to become custom MetaSound nodes: the same C++ with a wrapper each, so the sound itself would not change.
- A MetaSound graph is an asset, or is built in code through the builder API. Either must be cooked and checked in a packaged game.
- The headless sound tests would cover the node's inside only, not the graph.

## What we did instead

Three gains in the sound itself, each with its own switch:

1. `osds.Audio.PassBy`: other cars are heard on their tires and in the air they push, placed in the world, with Doppler. Before, only their engines sounded, and electric cars were silent.
2. `osds.Audio.WetRoad`: a wet road hisses, and tires slither on it more than they squeal.
3. `osds.Audio.BurnoutSqueal`: a wheel that spins while the car stands now squeals. Before, the sliding speed was taken from the car's speed, so a standing burnout was silent.

Look again if someone wants to design sounds by hand, or if we need many layered one-shot sounds (gravel hits, body knocks, crowds). MetaSounds fit that work well.
