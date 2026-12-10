"""Compares build/vm.rgba (volume_match.exe) with a Cycles render (PNG, straight alpha); writes build/vm_compare.png (viewport | cycles)
and prints sample values.  usage: python tools/volume_compare.py cycles.png [viewport.rgba]"""
import struct, sys
import numpy as np
from PIL import Image
cyc = np.asarray(Image.open(sys.argv[1]).convert("RGBA")).astype(np.float32) / 255
raw = open(sys.argv[2] if len(sys.argv) > 2 else "build/vm.rgba", "rb").read()
w, h = struct.unpack("ii", raw[:8])
vk = np.frombuffer(raw[8:], np.uint8).reshape(h, w, 4).astype(np.float32) / 255
def over_white(a): return a[..., :3] * a[..., 3:4]   # over black
side = np.concatenate([over_white(vk), over_white(cyc)], axis=1)
Image.fromarray((side * 255 + 0.5).astype(np.uint8)).save("build/vm_compare.png")
pts = {"centre": (180, 320), "left": (180, 250), "right": (180, 420), "light": (180, 372), "top": (100, 330), "bottom": (270, 330), "outside": (180, 100)}
for name, (y, x) in pts.items():
    a, b = vk[y, x], cyc[y, x]
    print(f"{name:8s} viewport rgb {a[0]:.2f} {a[1]:.2f} {a[2]:.2f} a {a[3]:.2f}   cycles rgb {b[0]:.2f} {b[1]:.2f} {b[2]:.2f} a {b[3]:.2f}")
m = cyc[..., 3] > 0.5
print("mean alpha viewport %.3f cycles %.3f" % (vk[..., 3].mean(), cyc[..., 3].mean()))
print("mean premult rgb viewport", (vk[..., :3] * vk[..., 3:4]).mean((0, 1)).round(3), "cycles", (cyc[..., :3] * cyc[..., 3:4]).mean((0, 1)).round(3))
