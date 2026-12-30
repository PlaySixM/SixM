"""The pictures and the turntable video: showcase.py <build folder> <out folder> [pictures|video|<numbers, like 03,15>]"""
import os
import subprocess
import sys

import cv2
import numpy as np

import gallery
import preview
import rider
import shots

PAINT = "243340"


def turned(a):
    return np.array([[np.cos(a), -np.sin(a), 0], [np.sin(a), np.cos(a), 0], [0, 0, 1.]])


def eased(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


class Show:
    def __init__(self, folder, out):
        self.bike, self.out = gallery.Bike(folder), out
        os.makedirs(out, exist_ok=True)

    def picture(self, view, size=(1920, 1080), samples=7, fine=2, exposure=.8, day=True, seated=False, floor=-.90, **how):
        eye, target, fov = preview.VIEWS[view] if isinstance(view, str) else view
        s = shots.Scene()
        self.bike.put(s, **{"colour": PAINT, **how})
        if seated:
            rider.add(s)
        if day:
            s.sky = shots.noon(2048)
            s.ground(s.material((.46, .37, .25), rough=.9), z=floor)
        else:
            gallery.studio_floor(s)
        return s.render(eye, target, fov, size, samples, up=(1, 0, 0) if view == "top" else (0, 0, 1), exposure=exposure, fine=fine)

    def save(self, name, image):
        cv2.imwrite(os.path.join(self.out, name + ".jpg"), image, [cv2.IMWRITE_JPEG_QUALITY, 94])
        print(name, flush=True)

    def sheet(self, name, pictures, columns, words=None):
        """Pictures side by side; words are the only text drawn into a picture, small, bottom left."""
        for p, w in zip(pictures, words or []):
            cv2.putText(p, w, (24, p.shape[0] - 24), cv2.FONT_HERSHEY_SIMPLEX, .8, (225, 225, 225), 1, cv2.LINE_AA)
        rows = [np.hstack(pictures[i:i + columns]) for i in range(0, len(pictures), columns)]
        self.save(name, np.vstack(rows))

    def pictures(self, only=None):
        small = (960, 600)
        for name, view, fins, how in (("01 side", "side", 0., {}), ("02 front quarter", "front34", 0., {}), ("03 front", "front", 0., {}), ("04 rear", "back", 0., {}), ("05 rear quarter", "rear34", 0., {}),
                                      ("06 top", "top", 0., {}), ("07 fins out", "front34", 1., {"floor": -2.6}), ("08 fins out rear", "rear34", 1., {"floor": -2.6}), ("09 rider", "rider", 0., {"seated": True}),
                                      ("10 nose", "nose", 0., {}), ("11 cockpit", "deck", 0., {}), ("12 engine", "flank", 0., {}), ("13 intake", "intake", 0., {}), ("14 tail and nozzle", "tail", 0., {})):
            if only is None or name[:2] in only:
                self.save(name, self.picture(view, blades=fins, **how))
        if only is None or "15" in only:
            self.sheet("15 what the game can show today", [self.picture(v, small, 12, maps=m) for v in ("front34", "rear34") for m in ("full", "game", "chart")], 3,
                       ["the model as designed", "in the game: one picture, one gloss", "in the game, simplest test: flat colours"] * 2)
        if only is None or "16" in only:
            self.sheet("16 levels of detail", [self.picture("front34", small, 12, level=i, maps="game") for i in range(4)], 2,
                       ["to 14 m", "14 to 34 m, here from close", "34 to 80 m, here from close", "beyond 80 m, here from close"])

    def video(self, seconds=6.5, rate=24, size=(1280, 720)):
        """Once round; the fins spread in the second quarter and back in the last."""
        frames = int(seconds * rate)
        name = os.path.join(self.out, "Skyhook turntable.mp4")
        run = subprocess.Popen(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "bgr24", "-s", f"{size[0]}x{size[1]}", "-r", str(rate), "-i", "-",
                                "-c:v", "libx264", "-crf", "17", "-preset", "slow", "-pix_fmt", "yuv420p", "-movflags", "+faststart", "-threads", "4", name], stdin=subprocess.PIPE)
        for f in range(frames):
            t = f / frames
            blades = eased((t - .22) / .055) - eased((t - .80) / .055)
            run.stdin.write(self.picture(((-4.3, 3.6, .75), (0, 0, -.25), 22), size, 12, 1, blades=float(blades), turn=turned(2 * np.pi * t)).tobytes())
            if f % 24 == 0:
                print("frame", f, "of", frames, flush=True)
        run.stdin.close()
        run.wait()


if __name__ == "__main__":
    show, what = Show(sys.argv[1], sys.argv[2]), sys.argv[3] if len(sys.argv) > 3 else "pictures"
    show.video() if what == "video" else show.pictures(None if what == "pictures" else what.split(","))
