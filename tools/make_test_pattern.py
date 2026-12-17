#!/usr/bin/env python3
"""Make a labelled 3x2 cubemap test video in the app's default layout.

Each face shows its name, a TOP marker and a moving dot (so you can see it is playing).
Faces are drawn as seen from inside the cube, which is the convention cubemap.cfg uses.

Usage: python3 tools/make_test_pattern.py [--face 1024] [--seconds 10] [--fps 30] [-o test_cubemap.mp4]
Needs Pillow (pip install pillow) and ffmpeg on PATH.
"""
import argparse
import subprocess

from PIL import Image, ImageDraw, ImageFont

# (column, row, label, colour) - default layout: ffmpeg c3x2, order "rludfb"
FACES = [
    (0, 0, "RIGHT +X", (200, 40, 40)),
    (1, 0, "LEFT -X", (40, 160, 40)),
    (2, 0, "UP +Y", (40, 70, 200)),
    (0, 1, "DOWN -Y", (190, 170, 30)),
    (1, 1, "FRONT -Z", (170, 40, 170)),
    (2, 1, "BACK +Z", (30, 160, 170)),
]


def font(size):
    for path in ("/System/Library/Fonts/Supplemental/Arial Bold.ttf",
                 "/System/Library/Fonts/Supplemental/Arial.ttf",
                 "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"):
        try:
            return ImageFont.truetype(path, size)
        except OSError:
            pass
    return ImageFont.load_default(size)


def base_image(s):
    img = Image.new("RGB", (3 * s, 2 * s))
    d = ImageDraw.Draw(img)
    big, small = font(s // 8), font(s // 14)
    for col, row, label, colour in FACES:
        x0, y0 = col * s, row * s
        d.rectangle([x0, y0, x0 + s - 1, y0 + s - 1], fill=colour)
        # 8x8 grid so seams and distortion are easy to judge
        for i in range(1, 8):
            d.line([x0 + i * s // 8, y0, x0 + i * s // 8, y0 + s], fill=(255, 255, 255), width=1)
            d.line([x0, y0 + i * s // 8, x0 + s, y0 + i * s // 8], fill=(255, 255, 255), width=1)
        d.rectangle([x0, y0, x0 + s - 1, y0 + s - 1], outline=(255, 255, 255), width=max(2, s // 128))
        d.text((x0 + s / 2, y0 + s / 2), label, font=big, fill="white", anchor="mm",
               stroke_width=max(1, s // 256), stroke_fill="black")
        d.text((x0 + s / 2, y0 + s // 10), "▲ TOP", font=small, fill="yellow", anchor="mm",
               stroke_width=max(1, s // 256), stroke_fill="black")
    return img


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--face", type=int, default=1024, help="pixels per face (atlas is 3x2 faces)")
    ap.add_argument("--seconds", type=float, default=10)
    ap.add_argument("--fps", type=int, default=30)
    ap.add_argument("-o", "--output", default="test_cubemap.mp4")
    a = ap.parse_args()

    s = a.face
    base = base_image(s)
    frames = int(a.seconds * a.fps)
    ff = subprocess.Popen(
        ["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24",
         "-s", f"{3 * s}x{2 * s}", "-r", str(a.fps), "-i", "-",
         "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "20", "-movflags", "+faststart", a.output],
        stdin=subprocess.PIPE)
    r = max(4, s // 40)
    for n in range(frames):
        img = base.copy()
        d = ImageDraw.Draw(img)
        t = n / max(frames - 1, 1)
        for col, row, _, _ in FACES:  # a dot moving left -> right along the bottom of each face
            cx, cy = col * s + s * (0.1 + 0.8 * t), row * s + s * 0.85
            d.ellipse([cx - r, cy - r, cx + r, cy + r], fill="white", outline="black")
        ff.stdin.write(img.tobytes())
    ff.stdin.close()
    if ff.wait() != 0:
        raise SystemExit("ffmpeg failed")
    print(f"wrote {a.output} ({3 * s}x{2 * s}, {frames} frames)")


if __name__ == "__main__":
    main()
