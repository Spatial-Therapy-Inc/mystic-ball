# 把 RGB 的 PNG 压成调色板 PNG（k 均值挑颜色），文件小一半以上，看不出差别。用法：quantize.py 进.png 出.png [颜色数]
import sys, zlib, struct
import numpy as np
def read_png(path):
    d = open(path, 'rb').read(); pos = 8; idat = b''; w = h = 0
    while pos < len(d):
        n = struct.unpack('>I', d[pos:pos + 4])[0]; t = d[pos + 4:pos + 8]
        if t == b'IHDR': w, h = struct.unpack('>II', d[pos + 8:pos + 16])
        if t == b'IDAT': idat += d[pos + 8:pos + 8 + n]
        pos += 12 + n
    return np.frombuffer(zlib.decompress(idat), np.uint8).reshape(h, 1 + w * 3)[:, 1:].reshape(h, w, 3)
img = read_png(sys.argv[1]).astype(np.float32)
k = int(sys.argv[3]) if len(sys.argv) > 3 else 256
px = img.reshape(-1, 3)
rng = np.random.default_rng(1)
# 按亮度加权取样：亮的地方（中间那团）颜色变化细，要多分几种颜色给它，不然一圈圈色阶
lum = px @ np.array([.3, .59, .11], np.float32)
wts = (lum / 255 + .03) ** 2.2
sample = px[rng.choice(len(px), 60000, replace=False, p=wts / wts.sum())]
cent = sample[rng.choice(len(sample), k, replace=False)]
for _ in range(25):
    lab = np.argmin(((sample[:, None, :] - cent[None]) ** 2).sum(-1), 1)
    for j in range(k):
        m = sample[lab == j]
        if len(m): cent[j] = m.mean(0)
idx = np.empty(len(px), np.uint8)
for s in range(0, len(px), 32768):
    idx[s:s + 32768] = np.argmin(((px[s:s + 32768, None, :] - cent[None]) ** 2).sum(-1), 1)
h, w = img.shape[:2]
idx = idx.reshape(h, w)
pal = np.clip(np.round(cent), 0, 255).astype(np.uint8)
err = np.abs(pal[idx].astype(float) - img).max()
raw = b''.join(b'\x00' + idx[y].tobytes() for y in range(h))
ch = lambda t, x: struct.pack('>I', len(x)) + t + x + struct.pack('>I', zlib.crc32(t + x) & 0xFFFFFFFF)
png = (b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 3, 0, 0, 0)) + ch(b'PLTE', pal.tobytes())
       + ch(b'IDAT', zlib.compress(raw, 9)) + ch(b'IEND', b''))
open(sys.argv[2], 'wb').write(png)
print(sys.argv[2], len(png), '字节；每个通道最多差', round(float(err), 1))
