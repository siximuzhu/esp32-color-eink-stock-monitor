# -*- coding: utf-8 -*-
"""Verify gbk_tables.h can convert 中兴通讯/海光信息/兆易创新 correctly."""
import re

h = r'D:\workspace\youn-ink-fourcolor-firmware-2bp\firmware\main\stock\gbk_tables.h'
data = open(h, encoding='utf-8').read()
m = re.search(r's_gbk_utf8\[72\]\[94\]\[3\] = \{(.*)\};', data, re.S)
body = m.group(1)
triples = [tuple(int(x) for x in t) for t in re.findall(r'\{(\d+),(\d+),(\d+)\}', body)]

def get(hb, lb):
    idx = (hb - 0xB0) * 94 + (lb - 0xA1)
    t = triples[idx]
    if t == (0, 0, 0):
        return None
    return bytes(t)

def gbk_to_utf8(b):
    out = b''
    i = 0
    while i < len(b):
        if b[i] < 0x80:
            out += bytes([b[i]])
            i += 1
        else:
            hb, lb = b[i], b[i+1]
            u = get(hb, lb)
            out += u if u else b'?'
            i += 2
    return out

tests = ['中兴通讯', '海光信息', '兆易创新']
ok = True
for s in tests:
    gbk = s.encode('gbk')
    got = gbk_to_utf8(gbk).decode('utf-8')
    status = 'OK' if got == s else 'FAIL'
    if got != s:
        ok = False
    print(f'{s}: {status} -> {got}')

# 抽查"中" (d6d0) 与"兴" (d0cb)
zhong = get(0xD6, 0xD0)
xing = get(0xD0, 0xCB)
print('中 d6d0 ->', zhong.hex(), '(expect e4b8ad)')
print('兴 d0cb ->', xing.hex(), '(expect e585b4)')
print('ALL OK' if ok else 'HAS FAILURES')
