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

## 6. The car is real physics

![One car, cut open. Inside: engine, turbo, clutch and gears, differential, steering and alignment, springs and dampers, brakes, tires and driver aids. From outside: drag, wind, slipstream, downforce, weight transfer, surface, water, air density and contact. They add up to one force and one torque on the body, 360 times a second.](images/guide/tech-physics.svg)

![Game against real road tests. 911 Carrera S: 0 to 60 in 3.1 seconds, real 3.0; 70 to 0 in 134 feet, real 136. MINI Cooper S: 6.7 seconds, real 6.6; 177 feet, real 172. 1999 Miata: 8.0 seconds, real 8.0; 173 feet, real 173. Cornering grip is within 0.01 g for all three.](images/guide/car-test-sheet.svg)

![Horsepower curves: stock car 670 hp at 8,500 rpm, 911 Carrera S 444 hp at 6,500, turbo Miata 299 hp at 6,500.](images/guide/car-dyno.svg)

All the numbers: [car reference](reference/cars.md).

[Play with the car physics](https://simcruisegame.github.io/osds/physics.html)

## Your privacy

No account, no tracking, no crash reports. The game asks public map and weather services for the area you drive in, as any map does. It also asks GitHub if there is a new version.

## Read more

| I want to know about | Page |
|---|---|
| The whole system, in pictures | [Deep dive in pictures](tech-deep-dive.md) |
| The whole system, in depth | [Technical deep dive](technical-deep-dive.md) |
| The code | [Unreal architecture](unreal-architecture.md) |
| The cars | [Cars](cars.md) |
| The data | [Where the world comes from](data-sources.md) |
| Engine sound | [Engine sound](engine-sound.md) |
| Surfaces | [Materials](materials.md) |

---

[All the details](reference/technical-overview.md) of this page.
