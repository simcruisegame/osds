# How OSDS works

Nobody built this America by hand. Your PC builds it from public maps while you drive.

![Public maps go to the map helper, which saves them on your PC. The world builder uses them to build the world ahead of you. Your input goes to the car physics, 360 steps a second. Both make the picture and sound in Unreal Engine 5.8.](images/guide/how-it-works.svg)

## 1. A place is made of layers

![Six layers of the same square, from the bottom: the shape of the ground, the ground photo, roads, buildings, trees and small things, and life: traffic, signals, sun and weather.](images/guide/tech-layers.svg)

## 2. A map line becomes a road

![Four steps: the map line, the ground, the width and lanes, then the finished road.](images/guide/road-build.svg)

## 3. AI sharpens the ground

![A block of Miami Beach from the air, before and after the AI. The second photo is clearly sharper.](images/guide/tech-ai-photo.jpg)

This happens once for each place, while the loading bar runs. After that it is saved.

## 4. Clues fill in the rest

![Clues such as Florida, hot and wet, small house give palms, white trim and porch chairs. Clues such as fuel station, its name and a long canopy give a gas station with pumps and the name over them. What is on the map always wins.](images/guide/tech-knows.svg)

## 5. The road is ready before you are

![A car drives over squares of map. The squares ahead are being built, the ones around the car are ready, the ones behind are saved.](images/guide/tech-ahead.svg)

## 6. The car is real math

![One car, cut open. Inside: engine, turbo, clutch and gears, differential, steering, springs, brakes, tires and driver aids. From outside: air, wind, the car ahead, downforce, weight and hills, the road, rain and lakes, heat and height, and hits. All of it is added up 360 times a second.](images/guide/tech-physics.svg)

[Play with the car physics](https://simcruisegame.github.io/osds/physics.html)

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
