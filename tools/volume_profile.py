"""usage: python tools/volume_profile.py cycles.exr  -- linear radiance (premultiplied) along rows, viewport (from build/vm.rgba, sRGB) against Cycles"""
import struct, sys
import numpy as np
import OpenEXR
cy = OpenEXR.File(sys.argv[1]).channels()["RGBA"].pixels[..., :3]
raw = open("build/vm.rgba", "rb").read(); w, h = struct.unpack("ii", raw[:8])
vk = np.frombuffer(raw[8:], np.uint8).reshape(h, w, 4).astype(np.float32) / 255
def lin(c): return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
scale = float(sys.argv[2]) if len(sys.argv) > 2 else 1.0   # the viewport was drawn this many times darker (exposure)
vl = lin(vk[..., :3]) * vk[..., 3:4] * scale
for row in (180, 100, 260):
    print("row", row)
    for x in range(232, 436, 20):
        a, b = vl[row-2:row+3, x-2:x+3].mean((0,1)), cy[row-2:row+3, x-2:x+3].mean((0,1))
        print(f"  x{x}: vp {a.round(2)} cy {b.round(2)} ratio {(a/np.maximum(b,1e-3)).round(2)}")
print("mean linear viewport", vl.mean((0,1)).round(4), "cycles", cy.mean((0,1)).round(4))
