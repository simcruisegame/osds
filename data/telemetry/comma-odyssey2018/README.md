# Recorded drive excerpts: 2018 Honda Odyssey

Four 30 s excerpts (10 Hz) from comma.ai's
[commaSteeringControl](https://github.com/commaai/comma-steering-control) dataset, file
`HONDA_ODYSSEY_2018.zip` from
[Hugging Face](https://huggingface.co/datasets/commaai/commaSteeringControl), downloaded 2026-12-16.
Changed: cut to 30 s, five signals kept, renamed and rounded, time starting at 0.

- Recorded on public roads with openpilot engaged. Not a controlled test: tyres, load and weather are unknown.
- There is no yaw rate. Side acceleration comes from the device's localizer and is noisy.
- Steering wheel angle is positive to the left, side acceleration positive to the right.

Used by `OSDS.Vehicle.Telemetry.Odyssey`.

## Licence (MIT)

Copyright (c) 2023 comma.ai

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
associated documentation files (the "Software"), to deal in the Software without restriction,
including without limitation the rights to use, copy, modify, merge, publish, distribute,
sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or
substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT
NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT
OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
