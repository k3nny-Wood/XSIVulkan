# Plexus, part 2 (renderable lines): KNN clouds 'plexus_link0..KNN-1'. Cloud k has one particle per node i; the particle is a thin cylinder that
# spans node i and its k-th nearest node (if closer than MAXDIST, else scale 0). Mental ray renders particle shapes solid, strands barely show.
# Needs ARG_K (list of k to build) and the node cloud 'pointcloud' (ice_plexus_nodes.py). Run per cloud to stay within the script timeout.
import os
NODES = 'pointcloud'
N = 140
MAXDIST = 3.4
WIDTH = 0.035
FACT = Application.InstallationPath(K.siFactoryPath)
def comp(*p): return os.path.join(FACT, 'Data', 'Compounds', *p)
def build(k):
    name = 'plexus_link%d' % k
    cloud = Application.GeneratePointCloudWithICETerminal(comp('Particles', 'Emitters', 'Emit from Volume.xsicompound'), 'Vol', 0)
    cloud = Application.Dictionary.GetObject(str(cloud))
    if cloud.Type != 'pointcloud': cloud = cloud.Parent3DObject
    cloud.Name = name
    T = name + '.pointcloud.Emit_from_Volume'
    EMIT = T + '.Emit_from_Volume'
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
    SETDATA = comp('Set Data.xsicompound')
    def setdata(attr, src, sp='result'):
        n = str(Application.AddICECompoundNode(SETDATA, T))
        Application.SetValue(n + '.Reference', attr)
        Application.ConnectICENodes(n + '.Value', P(src, sp))
        Application.ConnectICENodes(free_port(), n + '.Execute')
    def vec3(x, y, z):
        v = node('ScalarTo3DVectorNode')
        for pt, src in (('x', x), ('y', y), ('z', z)):
            if isinstance(src, tuple): conn(v, pt, src[0], src[1])
            else: conn(v, pt, src)
        return v

    ge = getdata('Vol'); Application.ConnectICENodes(P(EMIT, 'Emitter1'), P(ge, 'value'))   # the command leaves the emitter object unconnected
    time = node('CurrentTimeNode')
    first = node('CompareNodeL'); Application.ConnectICENodes(P(first, 'first'), P(time, 'time')); const(first, 'second', 0.05)
    Application.ConnectICENodes(P(EMIT, 'Enable'), P(first, 'result'))
    Application.SetValue(P(EMIT, 'Rate'), float(N))

    gset = getdata(NODES + '.PointPosition')
    apos = node('BuildArrayFromSetNode'); Application.ConnectICENodes(P(apos, 'value'), P(gset, 'value'))
    myid = getdata('self.ID')
    pi = node('SelectInArrayNode'); conn(pi, 'index', myid, 'value'); conn(pi, 'array', apos, 'array')

    dvec = node('SubtractNode'); conn(dvec, 'first', apos, 'array'); conn(dvec, 'second', pi, 'value')
    dist = node('LengthNode'); conn(dist, 'vector', dvec)
    near0 = node('CompareNodeL'); conn(near0, 'first', dist); const(near0, 'second', 0.001)
    b2i = node('BooleanToIntegerNode'); conn(b2i, 'boolean', near0)
    i2s = node('IntegerToScalarNode'); conn(i2s, 'integer', b2i, 'integer')
    big = node('MultiplyByScalarNode'); conn(big, 'value', i2s, 'scalar'); const(big, 'factor', 1000.0)
    dist2 = node('AddNode'); conn(dist2, 'value1', dist); conn(dist2, 'value2', big)
    spos = node('SortArrayWithKeyNode'); const(spos, 'ascending', True); conn(spos, 'keyarray', dist2); conn(spos, 'array', apos, 'array')
    sd = node('SortArrayWithKeyNode'); const(sd, 'ascending', True); conn(sd, 'keyarray', dist2); conn(sd, 'array', dist2)

    nk = node('SelectInArrayNode'); const(nk, 'index', k); conn(nk, 'array', spos)
    dk = node('SelectInArrayNode'); const(dk, 'index', k); conn(dk, 'array', sd)
    ok = node('CompareNodeL'); conn(ok, 'first', dk, 'value'); const(ok, 'second', MAXDIST)
    d = node('SubtractNode'); conn(d, 'first', nk, 'value'); conn(d, 'second', pi, 'value')
    sm = node('AddNode'); conn(sm, 'value1', nk, 'value'); conn(sm, 'value2', pi, 'value')
    mid = node('MultiplyByScalarNode'); conn(mid, 'value', sm); const(mid, 'factor', 0.5)
    setdata('self.PointPosition', mid)

    w = cs(WIDTH)
    half = node('MultiplyByScalarNode'); conn(half, 'value', dk, 'value'); const(half, 'factor', 0.5)
    sc = vec3(w, half, w)   # the unit cylinder is 2 tall, so y = half the distance to the k-th nearest node

    zero = cs(0.0)
    sc0 = vec3(zero, zero, zero)
    pick = node('IfNode'); conn(pick, 'condition', ok)
    Application.ConnectICENodes(P(pick, 'iftrue'), P(sc, 'vector')); Application.ConnectICENodes(P(pick, 'iffalse'), P(sc0, 'vector'))
    setdata('self.Scale', pick)
    setdata('self.Size', cs(1.0))

    sh = node('ShapeNode'); Application.SetValue(sh + '.value', 6)   # cylinder
    setdata('self.Shape', sh, 'result')

    col = node('ColorNode')
    for kk, v in (('value_red', 0.35), ('value_green', 0.85), ('value_blue', 1.0), ('value_alpha', 1.0)):
        Application.SetValue(P(col, kk), v)
    setdata('self.Color', col)

    al = str(Application.AddICECompoundNode(comp('Particles', 'Orientation', 'Align Particle to Vector.xsicompound'), T))
    up = vec3(cs(0.0), cs(1.0), cs(0.0))
    Application.ConnectICENodes(al + '.Local_Vector', P(up, 'vector'))
    Application.ConnectICENodes(al + '.To_Vector', P(d, 'result'))
    Application.ConnectICENodes(free_port(), al + '.Execute')
    m = cloud.AddMaterial('Phong', True, 'LinkMat')
    sh = m.Shaders(0).FullName + '.'
    for prm, rgb in (('ambient', (0.35, 0.85, 1.0)), ('diffuse', (0.35, 0.85, 1.0)), ('incandescence', (0.35, 0.85, 1.0))):
        for c, v in zip(('red', 'green', 'blue'), rgb): Application.SetValue(sh + prm + '.' + c, v)
    return name
result = [build(k) for k in ARG_K]
