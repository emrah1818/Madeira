"""Offline checks for the embedded synthetic probe. Python stdlib only."""
import base64, math, struct, pathlib, sys
root = pathlib.Path(__file__).resolve().parents[2]
src = root/'app/Madeira/NeuralEngine'
project = (root/'app/Madeira.xcodeproj/project.pbxproj').read_text()
for name in ['N2Model','N2Probe','N2View']:
    assert project.count(f'path = "NeuralEngine/{name}.swift"') == 1
    assert project.count(name+'.swift in Sources') == 2
    assert (src/(name+'.swift')).is_file()
payload = (src/'N2Model.swift').read_text().split('"""')[1]
data = base64.b64decode(''.join(payload.split()),validate=True)

def parse(b):
    pos = 0
    def var():
        nonlocal pos
        num = 0
        for offset in range(0,70,7):
            x = b[pos]
            pos += 1
            num |= (x & 127) << offset
            if x < 128:
                return num
        raise ValueError('bad varint')
    out = {}
    while pos < len(b):
        tag = var()
        key, wire = divmod(tag,8)
        if wire == 2:
            n = var()
            v = b[pos:pos+n]
            assert len(v) == n
            pos += n
        else:
            assert wire == 0
            v = var()
        out.setdefault(key,[]).append(v)
    return out

model = parse(data)
assert model[1] == [5]
desc = parse(model[2][0])
for k, name, w, h in [(1,b'low',1152,800),(10,b'high',2304,1600)]:
    ft = parse(desc[k][0])
    assert ft[1] == [name]
    assert parse(parse(ft[3][0])[4][0]) == {1:[w],2:[h],3:[20]}
net = parse(model[500][0])
assert net[5] == net[6] == [1]
layers = list(map(parse,net[1]))
assert len(layers)==4 and layers[0][2]==[b'low'] and layers[-1][3]==[b'high']
for a,b in zip(layers,layers[1:]):
    assert a[3] == b[2]
assert parse(layers[1][130][0]) == {10:[b'']}
assert parse(layers[3][345][0]) == {1:[2],2:[2]}
def conv(idx,c,n,k):
    obj = parse(layers[idx][100][0])
    assert obj[1]==[n] and obj[2]==[c] and obj[20]==[k,k]
    packed = parse(obj[90][0])[1][0]
    values = struct.unpack('<%df'%(c*n*k*k),packed)
    assert all(map(math.isfinite,values))
    return list(zip(*[iter(values)]*(c*k*k)))
a,b = conv(0,3,27,3), conv(2,27,12,1)
def dot(row,x):
    return sum(u*v for u,v in zip(row,x))
for rgb in [(0,0,0),(255,255,255),(124,7,229),(255,30,0)]:
    x = [v for v in rgb for _ in range(9)]
    y = [max(0,dot(row,x)) for row in a]
    assert [round(dot(row,y)) for row in b] == [v for v in rgb for _ in range(4)]
if len(sys.argv)>1:
    pathlib.Path(sys.argv[1]).write_bytes(data)
print('N2 structural checks and four RGB tests passed')
