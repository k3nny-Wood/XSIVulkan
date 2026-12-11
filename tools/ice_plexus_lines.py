# Plexus, part 2: the lines. Cloud 'pointcloud1' (same count as the node cloud 'pointcloud'). Every point sits on node number ID and gets a strand
# that goes out to its KNN nearest nodes within MAXDIST and back (pi, n1, pi, n2, ...): nodes farther away collapse onto pi, so no line shows.
import os
CLOUD = 'pointcloud1'
T = CLOUD + '.pointcloud.Emit_from_Volume'
EMIT = T + '.Emit_from_Volume'
NODES = 'pointcloud'
N = 140
KNN = 5
MAXDIST = 3.4
LINEWIDTH = 0.03
def node(preset): return str(Application.AddICENode(preset, T))
def P(n, port): return n + '.' + port
def conn(d, dp, s, sp='result'): Application.ConnectICENodes(P(d, dp), P(s, sp))
def const(n, port, v): Application.SetValue(P(n, port), v)
def cs(v):
    n = node('ScalarNode'); Application.SetValue(n + '.value', v); return n
def getdata(ref):
    g = node('GetDataNode'); Application.SetValue(g + '.reference', ref); return g
trp = Application.Dictionary.GetObject(T)
def free_port():
    for p in trp.InputPorts:
        if not p.IsConnected: return p.FullName
    return str(Application.AddPortToICENode(trp.InputPorts(trp.InputPorts.Count - 1).FullName, 1))
SETDATA = os.path.join(Application.InstallationPath(K.siFactoryPath), 'Data', 'Compounds', 'Set Data.xsicompound')
def setdata(attr, src, sp='result'):
    n = str(Application.AddICECompoundNode(SETDATA, T))
    Application.SetValue(n + '.Reference', attr)
    Application.ConnectICENodes(n + '.Value', P(src, sp))
    Application.ConnectICENodes(free_port(), n + '.Execute')

time = node('CurrentTimeNode')
first = node('CompareNodeL'); Application.ConnectICENodes(P(first, 'first'), P(time, 'time')); const(first, 'second', 0.05)
Application.ConnectICENodes(P(EMIT, 'Enable'), P(first, 'result'))
Application.SetValue(P(EMIT, 'Rate'), float(N))

gset = getdata(NODES + '.PointPosition')
apos = node('BuildArrayFromSetNode'); Application.ConnectICENodes(P(apos, 'value'), P(gset, 'value'))
myid = getdata('self.ID')
pi = node('SelectInArrayNode'); conn(pi, 'index', myid, 'value'); conn(pi, 'array', apos, 'array')
setdata('self.PointPosition', pi, 'value')

dvec = node('SubtractNode'); conn(dvec, 'first', apos, 'array'); conn(dvec, 'second', pi, 'value')
dist = node('LengthNode'); conn(dist, 'vector', dvec)
near0 = node('CompareNodeL'); conn(near0, 'first', dist); const(near0, 'second', 0.001)
b2i = node('BooleanToIntegerNode'); conn(b2i, 'boolean', near0)
i2s = node('IntegerToScalarNode'); conn(i2s, 'integer', b2i, 'integer')
big = node('MultiplyByScalarNode'); conn(big, 'value', i2s, 'scalar'); const(big, 'factor', 1000.0)
dist2 = node('AddNode'); conn(dist2, 'value1', dist); conn(dist2, 'value2', big)
spos = node('SortArrayWithKeyNode'); const(spos, 'ascending', True); conn(spos, 'keyarray', dist2); conn(spos, 'array', apos, 'array')
sd = node('SortArrayWithKeyNode'); const(sd, 'ascending', True); conn(sd, 'keyarray', dist2); conn(sd, 'array', dist2)

arr = node('BuildArrayNode')
ports = [P(arr, 'value1')]
for i in range(2 * KNN - 1):
    ports.append(str(Application.AddPortToICENode(ports[-1], 1)))
for k in range(KNN):
    nk = node('SelectInArrayNode'); const(nk, 'index', k); conn(nk, 'array', spos)
    dk = node('SelectInArrayNode'); const(dk, 'index', k); conn(dk, 'array', sd)
    ok = node('CompareNodeL'); conn(ok, 'first', dk, 'value'); const(ok, 'second', MAXDIST)
    ne = node('IfNode'); conn(ne, 'condition', ok); Application.ConnectICENodes(P(ne, 'iftrue'), P(nk, 'value')); Application.ConnectICENodes(P(ne, 'iffalse'), P(pi, 'value'))
    Application.ConnectICENodes(ports[2 * k], P(pi, 'value'))
    Application.ConnectICENodes(ports[2 * k + 1], P(ne, 'result'))
setdata('self.StrandPosition', arr, 'array')

col = node('ColorNode')
for k, v in (('value_red', 0.35), ('value_green', 0.85), ('value_blue', 1.0), ('value_alpha', 1.0)):
    Application.SetValue(P(col, k), v)
setdata('self.Color', col)

SHAPE = os.path.join(Application.InstallationPath(K.siFactoryPath), 'Data', 'Compounds', 'Particles', 'Strands', 'Display Strand Shape.xsicompound')
ds = str(Application.AddICECompoundNode(SHAPE, T))
Application.SetValue(P(ds, 'Strand_Shape'), 6)   # 6 = cylinder cross sections: renders as thin tubes (0 point, 1 segment, 5 box)
Application.SetValue(P(ds, 'Draw_Cross_Sections'), True)
Application.ConnectICENodes(free_port(), P(ds, 'Execute1'))
setdata('self.Size', cs(LINEWIDTH))
result = 'lines built'
