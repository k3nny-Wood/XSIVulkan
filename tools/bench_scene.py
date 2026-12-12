# Speed test scene for the Vulkan viewport (run inside Softimage, e.g. through the MCP's xsi_run).
# 400 objects on a floor, three lights; frames 1-120 the camera orbits a still scene, frames 121-240 the camera stands
# and 40 objects move. Saved as vk_bench.scn so that every build is measured on the same scene.
import math, random
SCENE = r'E:\softimage\genbuild\Scenes\vk_bench.scn'
if len(Application.ActiveSceneRoot.Children) > 2: Application.NewScene('', False)
random.seed(7)
root = Application.ActiveSceneRoot
mats = []
for name, col in (('BenchRed', (0.8, 0.2, 0.2)), ('BenchGreen', (0.2, 0.7, 0.3)), ('BenchBlue', (0.2, 0.4, 0.9))):
    mats.append((name, col))
floor = Application.CreatePrim('Grid', 'MeshSurface', 'floor')
Application.SetValue('floor.grid.ulength', 60); Application.SetValue('floor.grid.vlength', 60)
kinds = ['Sphere', 'Cube', 'Cylinder', 'Torus']
movers = []
n = 0
for i in range(20):
    for j in range(20):
        kind = kinds[(i + j) % 4]
        name = 'b%d_%d' % (i, j)
        o = Application.CreatePrim(kind, 'MeshSurface', name)
        if kind == 'Sphere': Application.SetValue(name + '.polymsh.geom.subdivu', 24); Application.SetValue(name + '.polymsh.geom.subdivv', 16)
        x, z = (i - 9.5) * 2.8, (j - 9.5) * 2.8
        Application.SetValue(name + '.kine.global.posx', x); Application.SetValue(name + '.kine.global.posz', z)
        Application.SetValue(name + '.kine.global.posy', 1.0)
        Application.SetValue(name + '.kine.local.roty', random.uniform(0, 360))
        for a in 'xyz': Application.SetValue(name + '.kine.local.scl' + a, 0.25)   # Softimage's primitives are 8 units across
        if n % 10 == 0: movers.append(name)
        n += 1
# one material per kind of colour, assigned in thirds
for k, (mname, col) in enumerate(mats):
    names = ['b%d_%d' % (i, j) for i in range(20) for j in range(20) if (i * 20 + j) % 3 == k]
    first = Application.Dictionary.GetObject(names[0])
    m = first.AddMaterial('Phong', False, mname)
    sh = m.Shaders(0)
    for p, v in zip(('diffuse.red', 'diffuse.green', 'diffuse.blue'), col): sh.Parameters(p.split('.')[0]).Parameters(p.split('.')[1]).Value = v
    for nm in names[1:]: Application.Dictionary.GetObject(nm).SetMaterial(m)
# lights: the default infinite one, and two points
for name, pos in (('pl1', (12, 10, 6)), ('pl2', (-10, 8, -12))):
    Application.GetPrimLight('Point.Preset', name)
    for a, v in zip('xyz', pos): Application.SetValue(name + '.kine.global.pos' + a, v)
# the camera orbits frames 1-120 and stands after
Application.SetValue('PlayControl.In', 1); Application.SetValue('PlayControl.Out', 240)
orbit = root.AddNull('orbit')
Application.ParentObj('orbit', 'Camera_Root')
Application.SetValue('Camera.kine.global.posx', 0); Application.SetValue('Camera.kine.global.posy', 22); Application.SetValue('Camera.kine.global.posz', 55)
Application.SetValue('Camera_Interest.kine.global.posx', 0); Application.SetValue('Camera_Interest.kine.global.posy', 0); Application.SetValue('Camera_Interest.kine.global.posz', 0)
for f, a in ((1, 0), (120, 360)):
    Application.SaveKey('orbit.kine.local.roty', f, a)
fc = Application.Dictionary.GetObject('orbit.kine.local.roty').Source
for k in fc.Keys: k.Interpolation = 3   # linear
# 40 objects bob frames 121-240
for idx, name in enumerate(movers):
    for f in range(121, 241, 20):
        Application.SaveKey(name + '.kine.local.posy', f, 1.0 + 3.0 * abs(math.sin((f + idx * 7) * 0.08)))
Application.SetValue('PlayControl.Current', 1)
Application.SaveSceneAs(SCENE)
result = '%d objects, %d movers, saved %s' % (n, len(movers), SCENE)
