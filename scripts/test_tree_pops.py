"""Tests of scripts/tree-pops.py on drawn frames, and of the crown files of osds.Trees.One. No Unreal. Needs numpy and OpenCV."""
import importlib.util
import unittest
from pathlib import Path

try:
    import numpy as np
except ImportError:
    np = None
try:
    import cv2
except ImportError:
    cv2 = None

HERE = Path(__file__).resolve().parent
ART = HERE.parent / 'data/art/trees'


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def drive(share, sky=(235, 235, 235), near=None, seconds=3.5, fps=8):
    """A picture that slides and grows as from a car: a band of forest, and one tree in front of the sky.

    share(t): how much of that tree's pixels are drawn; near(t): how bright it is."""
    rng = np.random.default_rng(5)
    leaves = cv2.GaussianBlur(rng.uniform(0, 1, (360, 900)).astype(np.float32), (0, 0), 1.6)
    leaves = (leaves - leaves.min()) / (leaves.max() - leaves.min())
    dots = rng.uniform(0, 1, (360, 640))
    y, x = np.mgrid[0:360, 0:640].astype(np.float32)
    out = []
    for i in range(int(seconds * fps)):
        t = i / fps
        grow = 1 + 0.06 * t
        u, v = 450 + (x - 320) / grow + 14 * t, 180 + (y - 180) / grow
        light = cv2.remap(leaves, u, v, cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT)
        green = np.dstack([25 + 45 * light, 45 + 90 * light, 30 + 60 * light])
        frame = np.zeros((360, 640, 3), np.float32) + np.array(sky, np.float32)
        forest = v > 150 + 8 * np.sin(u / 23)
        frame[forest] = green[forest]
        tree = ((u - 440) / 60) ** 2 + ((v - 105) / 62) ** 2 < 1
        tree &= dots < share(t)
        frame[tree] = (green * (near(t) if near else 1.0))[tree]
        out.append(np.clip(frame, 0, 255).astype(np.uint8))
    return out, fps


@unittest.skipIf(np is None or cv2 is None, 'numpy or OpenCV is not installed')
class Pops(unittest.TestCase):
    def setUp(self):
        self.tool = module('tree_pops', HERE / 'tree-pops.py')

    def count(self, *args, **kw):
        frames, fps = drive(*args, **kw)
        events, _ = self.tool.watch(frames, fps)
        return self.tool.summary(events, len(frames) / fps)

    def test_a_tree_that_stays_counts_nothing(self):
        for sky in ((235, 235, 235), (190, 120, 60)):  # overcast, blue
            got = self.count(lambda t: 1.0, sky=sky)
            self.assertEqual((got['gone'], got['came'], got['tone']), (0, 0, 0), sky)

    def test_a_tree_that_dissolves_is_one_event(self):
        for sky in ((235, 235, 235), (190, 120, 60)):
            got = self.count(lambda t: np.clip((2.5 - t) / 0.5, 0, 1), sky=sky)
            self.assertEqual((got['gone'], got['came']), (1, 0), sky)
            self.assertGreater(got['gone_worst'], 10)

    def test_a_tree_that_ghosts_in_is_one_event(self):
        got = self.count(lambda t: np.clip((t - 2.0) / 0.5, 0, 1))
        self.assertEqual((got['gone'], got['came']), (0, 1))

    def test_a_tree_that_turns_pale_shows_as_tone(self):
        got = self.count(lambda t: 1.0, near=lambda t: 1.0 if t < 2 else 1.9)
        self.assertEqual((got['gone'], got['came']), (0, 0))
        self.assertGreaterEqual(got['tone'], 1)


def area(part):
    a, b, c = (part[0][part[3]][:, k].astype(float) for k in range(3))
    return float(np.linalg.norm(np.cross(b - a, c - a), axis=1).sum())


@unittest.skipIf(np is None, 'numpy is not installed')
class OneShape(unittest.TestCase):
    def test_the_crown_is_the_far_level_and_the_trunk_is_thicker(self):
        crowns = module('tree_crowns', HERE.parent / 'lab/tree_crowns.py')
        for name in ('crown-leaf', 'crown-leaf-b', 'crown-pine', 'crown-pine-b'):
            far, one = crowns.load(ART / f'{name}-2.glb'), crowns.load(ART / f'{name}-one.glb')
            self.assertEqual(len(one), 2, name)
            if 'pine' in name:
                for a, b in zip(far[1], one[1]):
                    np.testing.assert_array_equal(a, b)
            else:  # four pictures a card, on the same surface: as large, with every old corner in place
                self.assertAlmostEqual(area(one[1]) / area(far[1]), 1.0, 4)
                self.assertTrue({tuple(p) for p in far[1][0].round(5)} <= {tuple(p) for p in one[1][0].round(5)})
                self.assertEqual(len(one[1][3]), 2 * len(far[1][3]))
            self.assertEqual(len(far[0][3]), len(one[0][3]))  # as many triangles as before
            foot = [w[0][:crowns.WOOD_RING] for w in (far[0], one[0])]
            wide = [np.ptp(f[:, 2]) for f in foot]
            self.assertAlmostEqual(wide[1] / wide[0], crowns.WOOD_THICKER, 2)

    def test_a_bare_tree_has_limbs_to_its_twigs_and_fills_the_crown(self):
        crowns = module('tree_crowns', HERE.parent / 'lab/tree_crowns.py')
        for name in ('crown-leaf', 'crown-leaf-b'):
            wood, twigs = crowns.load(ART / f'{name}-bare.glb')
            self.assertLess(len(wood[3]) + len(twigs[3]), 1300)
            self.assertAlmostEqual(float(wood[0][:, 1].min()), 0.0, 2)  # it stands on the ground
            leaves = crowns.load(ART / f'{name}-2.glb')[1][0]
            np.testing.assert_allclose(np.ptp(twigs[0], 0), np.ptp(leaves, 0), rtol=0.25)
            self.assertGreater(twigs[0][:, 1].min(), 0.1)  # none on the trunk's foot
            roots = twigs[0][::4]  # every fan's first corner stands on a limb
            tubes = np.concatenate([wood[0][wood[3]].mean(1), wood[0]])
            gap = np.sqrt(((roots[:, None] - tubes[None]) ** 2).sum(-1)).min(1)
            self.assertLess(gap.max(), 0.12)


if __name__ == '__main__':
    unittest.main()
