# Plexus, part 1: the node particles. Cloud 'pointcloud' emitted from 'Vol' (a cube); each particle floats around its start point.
import os
T = 'pointcloud.pointcloud.Emit_from_Volume'
EMIT = T + '.Emit_from_Volume'
N = 140
AMP = 2.6
SIZE = 0.16
def node(preset): return str(Application.AddICENode(preset, T))
def P(n, port): return n + '.' + port
def conn(d, dp, s, sp='result'): Application.ConnectICENodes(P(d, dp), P(s, sp))
def const(n, port, v): Application.SetValue(P(n, port), v)
def cs(v):
    n = node('ScalarNode'); Application.SetValue(n + '.value', v); return n
def getdata(ref):
    g = node('GetDataNode'); Application.SetValue(g + '.reference', ref); return g
SETDATA = os.path.join(Application.InstallationPath(K.siFactoryPath), 'Data', 'Compounds', 'Set Data.xsicompound')
trp = Application.Dictionary.GetObject(T)
def setdata(attr, src, sp='result'):
    n = str(Application.AddICECompoundNode(SETDATA, T))
    Application.SetValue(n + '.Reference', attr)
    Application.ConnectICENodes(n + '.Value', P(src, sp))
    free = None
    for p in trp.InputPorts:
        if not p.IsConnected: free = p.FullName; break
    if free is None: free = str(Application.AddPortToICENode(trp.InputPorts(trp.InputPorts.Count - 1).FullName, 1))
    Application.ConnectICENodes(free, n + '.Execute')
for nm, ty in (('T0', 4), ('P0', 16)):
    try: Application.AddStaticICEAttribute('pointcloud', nm, ty, 2, 1)
    except Exception: pass
time = node('CurrentTimeNode')
first = node('CompareNodeL'); Application.ConnectICENodes(P(first, 'first'), P(time, 'time')); const(first, 'second', 0.05)
Application.ConnectICENodes(P(EMIT, 'Enable'), P(first, 'result'))
Application.SetValue(P(EMIT, 'Rate'), float(N))
# remember where each node started (T0 only flags 'already stored')
cur = getdata('self.PointPosition'); p0old = getdata('self.P0'); t0old = getdata('self.T0')
isnew = node('CompareNodeL'); Application.ConnectICENodes(P(isnew, 'first'), P(t0old, 'value')); const(isnew, 'second', 0.5)
p0 = node('IfNode'); conn(p0, 'condition', isnew); Application.ConnectICENodes(P(p0, 'iftrue'), P(cur, 'value')); Application.ConnectICENodes(P(p0, 'iffalse'), P(p0old, 'value'))
setdata('self.P0', p0)
setdata('self.T0', cs(1.0))
def wander(seed):
    pm = node('MultiplyByScalarNode'); conn(pm, 'value', p0); const(pm, 'factor', 0.18)
    t = node('TurbulenceNode'); Application.ConnectICENodes(P(t, 'position'), P(pm, 'result'))
    const(t, 'seed', seed); const(t, 'timefrequency', 0.35); const(t, 'timevarying', True); const(t, 'complexity', 2)
    m = node('MultiplyByScalarNode'); conn(m, 'value', t); const(m, 'factor', AMP)
    return m
vec = node('ScalarTo3DVectorNode'); conn(vec, 'x', wander(11)); conn(vec, 'y', wander(12)); conn(vec, 'z', wander(13))
newpos = node('AddNode'); conn(newpos, 'value1', p0); conn(newpos, 'value2', vec, 'vector')
setdata('self.PointPosition', newpos)
setdata('self.Size', cs(SIZE))
shp = node('ShapeNode'); const(shp, 'value', 4)   # 4 = sphere
setdata('self.Shape', shp)
col = node('ColorNode')
for k, v in (('value_red', 0.6), ('value_green', 0.9), ('value_blue', 1.0), ('value_alpha', 1.0)):
    Application.SetValue(P(col, k), v)
setdata('self.Color', col)
result = 'nodes built'
