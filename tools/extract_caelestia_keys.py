"""Gera compat/shortcuts/caelestia-keys.json a partir dos dots do Caelestia.

Uso (python -I, de fora da pasta dos arquivos baixados):
    python -I tools/extract_caelestia_keys.py <keybinds.lua> <variables.lua> <saida.json> \
        --commit <sha> --fetched <AAAA-MM-DD>

Os .lua são DADOS: lidos como texto, nunca executados nem avaliados. Só as chamadas
`create_bind(<teclas>, hl.dsp.global("caelestia:<nome>")[, flags])` viram atalhos; as
teclas vêm de literais "..." ou de `vars.kb*` (resolvidos no variables.lua, também como
texto). Qualquer bind `caelestia:` que não der para ler é pulado e relatado. Imprime o que
foi mapeado, pulado e os `exec_cmd` (fase 3). Ver compat/shortcuts/KEYS.md.
"""
import argparse
import hashlib
import json
import re
import sys

REPO = "https://github.com/caelestia-dots/caelestia"
FILES = ["hypr/hyprland/keybinds.lua", "hypr/variables.lua"]

# Atalhos cujo backend do Caelestia ainda é stub no Windows: ficam no JSON, mas o
# registro não liga a tecla (ela continua com o Windows). Reativar = apagar daqui e gerar de novo.
DEFERRED = {
    "mediaToggle": "fase 3",
    "mediaNext": "fase 3",
    "mediaPrev": "fase 3",
    "mediaStop": "fase 3",
}

MODS = {"SUPER": "Win", "ALT": "Alt", "CTRL": "Ctrl", "SHIFT": "Shift"}
MOD_KEYS = {"SUPER_L": "SUPER", "SUPER_R": "SUPER"}
KEYS = {"SPACE": "Space", "TAB": "Tab", "ESCAPE": "Escape", "BACKSPACE": "Backspace", "DELETE": "Delete",
        "MINUS": "Minus", "EQUAL": "Equal", "COMMA": "Comma", "PERIOD": "Period", "BACKSLASH": "Backslash",
        "PRINT": "Print", "LEFT": "Left", "RIGHT": "Right", "UP": "Up", "DOWN": "Down",
        "PAGE_UP": "PageUp", "PAGE_DOWN": "PageDown", "RETURN": "Enter"}
ORDER = ["Ctrl", "Alt", "Shift", "Win"]


def translate(chord):
    mods, key = set(), None
    for p in (p.strip() for p in chord.split("+")):
        u = p.upper()
        if u in MODS:
            mods.add(MODS[u])
        elif u in MOD_KEYS:
            mods.add(MODS[MOD_KEYS[u]])  # SUPER + SUPER_L = Super sozinho
        elif key is None:
            if u.startswith("XF86"):
                return None, "tecla de midia/brilho (XF86): fica com o Windows enquanto Mpris/brilho sao stubs (fase 3)"
            if u.startswith("MOUSE"):
                return None, "mouse/roda nao e tecla"
            if re.fullmatch(r"[A-Z0-9]", u) or re.fullmatch(r"F([1-9]|1[0-9]|2[0-4])", u):
                key = u
            elif u in KEYS:
                key = KEYS[u]
            else:
                return None, "tecla desconhecida: " + p
        else:
            return None, "mais de uma tecla"
    text = "+".join([m for m in ORDER if m in mods] + ([key] if key else []))
    if not text:
        return None, "vazio"
    if ("Win" in mods and key == "L") or ({"Ctrl", "Alt"} <= mods and key == "Delete"):
        return None, "reservado pelo Windows (nunca engolido)"
    return text, None


def calls(text, fname):
    """Corpo de cada fname( ... ) com parenteses balanceados, ignorando strings Lua."""
    out, i = [], 0
    while True:
        i = text.find(fname + "(", i)
        if i < 0:
            return out
        j, depth, q = i + len(fname), 0, None
        while j < len(text):
            c = text[j]
            if q:
                if c == "\\":
                    j += 1
                elif c == q:
                    q = None
            elif c in "\"'":
                q = c
            elif c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        if depth != 0:
            out.append(None)  # chamada sem fechar: relatada
            return out
        out.append(text[i + len(fname) + 1:j])
        i = j


def split_args(body):
    args, depth, q, cur = [], 0, None, ""
    for k, c in enumerate(body):
        if q:
            cur += c
            if c == q and body[k - 1] != "\\":
                q = None
            continue
        if c in "\"'":
            q = c
        elif c in "({[":
            depth += 1
        elif c in ")}]":
            depth -= 1
        elif c == "," and depth == 0:
            args.append(cur.strip())
            cur = ""
            continue
        cur += c
    args.append(cur.strip())
    return args


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("keybinds")
    ap.add_argument("variables")
    ap.add_argument("out")
    ap.add_argument("--commit", required=True)
    ap.add_argument("--fetched", required=True)
    a = ap.parse_args()

    raw_kb = open(a.keybinds, "rb").read()
    raw_vs = open(a.variables, "rb").read()
    kb, vs = raw_kb.decode("utf-8"), raw_vs.decode("utf-8")

    variables = {}
    for m in re.finditer(r'^\s*(kb\w+)\s*=\s*(\{[^}]*\}|"[^"]*")', vs, re.M):
        variables[m.group(1)] = re.findall(r'"([^"]*)"', m.group(2))

    def chords_of(expr):
        res = []
        for tok in re.findall(r'"([^"]*)"|vars\.(kb\w+)', expr):
            if tok[0]:
                res.append((tok[0], tok[0]))
            elif tok[1] in variables:
                res += [(c, "vars." + tok[1]) for c in variables[tok[1]]]
        return res

    mapped, skipped, unreadable, execs = [], [], [], []
    for body in calls(kb, "create_bind"):
        if body is None:
            unreadable.append("create_bind( sem fechar")
            continue
        if body.startswith("keybinds,"):
            continue  # a definicao local de create_bind
        args = split_args(body)
        if len(args) < 2:
            if "caelestia:" in body:
                unreadable.append(" ".join(body.split()))
            continue
        keys_expr, action = args[0], args[1]
        flags = args[2] if len(args) > 2 else ""
        if flags.startswith("function"):
            flags = "release (so no launcher_default)" if "release" in flags else "funcao"
        g = re.fullmatch(r'hl\.dsp\.global\("caelestia:(\w+)"\)', action)
        if g:
            chords = chords_of(keys_expr)
            if not chords:
                unreadable.append(" ".join(body.split()))
                continue
            for chord, origin in chords:
                text, why = translate(chord)
                entry = {"name": g.group(1), "hyprland": chord, "origin": origin}
                if flags:
                    entry["flags"] = flags
                if text:
                    entry["chord"] = text
                    if g.group(1) in DEFERRED:
                        entry["deferred"] = DEFERRED[g.group(1)]
                    mapped.append(entry)
                else:
                    entry["reason"] = why
                    skipped.append(entry)
        elif "caelestia:" in action:
            for chord, origin in chords_of(keys_expr):
                skipped.append({"name": ",".join(re.findall(r'caelestia:(\w+)', action)), "hyprland": chord,
                                "origin": origin, "reason": "funcao Lua com exec_cmd + global (nao e 'global' puro)"})
        elif "exec_cmd" in action:
            execs.append({"keys": [c for c, _ in chords_of(keys_expr)], "cmd": " ".join(action.split())})

    out = {
        "source": {
            "repo": REPO,
            "commit": a.commit,
            "files": FILES,
            "sha256": {FILES[0]: hashlib.sha256(raw_kb).hexdigest(), FILES[1]: hashlib.sha256(raw_vs).hexdigest()},
            "fetched": a.fetched,
            "note": "Gerado por tools/extract_caelestia_keys.py (linhas hl.dsp.global(\"caelestia:<nome>\")); ver KEYS.md.",
        },
        "bindings": [{k: e[k] for k in ("name", "chord", "hyprland", "origin", "flags", "deferred") if k in e}
                     for e in mapped],
    }
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(json.dumps(out, indent=2, ensure_ascii=False) + "\n")

    print("MAPPED")
    for e in mapped:
        print(" ", e)
    print("SKIPPED")
    for e in skipped:
        print(" ", e)
    print("EXEC")
    for e in execs:
        print(" ", e)
    if unreadable:
        print("UNREADABLE (pulados)")
        for u in unreadable:
            print(" ", u)
    return 0


if __name__ == "__main__":
    sys.exit(main())
