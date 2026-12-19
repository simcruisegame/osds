# How OSDS works

OSDS is one game, one small map helper and a folder of saved maps.

![Public maps go to the map helper, which saves them on your PC. The world builder uses them to build the world ahead of you. Your input goes to the car physics, 360 steps a second. Both make the picture and sound in Unreal Engine 5.8.](images/guide/how-it-works.svg)

- **No level is made by hand.** The game builds squares of the world ahead of you as you drive.
- **The car is worked out 360 times a second:** tyres, springs, engine, gears and brakes.
- **Sun and moon** stand where they really are for the place and time.

## From map to road

![Four steps: the map line, the ground, the width and lanes, then the finished road.](images/guide/road-build.svg)

## Your privacy

No account, no tracking, no crash reports. The game asks public map and weather services for the area you drive in, as any map does. It also asks GitHub if there is a new version.

## Read more

| I want to know about | Page |
|---|---|
| The whole system, in depth | [Technical deep dive](technical-deep-dive.md) |
| The code | [Unreal architecture](unreal-architecture.md) |
| The cars | [Cars](cars.md) |
| The data | [Where the world comes from](data-sources.md) |
| Engine sound | [Engine sound](engine-sound.md) |
| Surfaces | [Materials](materials.md) |

---

[All the details](reference/technical-overview.md) of this page.
