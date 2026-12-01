"""Gera os ícones, imagens do instalador e arte do site a partir da alma ao vivo.

Fonte: `tamashi --grab tools/icon/soul-1024.png --size 1024 --state calm
--seconds 3 --quality full` (fundo transparente, não versionada).

Tamanhos grandes (>= 48 px) mostram a alma inteira (corpo + fumaça baixa);
os pequenos (<= 32 px) recortam o coração brilhante da chama para continuar
legíveis. O brilho se apaga em círculo antes da borda, para não sobrar um
quadrado. Os ícones do app (.ico e PNGs de assets/icon) vão sobre um quadrado
arredondado escuro, para ler bem em fundos claros; a arte do site fica
transparente (o site é só escuro).

Uso: python tools/icon/make_icon.py <soul-1024.png>
"""
import math
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
BG = (0x0E, 0x0E, 0x12)

src = Image.open(sys.argv[1]).convert("RGBA")
alpha = src.getchannel("A")
W, H = src.size

# O corpo da alma é a parte densa; a fumaça acima tem alfa baixo.
dense = alpha.point(lambda a: 255 if a > 230 else 0)
body_l, body_t, body_r, body_b = dense.getbbox()
bw, bh = body_r - body_l, body_b - body_t
cx = (body_l + body_r) / 2


def square_crop(box_center, side):
    x, y = box_center
    side = int(side)
    out = Image.new("RGBA", (side, side))
    box = (int(x - side / 2), int(y - side / 2), int(x + side / 2), int(y + side / 2))
    out.paste(src.crop(box), (-min(box[0], 0), -min(box[1], 0)))
    return out


def radial_fade(img, inner=0.72):
    w, h = img.size
    mask = Image.new("L", (w, h))
    px = mask.load()
    for y in range(h):
        for x in range(w):
            d = math.hypot((x + 0.5) / w - 0.5, (y + 0.5) / h - 0.5) / 0.5
            t = min(1.0, max(0.0, (1.0 - d) / (1.0 - inner)))
            px[x, y] = round(255 * t * t * (3 - 2 * t))
    r, g, b, a = img.split()
    a = a.point(lambda v: 0 if v < 24 else v)  # halo bem fraco some de vez
    return Image.merge("RGBA", (r, g, b, ImageChops.multiply(a, mask)))


# Alma inteira: corpo mais um pouco de fumaça acima, quadrado.
large_side = bh * 1.4
large_src = square_crop((cx, body_b - large_side / 2 + bh * 0.05), large_side)
large = radial_fade(large_src.resize((256, 256), Image.LANCZOS))
# Coração da chama: terço inferior-central do corpo.
heart_side = bh * 0.5
heart_src = square_crop((cx, body_b - heart_side / 2), heart_side)
small = radial_fade(heart_src.resize((64, 64), Image.LANCZOS), inner=0.8)

def on_tile(art, side, pad=0.06, radius=0.22, ss=4):
    """Alma sobre um quadrado arredondado #0e0e12 que ocupa o ícone todo.

    Sem o fundo, a chama clara some em barras de tarefas e pastas claras.
    """
    big = side * ss
    mask = Image.new("L", (big, big))
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, big - 1, big - 1),
                                           radius=round(big * radius), fill=255)
    tile = Image.new("RGBA", (side, side), BG + (255,))
    tile.putalpha(mask.resize((side, side), Image.LANCZOS))
    inner = max(1, round(side * (1 - 2 * pad)))
    art = art.resize((inner, inner), Image.LANCZOS)
    tile.alpha_composite(art, ((side - inner) // 2, (side - inner) // 2))
    return tile


images = [on_tile(large, s) for s in (256, 128, 64, 48)]
images += [on_tile(small, s) for s in (32, 24, 16)]
icon_dir = ROOT / "assets" / "icon"
images[0].save(icon_dir / "tamashi.ico", format="ICO",
               sizes=[im.size for im in images], append_images=images[1:])
images[0].save(icon_dir / "tamashi-256.png", optimize=True)
on_tile(small, 64).save(icon_dir / "tamashi-small.png", optimize=True)


def on_dark(img, size):
    bg = Image.new("RGBA", size, BG + (255,))
    bg.alpha_composite(img, ((size[0] - img.width) // 2, (size[1] - img.height) // 2))
    return bg.convert("RGB")


# Instalador: alma inteira centrada sobre #0e0e12, BMP 24 bits.
whole = src.crop((int(cx - bh * 0.5), 0, int(cx + bh * 0.5), H))
whole = whole.crop(whole.getchannel("A").point(lambda a: 255 if a > 8 else 0).getbbox())
inst = ROOT / "installer"
wiz = whole.copy()
wiz.thumbnail((140, 280), Image.LANCZOS)
on_dark(wiz, (164, 314)).save(inst / "wizard.bmp", format="BMP")
on_dark(large.resize((50, 50), Image.LANCZOS), (55, 58)).save(inst / "wizard-small.bmp", format="BMP")

# Site: favicon e alma inteira.
site = ROOT / "site" / "public"
large.save(site / "icon.png", optimize=True)
full = whole.copy()
full = full.resize((round(full.width * 480 / full.height), 480), Image.LANCZOS)
full.save(site / "soul.png", optimize=True)
