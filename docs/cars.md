# Cars

Ten cars to drive: four road cars and six race cars.

| 2001 Miata, with a turbo | 2015 MINI Cooper S | Porsche 911 Carrera S |
|---|---|---|
| ![Green Miata on the Tail of the Dragon](images/release-4.2.0/dragon.jpg) | ![Red MINI Cooper S beside a river](images/release-4.1.0/03.jpg) | ![Red 911 in Manhattan](images/release-4.2.0/manhattan.jpg) |

![Race cars on a banked oval](images/release-4.2.0/daytona-stands.jpg)

**Carbon Coupe (new in 4.4):** a small two-seater with a carbon tub and a turbo engine behind the seats. We made the whole car ourselves, so it has no maker and no badge.

**Race cars:** Stock Car, **Stock Car 2026 (new in 4.2)**, Open-Wheel Car, Endurance Prototype, GT1 and Formula Car. They are generic: no real maker, team or series. Stock Car 2026 follows the current US stock car rules.

## How they compare

![Bar chart of 0-60 mph, stopping from 70 mph and cornering grip for all ten cars. The MINI, the Porsche and the Carbon Coupe use real road tests (the Coupe's is of one real car of its kind); all other numbers are estimates.](images/guide/cars-compare.svg)

These are the numbers we aim for. Three are not there yet:

- The Miata takes about 6.0 s to 60 mph in our test, not 5.
- The Carbon Coupe is new and has not been measured in our tests yet.
- Real formula cars need about 2.6 s. Ours takes 3.27 s.

## Add your own car

![Four steps: get a 3D car as a GLB file, open the menu, pick the file, and choose which car it drives like.](images/guide/add-your-car.svg)

1. Make a car, for example with [Meshy](https://www.meshy.ai), and download it as **GLB**. No stand or floor under it.
2. Stop. Open the menu: **Your car > Add your car**.
3. Pick your file, then the car it should drive like.

Vans, trucks and lifted cars work too. Backwards? Use **Turn it round**. On its side? Use **Stand it up**. Your file stays on your PC. Only use a model you are allowed to use.

## Add a car to the game

<a id="the-unreal-clients-benches"></a>
A car is one data file in [`data/cars/`](../data/cars/). Every number needs a source, or the word "estimate". [How to do it](reference/cars.md#adding-a-car).

---

[All the details](reference/cars.md): sources, tests, tyres, models and every file field.
