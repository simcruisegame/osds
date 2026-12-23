"""What slows a car with the foot off, without Unreal: air, rolling, and the closed engine through the gears.

Compares the 4.3.0 laws of OsdsVehicleSim.cpp with the 4.4 ones (osds.Vehicle.EngineBrakeLosses, .RollingByLoad and
.RoadLoad), and fits a car's road_load keys to the road load its maker certified with the EPA. Runs in a second.

    python lab/cars/road_load.py
"""
import json
import math
import os

G, LBF, MPH, RHO = 9.80665, 4.4482216, 0.44704, 1.225
CARS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "data", "cars")
NINE = ("nb2001_lowered", "mini15s", "porsche992", "stockcar", "nextgenstock", "ovalcar", "prototype", "gt1", "formulacar")
# EPA test car lists: target road load A + B v + C v^2 (lbf, mph) and test weight (lb). Rows as read in the 4.3 car
# review, from epa.gov 18tstcar-2018-10-24.xlsx (Cooper S manual, 2018, standing in for 2015) and
# 20tstcar-2021-03-02.xlsx (911 Carrera S PDK). The test weights are worked back from that review's rounded g (estimate).
EPA = {"mini15s": (26.7, 0.358, 0.0179, 3125.0), "porsche992": (47.21, 0.7236, 0.01415, 3875.0),
       # 15tstcar.csv and 16tstcar.csv (carboncoupe-research.md names the row); the weight is the listed equivalent test weight.
       "carboncoupe": (37.63, 0.034, 0.01891, 2750.0)}


class Car:
    def __init__(self, name):
        with open(os.path.join(CARS, name + ".json"), encoding="utf-8") as f:
            self.d = json.load(f)
        g = self.get
        self.m = g("mass_kg", 1043.0) + (g("fuel_start_kg", 0.0) - g("fuel_in_mass_kg", 0.0) if g("fuel_start_kg", 0.0) > 0 else 0.0)
        self.r = g("rim_in", 15) * 0.0254 / 2 + g("tire_width_m", 0.195) * g("tire_aspect_ratio", 0.5)
        self.cda, self.crr = g("drag_area_m2", 0.65), g("rolling_resistance", 0.012)
        self.eff = g("driveline_efficiency", 0.895)
        # A certified road load has the wheel side of the driveline's loss in it already: half of it (estimate), so the gears take
        # only the other half (4.4, FOsdsPowertrainModel::DrivelineGain).
        self.eff_now = 1.0 - 0.5 * (1.0 - self.eff) if g("road_load_n_per_mps", 0.0) > 0.0 else self.eff

    def get(self, key, default):
        return self.d.get(key, default)

    def air(self, v):
        return 0.5 * RHO * self.cda * v * v

    def engine_drag(self, rpm):
        g = self.get
        return (g("engine_friction_nm", 10.0) + g("engine_friction_per_rpm", 0.002) * rpm
                + g("engine_pumping_nm", 0.0) + g("engine_pumping_per_rpm", 0.0) * rpm)

    def torque(self, rpm):
        c = self.get("torque_curve", [])
        for (a, ta), (b, tb) in zip(c, c[1:]):
            if rpm <= b:
                return ta + (tb - ta) * max(0.0, min(1.0, (rpm - a) / (b - a)))
        return self.get("torque_past_curve_nm", 120.0)

    def top_speed(self, crr, per_mps):
        best = 0.0
        for gear in self.get("gears", []):
            ratio, v = gear * self.get("final_drive", 4.3), 15.0
            for i in range(1100):
                v = 15.0 + 0.1 * i
                rpm = v * 1.01 / self.r * ratio * 60 / math.tau   # 1 % slip (estimate)
                if rpm > self.get("fuel_cut_rpm", 7040.0):
                    break
                push = self.torque(rpm) * ratio * self.eff_now / self.r
                if rpm > 2000 and push < self.air(v) + crr * self.m * G + per_mps * v:
                    break
                best = max(best, v)
        return best / MPH


def fit(car, a, b, c, weight_lb):
    """The rolling coefficient and the N per m/s that match the EPA force from 15 to 70 mph with our drag area."""
    xs = [k * 5 * MPH for k in range(3, 15)]
    ys = [(a + b * v / MPH + c * (v / MPH) ** 2) * LBF - car.air(v) for v in xs]
    n, sx, sy = len(xs), sum(xs), sum(ys)
    slope = (n * sum(x * y for x, y in zip(xs, ys)) - sx * sy) / (n * sum(x * x for x in xs) - sx * sx)
    return (sy - slope * sx) / n / (weight_lb * 0.45359237 * G), slope


if __name__ == "__main__":
    v = 100 / 3.6
    print("Foot off at 100 km/h, g of slowing (the wheels' own inertia left out): 4.3.0 -> 4.4")
    for name in NINE:
        car = Car(name)
        gears, line = car.get("gears", []), "%-15s neutral %.3f" % (name, (car.air(v) + car.crr * car.m * G) / car.m / G)
        for i in (len(gears) - 1, 2):
            ratio = gears[i] * car.get("final_drive", 4.3)
            rpm = v / car.r * ratio * 60 / math.tau
            e = car.engine_drag(rpm) * ratio / car.r
            base = car.air(v) + car.crr * car.m * G
            line += " | gear %d at %5.0f rpm %.3f -> %.3f" % (i + 1, rpm, (base + e * car.eff) / car.m / G, (base + e / car.eff_now) / car.m / G)
        down = 0.5 * RHO * sum(car.get("downforce_area_m2", [0.0, 0.0])) * 80.0 ** 2
        line += " | 179 mph: downforce %.2f of the weight, adds %.0f N of rolling to %.0f N of air" % (down / car.m / G, car.crr * down, car.air(80.0))
        print(line)
    for name, row in EPA.items():
        car = Car(name)
        crr, per_mps = fit(car, *row)
        print("%s fit: road_load_crr %.4f, road_load_n_per_mps %.2f" % (name, crr, per_mps))
        for kmh in (50, 100, 120):
            u = kmh / 3.6
            epa = (row[0] + row[1] * u / MPH + row[2] * (u / MPH) ** 2) * LBF
            print("  %3d km/h: EPA %.0f N at its test weight; ours there, 4.3.0 %.0f N, fitted %.0f N"
                  % (kmh, epa, car.air(u) + 0.012 * row[3] * 0.45359237 * G, car.air(u) + crr * row[3] * 0.45359237 * G + per_mps * u))
        print("  top speed %.0f -> %.0f mph" % (car.top_speed(car.crr, 0.0), car.top_speed(crr, per_mps)))
