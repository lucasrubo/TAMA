# Gera caelestia/services/SchemeCatalog.qml: python scripts/schemes/gen-schemes.py caelestia/services/SchemeCatalog.qml
import json, colorsys, sys
import os
base = json.load(open(os.path.join(os.path.dirname(__file__), "grafite.json"), encoding='utf-8'))['colours']
KEEP = lambda k: k.startswith(('error','onError','success','onSuccess','term')) or k in ('shadow','scrim')
def role(k):
    kl = k.lower()
    if 'tertiary' in kl: return 'tertiary'
    if 'secondary' in kl: return 'secondary'
    if 'primary' in kl or k == 'surfaceTint': return 'primary'
    return 'neutral'
SAT = {'primary': .42, 'secondary': .22, 'tertiary': .32, 'neutral': .07}
def tint(hexc, hue, s):
    r, g, b = (int(hexc[i:i+2], 16) / 255 for i in (0, 2, 4))
    h, l, _ = colorsys.rgb_to_hls(r, g, b)
    # nos extremos (quase preto/branco) a saturação some de qualquer jeito
    r, g, b = colorsys.hls_to_rgb(hue / 360, l, s)
    return ''.join(f'{round(c*255):02x}' for c in (r, g, b))
presets = [
    ('grafite', 'Grafite', None),
    ('oceano', 'Oceano', 210),
    ('floresta', 'Floresta', 145),
    ('ametista', 'Ametista', 270),
    ('ambar', 'Âmbar', 35),
    ('rosa', 'Rosa', 335),
    ('ardosia', 'Ardósia', 195),
]
out = []
for name, label, hue in presets:
    if hue is None:
        cols = dict(base)
    else:
        cols = {}
        for k, v in base.items():
            if KEEP(k): cols[k] = v; continue
            r = role(k)
            h = (hue + 60) % 360 if r == 'tertiary' else hue
            s = SAT[r] * (0.5 if name == 'ardosia' else 1)
            cols[k] = tint(v, h, s)
    out.append({'name': name, 'label': label, 'flavour': 'default', 'mode': 'dark', 'variant': 'tonalspot' if hue is not None else 'monochrome', 'colours': cols})
js = json.dumps(out, ensure_ascii=False, indent=4)
qml = '''pragma Singleton

import Quickshell

// Tamashi v2: esquemas de cor embutidos (no Linux vinham do `caelestia scheme list`).
// Gerado por scripts/schemes/gen-schemes.py a partir da Grafite (o esquema do Lucas): os outros
// são a Grafite com um matiz por cima (forte em primary, leve em secondary/tertiary,
// quase nada nas superfícies). Ver caelestia/PATCHES.md.
Singleton {
    readonly property string defaultScheme: "grafite"
    readonly property var schemes: %s

    function find(name: string): var {
        return schemes.find(s => s.name === name) ?? null;
    }
}
''' % js.replace('\n', '\n    ')
open(sys.argv[1], 'w', encoding='utf-8', newline='\n').write(qml)
