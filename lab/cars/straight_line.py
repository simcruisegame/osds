"""Straight-line copy of the OSDS car model, to split a 0-60 time into its causes without Unreal.

Follows OsdsVehicleSim.cpp, OsdsTireModel.cpp, OsdsSuspensionModel.cpp and OsdsPowertrainModel.cpp at 360 steps a
second for a rear-drive car going straight on dry asphalt: the body heaves, pitches and rolls along; the left and
right wheels are the same. Not in it: tyre heat (the benches start warm, inside the working window), stability
control, turbo, fuel. Check: camaro87 at the test's own driver against OSDS.Vehicle.LiveAxle.camaro87.

    python lab/cars/straight_line.py            # camaro87, the causes one at a time
    python lab/cars/straight_line.py --splits   # camaro87 beside Road & Track's split times
"""
import json
import math
import os
import sys

G = 9.80665
TAU = 2.0 * math.pi
CARS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "data", "cars")

TORQUE_PHASE = 0.3   # the share of a change up in which the drive moves over to the next gear, before the speeds do (estimate)
SHIFT_WAITS = 1.0    # s; the change waits for the engine no longer than this after it began (estimate)
SHIFT_SLOWS = 0.25   # the next clutch carries at least this much of the engine's own drag over what it makes (estimate)


def clamp(v, lo, hi):
    return max(lo, min(hi, v))


def smooth(a, b, v):
    t = clamp((v - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def toward(v, target, most):
    return target if abs(target - v) <= most else v + math.copysign(most, target - v)


class Car:
    def __init__(self, car_id, **changes):
        with open(os.path.join(CARS, car_id + ".json"), encoding="utf-8") as f:
            self.d = json.load(f)
        self.d.update(changes)
        g = self.get
        self.m = g("mass_kg", 1043.0)
        self.fw = g("front_weight", 0.515)
        self.h = g("cg_height_m", 0.435)
        self.L = g("wheelbase_m", 2.266)
        self.pitch_i = g("inertia", [1130.0])[0]
        self.R = g("rim_in", 15) * 0.0254 / 2 + g("tire_width_m", 0.195) * g("tire_aspect_ratio", 0.5)
        self.I = g("wheel_inertia", 1.05)
        self.pn = g("reference_corner_load_n", 2557.0)
        wr = g("wheel_rate_n_m", [0.0, 0.0])
        coil, lever = g("coil_lb_in", [168.0, 130.0]), g("lever_ratio", [0.68, 0.77])
        self.k = [wr[i] if wr[i] > 0 else coil[i] * 175.126835 * lever[i] ** 2 for i in (0, 1)]

    def get(self, key, default):
        return self.d.get(key, default)

    def engine_nm(self, rpm):
        c = self.get("torque_curve", [])
        for (r0, t0), (r1, t1) in zip(c, c[1:]):
            if rpm <= r1:
                return t0 + (t1 - t0) * clamp((rpm - r0) / (r1 - r0), 0.0, 1.0)
        return self.get("torque_past_curve_nm", 120.0)

    def load(self, axle, length, rate):
        """Spring, bump stop and damper; the damper is the ratio kind on both axles (nb2001's rear dyno is near it)."""
        g = self.get
        corner = self.m * (self.fw if axle == 0 else 1.0 - self.fw) / 2
        x = g("static_length_m", 0.217) - clamp(length, g("min_travel_m", 0.074), g("max_travel_m", 0.315))
        n = corner * G + x * self.k[axle] + max(x - g("bump_gap_m", 0.054), 0.0) ** 2 * g("bump_stiffness", 8.0e5)
        crit = 2.0 * math.sqrt(self.k[axle] * max(corner - g("unsprung_corner_kg", 23.0), 0.0))
        ratio = (g("damper_ratio_rebound", [0.56] * 2) if rate > 0 else g("damper_ratio_compression", [0.33] * 2))[axle]
        knee, slope = g("damper_knee_mps", [0.12] * 2)[axle], g("damper_knee_slope", [0.48] * 2)[axle]
        v = min(abs(rate), knee) + max(abs(rate) - knee, 0.0) * slope
        return clamp(n - math.copysign(crit * ratio * v, rate), 0.0, g("max_contact_load_n", 14200.0))

    def curve(self, fz):
        """TMeasy along the wheel: stiffness, peak force, its slip, sliding force, its slip."""
        g, q = self.get, max(fz / self.pn, 0.0)

        def interp(at, w1, w2):
            return at * (2 * w1 - 0.5 * w2 - (w1 - 0.5 * w2) * at)

        def grip(mu, r2):
            w1, w2 = mu * self.pn, mu * r2 * 2 * self.pn
            c = w1 - 0.5 * w2
            top = (2 * w1 - 0.5 * w2) / (2 * c) if c > 1e-9 else 6.0
            return interp(min(q, clamp(top, 2.5, 6.0)), w1, w2)
        kx = g("tmeasy_stiffness_x", 18.3741)
        return (interp(min(q, 2.5), kx * self.pn, kx * 19.4669 / 18.3741 * 2 * self.pn),
                grip(g("tmeasy_peak_mu_x", 1.1292), 1.0896 / 1.1292), 0.13913,
                grip(g("tmeasy_slide_mu_x", 0.80149), 0.76917 / 0.80149), 0.66667)

    def force(self, s, fz):
        k, fm, sm, fs, ss = self.curve(fz)
        s = abs(s)
        if fm <= 0.0:
            return 0.0
        d = max(2 * fm / sm, k)
        if s >= ss:
            return fs
        if s < sm:
            n = s / sm
            return d * sm * n / (1 + (n + d * sm / fm - 2) * n)
        a = (fm / sm) ** 2 / (d * sm)
        star = sm + (fm - fs) / (a * (ss - sm))
        if star <= ss:
            return fm - a * (s - sm) ** 2 if s <= star else fs + a * (star - sm) / (ss - star) * (ss - s) ** 2
        n = (s - sm) / (ss - sm)
        return fm - (fm - fs) * n * n * (3 - 2 * n)

    def secant(self, s, fz):
        return self.curve(fz)[0] if abs(s) < 1e-6 else self.force(s, fz) / abs(s)


def bench_driver(floor=1.5, hold=True, least=0.15, start=1.0, aim=1.15, gain=4.0):
    """The bench's 0-60 foot (VehicleBenches.cpp, state 1). floor: the road speed (m/s) slip is measured over at
    least (the tyre's own is 1.5); hold: he keeps the gear until the full-throttle shift point."""
    st = {"p": start}

    def drive(sim, dt):
        slip = (sim.w[1] * sim.car.R - sim.v) / max(abs(sim.v), floor)
        st["p"] = clamp(st["p"] + dt * clamp(-gain * (slip / 0.13913 - aim), -12.0, 3.0), least, 1.0)
        full = sim.car.get("upshift_rpm", 6700.0)
        sim.highest = sim.gear + 1 if hold and sim.log.get("road", 0.0) < full else 0
        return st["p"], 0.0
    return drive


class Sim:
    def __init__(self, car, height=0.0):
        g = car.get
        self.car = car
        self.v = self.vz = self.pitch = self.wy = self.x = 0.0   # pitch: nose up is positive
        self.z = height                                          # the centre of mass over its place at rest
        self.w = [0.0, 0.0]
        self.eng = g("idle_rpm", 850.0) * TAU / 60
        self.gear, self.shift, self.since, self.last = 0, 0.0, 10.0, 0
        self.reverse = False
        self.highest = 0     # the selector: no gear above this one (0: D)
        self.fx = [0.0, 0.0]
        self.n = [0.0, 0.0]
        self.t = 0.0
        self.log = {}

    def step(self, throttle, brake, dt=1.0 / 360.0):
        c, g = self.car, self.car.get
        # Pedals of the automatic: the brake at a standstill is reverse gear with that much throttle.
        service = (brake > 0.01 and self.v > 0.45) or (throttle > 0.01 and self.v < -0.45)
        gas = 0.0
        if not service:
            if throttle > 0.0 and self.v > -0.45:
                self.reverse, gas = False, throttle
            elif brake > 0.0 and self.v < 0.45:
                self.reverse, gas = True, brake
        pedal = max(throttle, brake) if service else 0.0
        arm = [c.L * (1.0 - c.fw), -c.L * c.fw]
        n = []
        for a in (0, 1):
            up = self.z + arm[a] * self.pitch
            n.append(2 * c.load(a, g("static_length_m", 0.217) + up, self.vz + arm[a] * self.wy))
        self.n = n
        gears = g("gears", [])
        ratio = (g("reverse_ratio", 3.758) if self.reverse else gears[self.gear]) * g("final_drive", 4.3)
        sign = -1.0 if self.reverse else 1.0
        self.shift = max(0.0, self.shift - dt)
        self.since += dt
        kind = g("transmission", "manual")
        cut = g("fuel_cut_rpm", 7040.0)
        rpm = self.eng * 60 / TAU
        if self.shift <= 0.0 and not self.reverse:
            up_full, idle, mid = g("upshift_rpm", 6700.0), g("idle_rpm", 850.0), g("downshift_rpm", 2100.0)
            light_up, light_dn = min(up_full, max(idle * 2.5, up_full * 0.36)), min(mid, max(idle * 1.5, up_full * 0.19))
            dem = clamp((gas - 0.08) / 0.84, 0.0, 1.0) ** 1.4
            up = light_up + (up_full - light_up) * dem
            kick = max(mid, up_full * 0.62)
            down = light_dn + (mid - light_dn) * dem / 0.5 if dem < 0.5 else mid + (kick - mid) * (dem - 0.5) / 0.5
            road = abs(self.w[1]) * ratio * 60 / TAU
            guard = g("upshift_min_omega", 590.0) * 60 / TAU * up / up_full
            braking, new = service or pedal > 0.01, self.gear
            if not braking and self.gear < len(gears) - 1 and road > up and road > guard:
                new += 1
            elif self.gear > 0 and road < down and road * gears[self.gear - 1] / gears[self.gear] < up * 0.92:
                new -= 1
            if new == self.gear and self.gear < len(gears) - 1 and not braking and rpm >= cut * 0.98 and road > up_full * 0.85:
                new += 1
            if new > self.gear and kind == "manual" and abs(self.v) < 0.6 * abs(self.w[1]) * c.R:
                new = self.gear
            if self.highest:
                new = min(new, max(self.highest - 1, self.gear))
            way = new - self.gear
            limit = way > 0 and rpm >= cut * 0.98
            if way and (way != -self.last or self.since >= 2.0 or limit) and not (way > 0 and self.last > 0 and self.since < 0.7):
                self.gear, self.shift, self.last, self.since = new, g("shift_seconds", 0.21), way, 0.0
                ratio = gears[new] * g("final_drive", 4.3)
        # Engine, clutch or converter.
        def engine(at):
            """What the engine makes and what it loses at a speed (rpm) on this pedal, N m."""
            friction = g("engine_friction_nm", 10.0) + g("engine_friction_per_rpm", 0.002) * at
            kp = g("throttle_progression", 1.5) * 3000 / max(at, g("idle_rpm", 850.0))
            plate = (1 - math.exp(-kp * gas)) / (1 - math.exp(-kp))
            made = (c.engine_nm(at) + friction) * plate if at < cut else 0.0
            if at <= g("idle_rpm", 850.0):
                return made, 0.5 * friction
            return made, friction + (g("engine_pumping_nm", 0.0) + g("engine_pumping_per_rpm", 0.0) * at) * (1 - plate)

        torque, drag = engine(rpm)
        gov = clamp((g("governor_rpm", 875.0) - rpm) * 0.8, 0.0, 100.0)
        axle = self.w[1] * sign
        ie, eff = g("engine_inertia", 0.18), g("driveline_efficiency", 0.895)
        # A change up under power (TORQUE_PHASE): the gearbox's input shaft runs at `turbine` times the axle, and the
        # axle gets `passed` times its torque. Outside one both are the gear.
        under_power = self.shift > 0.0 and g("shift_under_power", False) and self.last > 0 and not self.reverse
        turbine = passed = ratio
        if under_power:
            old, done = gears[self.gear - 1] * g("final_drive", 4.3), clamp(1 - self.shift / g("shift_seconds", 0.21), 0.0, 1.0)
            passed = old + (ratio - old) * min(done / TORQUE_PHASE, 1.0)
            turbine = old + (ratio - old) * max((done - TORQUE_PHASE) / (1 - TORQUE_PHASE), 0.0)
        # osds.Vehicle.EngineBrakeLosses (4.4): when the wheels turn the engine the losses add to its braking.
        couple = min(g("clutch_stiffness", 12.0), 360.0 / (1 / ie + turbine * turbine * (eff if self.eng >= axle * turbine else 1 / eff) / (2 * c.I)))
        load = clamp((self.eng - axle * turbine) * couple, -g("clutch_back_nm", 200.0), g("clutch_capacity_nm", 210.0))
        launch = g("launch_rpm", 1000.0) + gas * g("launch_rpm_per_throttle", 2250.0)
        if (self.gear == 0 or self.reverse or kind == "automatic") and axle * turbine * 60 / TAU < launch and load > 0:
            load = min(load, max(0.0, torque - drag + (rpm - launch) * 0.16))

        def multiply():
            """What the converter multiplies the engine's torque by."""
            stall = g("converter_stall_ratio", 1.0)
            if kind != "automatic" or stall <= 1.0:
                return 1.0
            sr = clamp(axle * turbine / max(self.eng, 1.0), 0.0, 1.0)
            return 1 + (stall - 1) * max(0.0, 1 - sr / g("converter_coupling_ratio", 0.85))

        if under_power and turbine < old and self.since < SHIFT_WAITS:
            # The next clutch gives the axle no more than the old gear's push on this pedal, but always enough more than
            # the engine makes to slow it. The change waits for the engine.
            made, lost = engine(clamp(axle * old * 60 / TAU, 0.0, cut - 1.0))
            most = max((made - lost) * old / (ratio * multiply()), torque + gov - drag + SHIFT_SLOWS * drag, 0.0)
            if load > most:
                load = most
                self.shift += dt
        if self.shift > 0.0 and kind != "dct" and not under_power:
            load, torque = 0.0, torque * 0.12
        if gas < 0.01 and rpm < g("idle_rpm", 850.0) + 200 and abs(self.v) < 3.0:
            load = 0.0
        out = load * multiply() if load > 0 else load
        self.eng = clamp(self.eng + (torque + gov - drag - load) * dt / ie, g("min_omega_auto", 78.0), g("max_omega", 750.0))
        # Wheels.
        knee = g("brake_rear_knee", 1.0)
        rear = pedal if pedal <= knee else knee + g("brake_rear_slope", 1.0) * (pedal - knee)
        nm = [g("brake_front_nm", 1150.0), g("brake_rear_nm", 650.0)]
        share = g("race_brake_front_share", 0.0)  # osds.Vehicle.RaceBrakes: the same sum, shared out anew
        if share > 0.0:
            nm = [sum(nm) * share, sum(nm) * (1.0 - share)]
        brakes = [pedal * nm[0], rear * nm[1]]
        drive = [0.0, out * passed * (eff if out >= 0.0 else 1 / eff) * sign / 2]
        for a in (0, 1):
            fz, v = n[a] / 2, self.v + 0.0
            spin = toward(self.w[a] + drive[a] * dt / c.I, 0.0, brakes[a] * dt / c.I)
            tr = max(abs(v), 1.5)

            def solve(s):
                ke = max(c.secant(s, fz), 0.0) / tr
                return ke, ke * (spin * c.R - v) / (1 + ke * c.R ** 2 * dt / c.I)
            ke, fx = solve((self.w[a] * c.R - v) / tr)
            if brakes[a] <= 0:
                ke, fx = solve((0.5 * (self.w[a] + spin - fx * c.R * dt / c.I) * c.R - v) / tr)
            end = spin - fx * c.R * dt / c.I
            if brakes[a] > 0 and abs(spin) < 1e-5 and abs(ke * v * c.R) <= brakes[a]:
                fx, end = -ke * v, 0.0
            self.w[a], self.fx[a] = end, 2 * fx
        # Body.
        area = g("drag_area_m2", 0.65)
        res = 0.5 * 1.225 * area * self.v * abs(self.v)
        if abs(self.v) > 0.01:
            res += math.copysign(min(c.m * G * g("rolling_resistance", 0.012), abs(self.v) * c.m / dt), self.v)
        down = [0.5 * 1.225 * d * self.v ** 2 for d in g("downforce_area_m2", [0.0, 0.0])]
        f = sum(self.fx)
        self.v += (f - res) / c.m * dt
        self.vz += ((sum(n) - sum(down)) / c.m - G) * dt
        moment = (n[0] - down[0]) * arm[0] + (n[1] - down[1]) * arm[1] + f * (c.h + self.z)
        self.wy += moment / c.pitch_i * dt
        self.x += self.v * dt
        self.z += self.vz * dt
        self.pitch += self.wy * dt
        self.t += dt
        self.log = dict(gas=gas, rpm=self.eng * 60 / TAU, road=abs(self.w[1]) * ratio * 60 / TAU)


def run_to_60(car, driver, trace=False):
    """Times (s) to 30 and 60 mph, the quarter mile and its speed, and the time over 1 ft."""
    s = Sim(car)
    for _ in range(360):
        s.step(0.0, 0.0)
    s.x = s.t = 0.0
    out, i = {}, 0
    while s.x < 402.336 and s.t < 40:
        s.step(*driver(s, 1 / 360))
        i += 1
        for name, mph in (("30", 13.4112), ("60", 26.8224)):
            if name not in out and s.v >= mph:
                out[name] = s.t
        if "1ft" not in out and s.x >= 0.3048:
            out["1ft"] = s.t
        if trace and i % 90 == 0 and "60" not in out:
            print("t %.2f v %4.1f mph gas %.2f gear %d rpm %4.0f slip %.3f rear %5.0f N push %5.0f N" % (
                s.t, s.v * 2.23694, s.log["gas"], s.gear + 1, s.log["rpm"],
                (s.w[1] * car.R - s.v) / max(s.v, 1.5), s.n[1], s.fx[1]))
    out["quarter"], out["mph"] = s.t, s.v * 2.23694
    return out


def show(name, r):
    print("%-62s 0-30 %.2f  0-60 %.2f  1/4 mile %.2f s at %.1f mph  (1 ft %.2f s)" % (name, r["30"], r["60"], r["quarter"], r["mph"], r["1ft"]))


# Road & Track, October 1986 (thirdgen.org reprint): time (s) to a speed (mph) and to a distance (ft).
RT_SPEED = {30: 2.3, 60: 6.8, 80: 11.8, 100: 18.4}
RT_DISTANCE = {100: 3.2, 500: 8.2, 1320: 15.3}


def splits():
    """The Camaro's times less Road & Track's, read as from rest and as from one foot on, by grip and weight."""
    for kg, what in ((1583.0, "curb 3490 lb"), (1687.0, "test 3720 lb")):
        for mu in (0.9, 1.0, 1.05, 1.13, 1.2, 1.3, 1.4):
            sim, drive = Sim(Car("camaro87", mass_kg=kg, tmeasy_peak_mu_x=mu, tmeasy_slide_mu_x=mu * 0.74 / 0.9)), bench_driver()
            for _ in range(360):
                sim.step(0.0, 0.0)
            sim.x = sim.t = 0.0
            foot, late = None, {}
            while sim.t < 40.0 and len(late) < len(RT_SPEED) + len(RT_DISTANCE):
                sim.step(*drive(sim, 1 / 360))
                if foot is None and sim.x >= 0.3048:
                    foot = sim.t
                for mph, real in RT_SPEED.items():
                    if sim.v >= mph * 0.44704:
                        late.setdefault("%d mph" % mph, sim.t - real)
                for ft, real in RT_DISTANCE.items():
                    if sim.x >= ft * 0.3048:
                        late.setdefault("%d ft" % ft, sim.t - real)
            for clock, off in (("from rest", 0.0), ("from 1 ft", foot)):
                rms = math.sqrt(sum((v - off) ** 2 for v in late.values()) / len(late))
                print("%s grip %.2f %s rms %.2f s: %s" % (what, mu, clock, rms, "  ".join("%s %+.2f" % (k, v - off) for k, v in late.items())))


if __name__ == "__main__":
    if "--splits" in sys.argv:
        splits()
        sys.exit()
    base = Car("camaro87", shift_under_power=False)
    show("bench foot as it was: slip over 5 m/s, box shifts by the pedal", run_to_60(base, bench_driver(5.0, False)))
    show("  slip measured as the tyre has it (over 1.5 m/s)", run_to_60(base, bench_driver(1.5, False)))
    show("  first gear held to its full-throttle shift point", run_to_60(base, bench_driver(5.0, True)))
    show("  both (the bench driver now)", run_to_60(base, bench_driver()))
    show("  both, aim at the peak itself", run_to_60(base, bench_driver(aim=1.0)))
    show("  both, starts from 0.3 of the pedal", run_to_60(base, bench_driver(start=0.3)))
    show("  floored", run_to_60(base, lambda s, dt: (1.0, 0.0)))
    now = Car("camaro87")
    show("  and the change of gear passes the drive (the car now)", run_to_60(now, bench_driver(), True))
    show("  floored, the car now", run_to_60(now, lambda s, dt: (1.0, 0.0)))
    print("From here on: the car and driver as they are now, one thing changed at a time.")
    for name, change in (
            ("no driveline loss (1.00 for 0.85)", dict(driveline_efficiency=1.0)),
            ("driveline 0.90", dict(driveline_efficiency=0.90)),
            ("no air drag", dict(drag_area_m2=0.0)),
            ("shift takes 0.10 s for 0.35", dict(shift_seconds=0.1)),
            ("shift takes 0.20 s", dict(shift_seconds=0.2)),
            ("shift takes 0.50 s", dict(shift_seconds=0.5)),
            ("shift takes 0.70 s", dict(shift_seconds=0.7)),
            ("converter multiplies 2.4 at stall for 1.8", dict(converter_stall_ratio=2.4)),
            ("stall speed 2200 rpm for 1800", dict(launch_rpm=1600.0)),
            ("no weight transfer (CG on the road)", dict(cg_height_m=0.0)),
            ("grip along the tyre 1.00 for 0.90", dict(tmeasy_peak_mu_x=1.0, tmeasy_slide_mu_x=0.74 / 0.9)),
            ("grip 1.13 (the model's own passenger tyre)", dict(tmeasy_peak_mu_x=1.1292, tmeasy_slide_mu_x=0.80149)),
            ("grip without a limit (2.00)", dict(tmeasy_peak_mu_x=2.0, tmeasy_slide_mu_x=1.6)),
            ("Road & Track's test weight, 3720 lb", dict(mass_kg=1687.0))):
        show("  " + name, run_to_60(Car("camaro87", **change), bench_driver()))
