# 答案球的商店图标（512×512）：跟应用里同一套画法——深墨绿的液体、墨往中间聚拢打旋、中间一团柔光、玻璃边和高光。
# 颜色只取设计规范的主题色（不用蓝），不写字、不出现「8」。用法：python3 make_icon.py <输出.png>
import sys, zlib, struct
import numpy as np

SS = 2                      # 先画 1024 再缩到 512，边缘平滑
N = 512 * SS
C = N / 2
PAPER, INK3, PANEL, SAGE, CREAM = (23, 28, 25), (115, 122, 112), (48, 55, 47), (159, 179, 140), (243, 230, 200)
BLACK = (0, 0, 0)
mix = lambda a, b, t: tuple(a[i] + (b[i] - a[i]) * t for i in range(3))

# ---- 噪声：跟 liquid.c 的 liq_make_noise 一样（四层格点，拉到 0..1）
def lattice(seed, o, x, y):
    h = (seed ^ ((o * 0x9E3779B1) & 0xFFFFFFFF) ^ ((x * 0x85EBCA77) & 0xFFFFFFFF) ^ ((y * 0xC2B2AE3D) & 0xFFFFFFFF)) & 0xFFFFFFFF
    h ^= h >> 15; h = (h * 0x2C1B3C6D) & 0xFFFFFFFF; h ^= h >> 12; h = (h * 0x297A2D39) & 0xFFFFFFFF; h ^= h >> 15
    return (h >> 8) / 16777216.0
def make_noise(seed=11):
    acc = np.zeros((128, 128))
    for o, (g, amp) in enumerate([(4, .5), (8, .27), (16, .15), (32, .08)]):
        lat = np.array([[lattice(seed, o, x, y) for x in range(g)] for y in range(g)])
        cell = 128 / g
        idx = np.arange(128) / cell
        i0 = idx.astype(int); f = idx - i0; s = f * f * (3 - 2 * f)
        ia, ib = i0 % g, (i0 + 1) % g
        top = lat[np.ix_(ia, ia)] * (1 - s)[None, :] + lat[np.ix_(ia, ib)] * s[None, :]
        bot = lat[np.ix_(ib, ia)] * (1 - s)[None, :] + lat[np.ix_(ib, ib)] * s[None, :]
        acc += amp * (top * (1 - s)[:, None] + bot * s[:, None])
    return (acc - acc.min()) / (acc.max() - acc.min())
NOISE = make_noise()
def samp(u, v):
    x0, y0 = np.floor(u).astype(int), np.floor(v).astype(int)
    fx, fy = u - x0, v - y0
    xa, xb, ya, yb = x0 & 127, (x0 + 1) & 127, y0 & 127, (y0 + 1) & 127
    a, b, c, d = NOISE[ya, xa], NOISE[ya, xb], NOISE[yb, xa], NOISE[yb, xb]
    return a + (b - a) * fx + (c - a + (a - b + d - c) * fx) * fy

# ---- 坐标：换成应用里的像素（窗口半径 206）
RW = 226 * SS                      # 图标里液体窗口的半径
S = RW / 206.0
yy, xx = np.mgrid[0:N, 0:N]
X = (xx + .5 - C) / S
Y = (yy + .5 - C) / S
R = np.hypot(X, Y)

# ---- 液体：跟 liq_render_smooth 一样的式子，墨停在「聚浓」快结束的样子
a, sig, pull, swirl, cx, cy = .5, 92.0, .92, 2.4, 0.0, 6.0
f1, f2, f3 = (37.0, 11.0), (91.0, 53.0), (13.0, 77.0)
ex, ey = X - cx, Y - cy
d2 = ex * ex + ey * ey
w = np.exp(-d2 / 185.0 ** 2)
sc, th = 1 + pull * w, swirl * w
sx = cx + (ex * np.cos(th) - ey * np.sin(th)) * sc
sy = cy + (ex * np.sin(th) + ey * np.cos(th)) * sc
g = np.exp(-d2 / sig ** 2)
ca, sa = np.cos(.65), np.sin(.65)
n1 = samp((sx + f1[0]) / 3.4 + 8192, (sy + f1[1]) / 3.4 + 8192)
n2 = samp((sx * ca - sy * sa + f2[0]) / 1.7 + 8192, (sx * sa + sy * ca + f2[1]) / 1.7 + 8192)
n3 = samp((sx + f3[0]) / 1.15 + 8192, (sy + f3[1]) / 1.15 + 8192)
amp = .06 * 1.6
v = .12 - .05 * Y / 206 + .42 * (1 - (X * X + Y * Y) / 206 ** 2) + amp * (n1 * .62 + n2 * .38 - .5)
v += a * (g * (.5 + 1.25 * (n3 * .7 + n1 * .3 - .5)) - .14 * (1 - g))
shade = np.clip((R - 172) / 34, 0, 1)
v = v * (1 - .62 * shade)
# 应用里的颜色表，图标上再往上接一段（墨最浓的地方到鼠尾草、带一点奶油色），小图上才看得出那团墨
stops = [(0, BLACK), (.35, mix(BLACK, SAGE, .10)), (.7, mix(PAPER, SAGE, .18)), (1, mix(PANEL, SAGE, .45)),
         (1.3, mix(SAGE, CREAM, .2))]
v = np.clip(v * 1.12, 0, 1.3)
img = np.zeros((N, N, 3))
for k in range(len(stops) - 1):
    t0, c0 = stops[k]; t1, c1 = stops[k + 1]
    m = (v >= t0) & (v <= t1)
    u = ((v - t0) / (t1 - t0))[m][:, None]
    img[m] = np.array(c0) + (np.array(c1) - np.array(c0)) * u

def over(col, alpha):
    """把 col 按 alpha（N×N，0..1）盖上去。"""
    global img
    al = np.clip(alpha, 0, 1)[..., None]
    img = img * (1 - al) + np.array(col) * al

# 中间那团柔光（墨聚到最浓的地方），小图上也看得出
over(CREAM, .38 * np.exp(-((X - cx) ** 2 + (Y - cy) ** 2) / 52.0 ** 2))
over((250, 247, 239), .45 * np.exp(-((X - cx) ** 2 + (Y - cy) ** 2) / 16.0 ** 2))

# 颗粒：远近大小不一的奶油色小点（固定的种子）
rng = np.random.default_rng(7)
for _ in range(16):
    ang, rr, z = rng.uniform(0, 2 * np.pi), np.sqrt(rng.uniform(.05, 1)) * 178, rng.uniform()
    px, py = np.cos(ang) * rr, np.sin(ang) * rr
    rad = 3.0 - 2.1 * z ** .7
    al = (.34 - .25 * z)
    over(CREAM, al * np.exp(-((X - px) ** 2 + (Y - py) ** 2) / (rad * rad)))
# 三个小气泡（圈、带一个亮点）
for bx, by, br in [(-62, -88, 6.0), (54, -112, 4.2), (88, 58, 3.4)]:
    dd = np.hypot(X - bx, Y - by)
    over(CREAM, .5 * np.clip(1.2 - np.abs(dd - br) / .9, 0, 1) * .8)
    over(CREAM, .06 * (dd < br))
    over(CREAM, .9 * np.clip(1 - np.hypot(X - bx + br * .35, Y - by + br * .35) / max(.8, br * .25), 0, 1))

# ---- 玻璃：窗口外的边、内沿一圈细线、左上的高光弧和亮点、右下一道淡弧
r_pix = np.hypot(xx + .5 - C, yy + .5 - C)
RO = 250 * SS
outside = r_pix > RW
u = np.clip((r_pix - RW) / (RO - RW), 0, 1)
edge, outer = mix(PAPER, INK3, .22), mix(PAPER, BLACK, .6)
rim = np.where(u[..., None] < .22, np.array(edge) + (np.array(PAPER) - np.array(edge)) * (u / .22)[..., None],
               np.array(PAPER) + (np.array(outer) - np.array(PAPER)) * ((u - .22) / .78)[..., None])
lit = np.clip((-(xx + .5 - C) - (yy + .5 - C)) / (2 * RO), -1, 1)  # 左上亮、右下暗
rim = rim * (1 + .10 * lit[..., None])
img = np.where(outside[..., None], rim, img)
over(INK3, .5 * np.clip(1 - np.abs(r_pix - RW) / (1.2 * SS), 0, 1))
angd = np.degrees(np.arctan2(Y, X))
band = (angd > -164) & (angd < -108)
fade = np.clip(np.minimum(angd + 164, -108 - angd) / 6, 0, 1) * band
hl = np.zeros((N, N))
for i in range(6):
    hl += (.016 + .011 * i) * (np.abs(R - 184) < (16 - 2.6 * i) / 2)
over(CREAM, hl * fade)
spx, spy = 172 * np.cos(np.radians(-129)), 172 * np.sin(np.radians(-129))
over(CREAM, .26 * np.clip(1 - np.hypot(X - spx, Y - spy) / 11, 0, 1))
band2 = (angd > 18) & (angd < 60)
over(CREAM, .045 * band2 * (np.abs(R - 192) < 1.5))
# 窗口外四角：比玻璃边再暗一点（店里圆形、方形的框都好看）
corner = r_pix > RO
over(mix(PAPER, BLACK, .72), corner * 1.0)
over(BLACK, .35 * np.clip((r_pix - RO) / (6 * SS), 0, 1) * corner)

# ---- 缩到 512、写 PNG
small = img.reshape(512, SS, 512, SS, 3).mean(axis=(1, 3))
# 轻轻糊一下（3×3 二项式），最细的噪点去掉，图标小了一半、看不出差别
k = np.array([1, 2, 1], float) / 4
pad = np.pad(small, ((1, 1), (1, 1), (0, 0)), mode='edge')
small = sum(k[i] * pad[i:i + 512, 1:513] for i in range(3))
pad = np.pad(small, ((0, 0), (1, 1), (0, 0)), mode='edge')
small = sum(k[i] * pad[:, i:i + 512] for i in range(3))
px = np.clip(np.round(small), 0, 255).astype(np.uint8)
raw = b''.join(b'\x00' + px[y].tobytes() for y in range(512))
def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xFFFFFFFF)
png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 512, 512, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')
open(sys.argv[1], 'wb').write(png)
print('写好了', sys.argv[1], len(png), '字节；最亮', px.max(axis=(0, 1)).tolist(), '最暗', px.min(axis=(0, 1)).tolist())
