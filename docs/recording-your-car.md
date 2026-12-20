# Record your car

Use your phone to give OSDS your car's real engine sound. It takes about 45 minutes, a quiet place and one helper.

![One phone position is inside, in the middle of the dashboard. The other is outside, 1 metre behind the car and 50 cm to one side of the exhaust. Hold each engine speed for 6 seconds in neutral, from idle to 6500 rpm in steps of 500.](images/guide/recording.svg)

1. **Pick an app that can turn off automatic gain** (AGC). Save as WAV. This matters most.
2. **Set the level once.** Rev to 6500 rpm. The loudest peak should reach about -6 dB, never red.
3. **Record each speed** in the picture, parked in neutral. Do it inside, then outside. Let the engine rest between the high ones.
4. **Record pulling too**, on a quiet road where it is legal and safe. The driver only drives; the helper records.
5. **Name each file** by place, load and speed:

| File name | Means |
|---|---|
| `cabin_off_3000.wav` | Inside, neutral, 3000 rpm |
| `exterior_off_850.wav` | Outside, idle |
| `cabin_on_3000.wav` | Inside, pulling, 3000 rpm |

Then a script cuts the sounds into loops for the game. [Make the loops](reference/recording-your-car.md#make-the-games-loops).

---

[All the details](reference/recording-your-car.md): apps, the road part, the commands and fixes for common problems.
