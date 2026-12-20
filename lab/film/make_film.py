# Copyright OSDS contributors. All Rights Reserved.
"""Cuts the intro film: the shots scripts/film.ps1 recorded, on the beats of make_sound.py's track, with the titles.

python lab/film/make_film.py <shots folder> <intro.wav> <out.mp4>
Shot list: lab/film/shots.json. Times are in beats (140 a minute); "in" is the shot's first frame (60 a second).
"""
import json, os, subprocess, sys, tempfile

BEAT = 60.0 / 140.0
FPS = 60
HERE = os.path.dirname(os.path.abspath(__file__))


def run(args):
    subprocess.run(["ffmpeg", "-v", "error", "-y"] + args, check=True)


def main(shots, sound, out):
    with open(os.path.join(HERE, "shots.json"), encoding="utf-8") as f:
        plan = json.load(f)
    font = os.path.join(HERE, "..", "..", plan["font"]).replace("\\", "/").replace(":", "\\:")
    with tempfile.TemporaryDirectory() as tmp:
        parts = []
        for n, s in enumerate(plan["shots"]):
            # Whole frames from beat to beat, so the cuts never drift from the music.
            first, last = round(s["from"] * BEAT * FPS), round(s["to"] * BEAT * FPS)
            frames = last - first
            folder = os.path.join(shots, s["shot"])
            names = sorted(x for x in os.listdir(folder) if x[0].isdigit() and x.endswith((".png", ".bmp")))
            speed = s.get("speed", 1.0)
            need = int(frames * speed) + 1
            if s["in"] + need > len(names):
                sys.exit("%s has %d frames, %d needed" % (s["shot"], len(names), s["in"] + need))
            ext = os.path.splitext(names[0])[1]
            vf = ["setpts=PTS/%g" % speed, "fps=%d" % FPS, "scale=1920:1080:flags=lanczos"]
            if s.get("punch"):
                # A quick push in on the cut: 6 % larger, gone in 10 frames.
                vf.append("zoompan=z='1+0.06*max(0,1-on/10)':x='iw/2-iw/zoom/2':y='ih/2-ih/zoom/2':d=1:s=1920x1080:fps=%d" % FPS)
            if s.get("look"):
                vf.append(s["look"])
            if s.get("fade_in"):
                vf.append("fade=t=in:st=0:d=%g" % s["fade_in"])
            if s.get("fade_out"):
                vf.append("fade=t=out:st=%g:d=%g" % (frames / FPS - s["fade_out"], s["fade_out"]))
            if s.get("flash"):
                vf.append("fade=t=in:st=0:d=0.12:color=white")
            for t in s.get("text", []):
                size, at = t.get("size", 120), t.get("at", 0.0)
                txt = t["say"].replace("\\", "\\\\").replace("'", "\u2019").replace(":", "\\:")
                vf.append("drawtext=fontfile='%s':text='%s':fontsize=%d:fontcolor=white:shadowcolor=black@0.55:shadowx=0:shadowy=4:"
                          "x=%s:y=%s:alpha='min(1,max(0,(t-%g)/0.12))'" % (font, txt, size, t.get("x", "(w-text_w)/2"), t.get("y", "(h-text_h)/2"), at))
            vf.append("format=yuv420p")
            part = os.path.join(tmp, "%02d.mp4" % n)
            run(["-framerate", str(FPS), "-start_number", str(int(names[0].split(".")[0]) + s["in"]), "-i", os.path.join(folder, "%05d" + ext),
                 "-vf", ",".join(vf), "-frames:v", str(frames), "-c:v", "libx264", "-preset", "medium", "-crf", "12", part])
            parts.append(part)
        lst = os.path.join(tmp, "list.txt")
        with open(lst, "w") as f:
            f.writelines("file '%s'\n" % p.replace("\\", "/") for p in parts)
        # H.264 High with AAC: plays in the game's start (Windows Media Foundation) and in every browser.
        run(["-f", "concat", "-safe", "0", "-i", lst, "-i", sound, "-c:v", "libx264", "-preset", "slow", "-crf", str(plan.get("crf", 20)), "-profile:v", "high",
             "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "192k", "-shortest", "-movflags", "+faststart", "-map_metadata", "-1", out])
    print("FILM", out, os.path.getsize(out) // 1024, "KB")


if __name__ == "__main__":
    main(*sys.argv[1:4])
