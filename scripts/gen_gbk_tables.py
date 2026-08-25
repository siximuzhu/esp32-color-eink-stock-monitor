# -*- coding: utf-8 -*-
"""Generate GBK->UTF-8 conversion table (GB2312 hanzi zone 0xB0A1-0xF7FE)."""
rows = []
for hb in range(0xB0, 0xF8):
    row = []
    for lb in range(0xA1, 0xFE + 1):
        try:
            u = bytes([hb, lb]).decode('gbk').encode('utf-8')
            if len(u) == 3:
                row.append(u)
            else:
                row.append(b'\x00\x00\x00')
        except Exception:
            row.append(b'\x00\x00\x00')
    rows.append(row)

with open(r'D:\workspace\youn-ink-fourcolor-firmware-2bp\firmware\main\stock\gbk_tables.h',
          'w', encoding='utf-8') as f:
    f.write('// Auto-generated GBK->UTF-8 table (GB2312 hanzi zone 0xB0A1-0xF7FE)\n')
    f.write('// Generated from Python gbk codec. 0 means unmapped.\n')
    f.write('#ifndef STOCK_GBK_TABLES_H\n#define STOCK_GBK_TABLES_H\n\n')
    f.write('#include <cstdint>\n\n')
    f.write('// s_gbk_utf8[hb-0xB0][lb-0xA1] = 3-byte UTF-8 (0,0,0 if unmapped)\n')
    f.write('static const uint8_t s_gbk_utf8[72][94][3] = {\n')
    for row in rows:
        f.write('{')
        parts = []
        for u in row:
            parts.append('{%d,%d,%d}' % (u[0], u[1], u[2]))
        f.write(','.join(parts))
        f.write('},\n')
    f.write('};\n\n#endif\n')

print('generated rows:', len(rows), 'cols:', len(rows[0]))
