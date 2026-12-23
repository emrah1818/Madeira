# SPDX-License-Identifier: GPL-3.0-or-later
"""Host test of mbepatch.h on tables exported from the game.
usage: python3 run-mbepatch-test.py <exported Base dir with data/shop.mbe/*.csv, data/develop.mbe/*.csv>
Builds the MBE files from the CSVs, runs mbepatch-test on them and checks the result."""
import os, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mbe
here = os.path.dirname(os.path.abspath(__file__)); base = sys.argv[1]
exe = os.path.join(tempfile.mkdtemp(), 'mbepatch-test')
subprocess.check_call(['gcc', '-O2', '-Wall', '-o', exe, os.path.join(here, 'mbepatch-test.c')])
tmp = tempfile.mkdtemp(); fails = 0

def check(cond, msg):
    global fails
    print(('ok   ' if cond else 'FAIL ') + msg); fails += not cond

ph, prow = mbe.load_csv(f'{base}/data/shop.mbe/000_shop_parameter.csv')
lh, lrow = mbe.load_csv(f'{base}/data/shop.mbe/001_shop_lineup.csv')
dh, drow = mbe.load_csv(f'{base}/data/develop.mbe/000_develop_item.csv')
vanilla = [103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117]
for order, mode in (('normal', 'own'), ('lineup-first', 'own'), ('normal', 'vanilla')):
    tag = f'{order}/{mode}'
    sheets = [('shop_parameter', ph, prow), ('shop_lineup', lh, lrow)]
    if order == 'lineup-first': sheets.reverse()
    src, dst = f'{tmp}/shop-{order}.mbe', f'{tmp}/shop-{order}-{mode}.out.mbe'
    mbe.write(src, sheets)
    orig = mbe.read(src)
    print(subprocess.run([exe, 'shop', src, dst, mode], capture_output=True, text=True).stdout.strip())
    new = mbe.read(dst)
    check([r[:2] + r[3:] for r in new['shop_parameter']] == [r[:2] + r[3:] for r in orig['shop_parameter']], f'[{tag}] shop_parameter unchanged (strings included)')
    o, n = orig['shop_lineup'], new['shop_lineup']
    nadd = 32 if mode == 'own' else 30
    check(len(n) == len(o) + nadd, f'[{tag}] {nadd} lineup rows added')
    theater = lambda r: 91 <= int(r[1]) <= 96     # no flags; new rows: run-theater-test.py
    same = all(a == b or (theater(a) and a[0] == b[0] and b[8] == '') or (a[1] == '1000' and a[:8] == b[:8] and b[8] == '') for a, b in zip(o, n))
    check(same, f'[{tag}] old lineup rows kept, only Zudomon and theater rows changed')
    check(sum(1 for a in o if a[1] == '1000' and a[8]) == 56 and not any(b[8] for b in n if b[1] == '1000'),
          f'[{tag}] all 56 Zudomon flags gone')
    check(sum(1 for b in n if b[8]) == sum(1 for a in o if a[8] and a[1] != '1000' and not theater(a)), f'[{tag}] flag count of other shops unchanged')
    if mode == 'own':
        want = [[str(g * 100000 + 99000 + i), str(g), '', str(9901 + i), '', '-1', '-1', '-1'] for g in (1000, 1001) for i in range(16)]
    else:
        want = [[str(g * 100000 + 90000 + r), str(g), '', str(r), '', '-1', '-1', '-1'] for g in (1000, 1001) for r in vanilla]
    check([b[:8] for b in n[-nadd:]] == want, f'[{tag}] new rows at Zudomon and Wendimon point at the right recipes')
    print(subprocess.run([exe, 'shop', dst, dst + '2', mode], capture_output=True, text=True).stdout.strip())
    check(mbe.read(dst + '2') == new, f'[{tag}] second pass changes nothing')

src, dst = f'{tmp}/develop.mbe', f'{tmp}/develop.out.mbe'
mbe.write(src, [('develop_item', dh, drow)])
orig = mbe.read(src)
print(subprocess.run([exe, 'develop', src, dst], capture_output=True, text=True).stdout.strip())
new = mbe.read(dst)['develop_item']
check(new[:-16] == orig['develop_item'], 'develop_item: old recipes unchanged')
check(len(new) == len(orig['develop_item']) + 16 and all(
    r[0] == str(9901 + i) and r[1] == str(901 + i) and r[5] == '10000' and all(r[k] == '0' for k in range(6, 27, 3))
    for i, r in enumerate(new[-16:])), 'develop_item: recipes 9901-9916 make items 901-916 for 10000, no materials')
sys.exit(1 if fails else 0)
