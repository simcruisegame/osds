---
paths:
  - "data/cars/**"
  - "lab/cars/**"
---

# Car data

- Every number in a Car file names its source (manual, standard, paper, measured data) or is marked "(estimate)". The research for each car is in `lab/cars/<car>-research.md`.
- Do not tune grip or torque to make one Bench number pass. Find the missing physics first.
- The Drivable cars are set by `docs/adr/0007-four-drivable-cars.md`. Do not add a car to the offered list without an ADR.
- No brand logos or badges, and no licensed engine recordings.
- After a change, run `powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Tier fast -Filter OSDS.Vehicle`.
