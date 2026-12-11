# Builds a particle disintegration effect on the point cloud 'pointcloud' (emitted from 'Target').
# run with: python tools/xsirun.py -f this_file   (code runs inside Softimage)
import os
T = 'pointcloud.pointcloud.Emit_from_Surface'
EMIT = T + '.Emit_from_Surface'
H = 8.0          # object height
T_START, T_SPAN = 0.4, 2.2     # seconds: sweep bottom -> top
LIFE = 1.6       # seconds a particle lives after it lets go
SIZE = 0.085
def node(preset):
    return str(Application.AddICENode(preset, T))
def P(n, port): return n + '.' + port
def conn(dst_node, dst_port, src_node, src_port='result'):
    Application.ConnectICENodes(P(dst_node, dst_port), P(src_node, src_port))
def const(n, port, v): Application.SetValue(P(n, port), v)
def cs(v):
    n = node('ScalarNode'); Application.SetValue(n + '.value', v); return n
def getdata(ref):
    g = node('GetDataNode'); Application.SetValue(g + '.reference', ref); return g
SETDATA = os.path.join(Application.InstallationPath(K.siFactoryPath), 'Data', 'Compounds', 'Set Data.xsicompound')
trp = Application.Dictionary.GetObject(T)
def setdata(attr, src_node, src_port='result'):
    n = str(Application.AddICECompoundNode(SETDATA, T))
    Application.SetValue(n + '.Reference', attr)
    Application.ConnectICENodes(n + '.Value', P(src_node, src_port))
    free = None
    for p in trp.InputPorts:
        if not p.IsConnected: free = p.FullName; break
    if free is None:
        free = str(Application.AddPortToICENode(trp.InputPorts(trp.InputPorts.Count - 1).FullName, 1))
    Application.ConnectICENodes(free, n + '.Execute')
    return n
for nm, ty in (('T0', 4), ('P0', 16)):
    try:
        Application.AddStaticICEAttribute('pointcloud', nm, ty, 2, 1)
    except Exception:
        pass

time = node('CurrentTimeNode')
tt = (time, 'time')
# --- emit once, on the first frame
first = node('CompareNodeL'); Application.ConnectICENodes(P(first, 'first'), P(time, 'time')); const(first, 'second', 0.05)
Application.ConnectICENodes(P(EMIT, 'Enable'), P(first, 'result'))
Application.SetValue(P(EMIT, 'Rate'), 1800000.0)

cur = getdata('self.PointPosition')
p0old = getdata('self.P0')
t0old = getdata('self.T0')
isnew = node('CompareNodeL'); Application.ConnectICENodes(P(isnew, 'first'), P(t0old, 'value')); const(isnew, 'second', 0.001)
pos = node('IfNode'); conn(pos, 'condition', isnew); Application.ConnectICENodes(P(pos, 'iftrue'), P(cur, 'value')); Application.ConnectICENodes(P(pos, 'iffalse'), P(p0old, 'value'))
setdata('self.P0', pos)
split = node('3DVectorToScalarNode'); conn(split, 'vector', pos)
ry = node('RescaleNode'); Application.ConnectICENodes(P(ry, 'value'), P(split, 'y'))
const(ry, 'sourcestart', 0.0); const(ry, 'sourceend', H); const(ry, 'targetstart', T_START); const(ry, 'targetend', T_START + T_SPAN)
pos_a = node('MultiplyByScalarNode'); conn(pos_a, 'value', pos); const(pos_a, 'factor', 0.7)
n1 = node('TurbulenceNode'); Application.ConnectICENodes(P(n1, 'position'), P(pos_a, 'result')); const(n1, 'complexity', 3)
n1s = node('MultiplyByScalarNode'); conn(n1s, 'value', n1); const(n1s, 'factor', 0.18)
t0raw = node('AddNode'); conn(t0raw, 'value1', ry); conn(t0raw, 'value2', n1s)
t0new = node('ClampNode'); conn(t0new, 'value', t0raw); const(t0new, 'limit1', 0.15); const(t0new, 'limit2', 99.0)
t0 = node('IfNode'); conn(t0, 'condition', isnew); Application.ConnectICENodes(P(t0, 'iftrue'), P(t0new, 'result')); Application.ConnectICENodes(P(t0, 'iffalse'), P(t0old, 'value'))
setdata('self.T0', t0)

# --- phase after letting go
trig = node('CompareNodeGE'); Application.ConnectICENodes(P(trig, 'first'), P(time, 'time')); conn(trig, 'second', t0)
el = node('SubtractNode'); Application.ConnectICENodes(P(el, 'first'), P(time, 'time')); conn(el, 'second', t0)
elc = node('ClampNode'); conn(elc, 'value', el); const(elc, 'limit1', 0.0); const(elc, 'limit2', LIFE)
norm = node('DivideByScalarNode'); conn(norm, 'value', elc); const(norm, 'divideby', LIFE)
b2i = node('BooleanToIntegerNode'); conn(b2i, 'boolean', trig)
onoff = node('IntegerToScalarNode'); conn(onoff, 'integer', b2i, 'integer')

def noise(seed, scale, bias):
    pm = node('MultiplyByScalarNode'); conn(pm, 'value', pos); const(pm, 'factor', 0.35)
    t = node('TurbulenceNode'); Application.ConnectICENodes(P(t, 'position'), P(pm, 'result'))
    const(t, 'seed', seed); const(t, 'timefrequency', 0.6); const(t, 'timevarying', True); const(t, 'complexity', 2)
    m = node('MultiplyByScalarNode'); conn(m, 'value', t); const(m, 'factor', scale)
    a = node('AddNode'); conn(a, 'value1', m); conn(a, 'value2', cs(bias))
    return a
fx, fy, fz = noise(1, 2.2, 1.0), noise(2, 2.2, 2.4), noise(3, 2.2, 0.2)
vec = node('ScalarTo3DVectorNode'); conn(vec, 'x', fx); conn(vec, 'y', fy); conn(vec, 'z', fz)
e2 = node('MultiplyNode'); conn(e2, 'value1', elc); conn(e2, 'value2', elc)
mag = node('MultiplyByScalarNode'); conn(mag, 'value', e2); const(mag, 'factor', 0.7)
disp = node('MultiplyByScalarNode'); conn(disp, 'value', vec, 'vector'); conn(disp, 'factor', mag)
newpos = node('AddNode'); conn(newpos, 'value1', pos); conn(newpos, 'value2', disp)
setdata('self.PointPosition', newpos)

inv = node('SubtractNode'); conn(inv, 'first', cs(1.0)); conn(inv, 'second', norm)
sz = node('MultiplyByScalarNode'); conn(sz, 'value', inv); const(sz, 'factor', SIZE)
setdata('self.Size', sz)

col = node('BlendColorNode')
for k, v in (('value1_red', 0.42), ('value1_green', 0.36), ('value1_blue', 0.30), ('value2_red', 4.0), ('value2_green', 0.9), ('value2_blue', 0.08), ('value2_alpha', 1.0)):
    Application.SetValue(P(col, k), v)
w1 = node('SubtractNode'); conn(w1, 'first', cs(1.0)); conn(w1, 'second', norm)
conn(col, 'weight1', w1); conn(col, 'weight2', norm)
setdata('self.Color', col)

shp = node('ShapeNode'); const(shp, 'value', 4)   # 4 = sphere (1 is segment: renders as dots)
setdata('self.Shape', shp)

life = node('AddNode'); conn(life, 'value1', t0); conn(life, 'value2', cs(LIFE))
die = node('DieNode'); conn(die, 'agelimit', life)
free = None
for p in trp.InputPorts:
    if not p.IsConnected: free = p.FullName; break
if free is None:
    free = str(Application.AddPortToICENode(trp.InputPorts(trp.InputPorts.Count - 1).FullName, 1))
Application.ConnectICENodes(free, P(die, 'execute'))
result = 'built'
