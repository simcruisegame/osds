# Cars

Twelve cars to drive: five road cars, six race cars and a drift car. We made all of them ourselves, except the GT1. They have no maker, team or badge.

![Eleven of the cars, each with its name](images/release-4.5.0/cars.jpg)

| Car | What it is |
|---|---|
| **Green Bean** | A small roadster with a turbo |
| **Biggie** | A small front-wheel-drive hatchback |
| **Danke** | A rear-engine sports car |
| **Carbon Coupe** | A two-seater with a turbo engine behind the seats |
| **Forge Stallion** | An electric crossover with all-wheel drive |
| **Slide Dish** | A drift car with a lot of steering lock |
| **Otto**, **Racecar** | An older and a newer stock car |
| **Lefty**, **E2** | Open-wheel racers for ovals and for road courses |
| **All-Nighter** | An endurance prototype |
| **GT1 Race Car** | A GT car, still with an older model |

**To drift:** take a rear-wheel-drive car above about 45 mph, break the rear loose, stay on the gas and keep steering into the turn.

## How they compare

![Bar chart of 0-60 mph, stopping from 70 mph and cornering grip for all ten cars. The MINI, the Porsche and the Carbon Coupe use real road tests (the Coupe's is of one real car of its kind); all other numbers are estimates.](images/guide/cars-compare.svg)

These are the numbers we aim for. Three are not there yet:

- Green Bean (the turbo Miata in the chart) takes about 6.0 s to 60 mph in our test, not 5.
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
