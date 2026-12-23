#!/usr/bin/env python3
"""Bricht ab, wenn in einer Zeile Code hinter einem //-Kommentar steht (dann ist er wirkungslos).
Fünfmal passiert (Flitzi Local 2.8.x): innerhalb von Zeilen nur /* … */ benutzen, // nur am Zeilenende ohne Code dahinter.
Aufruf: python3 tools/code_hinter_kommentar.py <Dateien oder Ordner …>"""
import re, sys, os
CODE = re.compile(r"""(\b(if|for|while|return|switch)\s*\(|\b(const|let|var|auto|static)\s+[A-Za-z_]\w*\s*[=;(\[]|\b[A-Za-z_][\w.:>-]*\([^()]*\)\s*;|;\s*\}|\}\s*(else|catch)\b|\b[A-Za-z_]\w*(\[[^\]]*\])?\s*(\+\+|--)\s*;|\b[A-Za-z_]\w*(\[[^\]]*\])?\s*(=|\+=|-=)\s*[^=;\s]*[(.\["'0-9-][^=;]*;)""")
def strip_strings(line):
    out, q, i = [], None, 0
    while i < len(line):
        c = line[i]
        if q:
            if c == '\\': i += 2; continue
            if c == q: q = None
            out.append(' '); i += 1; continue
        if c in '"\'`': q = c; out.append(' '); i += 1; continue
        if line.startswith('/*', i):
            j = line.find('*/', i + 2); j = len(line) if j < 0 else j + 2; out.append(' ' * (j - i)); i = j; continue
        out.append(c); i += 1
    return ''.join(out)
def check(path):
    bad = []
    with open(path, encoding='utf-8', errors='replace') as f:
        for n, line in enumerate(f, 1):
            s = strip_strings(line.rstrip('\n'))
            k = -1
            for m in re.finditer(r'//', s):
                j = m.start()
                if j > 0 and s[j - 1] in ':\\': continue   # URL oder Regex (\\/\\/)
                k = j; break
            if k < 0: continue
            if not s[:k].strip(): continue   # reine Kommentarzeile
            rest = line[k + 2:]
            if CODE.search(rest): bad.append((n, line.strip()[:160]))
    return bad
files = []
for a in sys.argv[1:] or ['.']:
    if os.path.isdir(a):
        for r, _, fs in os.walk(a):
            if 'node_modules' in r or '/.git' in r or '/dist' in r: continue
            files += [os.path.join(r, x) for x in fs if x.endswith(('.cpp', '.h', '.js'))]
    else: files.append(a)
total = 0
for p in sorted(files):
    for n, l in check(p): print(f'{p}:{n}: Code hinter // ? → {l}'); total += 1
print(f'{total} Fundstellen' if total else 'keine Fundstellen'); sys.exit(1 if total else 0)
