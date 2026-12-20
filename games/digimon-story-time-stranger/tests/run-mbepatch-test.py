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
for order in ('normal', 'lineup-first'):
    sheets = [('shop_parameter', ph, prow), ('shop_lineup', lh, lrow)]
    if order == 'lineup-first': sheets.reverse()
    src, dst = f'{tmp}/shop-{order}.mbe', f'{tmp}/shop-{order}.out.mbe'
    mbe.write(src, sheets)
    orig = mbe.read(src)
    print(subprocess.run([exe, 'shop', src, dst], capture_output=True, text=True).stdout.strip())
    new = mbe.read(dst)
    check(new['shop_parameter'] == orig['shop_parameter'], f'[{order}] shop_parameter unchanged (strings included)')
    o, n = orig['shop_lineup'], new['shop_lineup']
    check(len(n) == len(o) + 11, f'[{order}] 11 lineup rows added')
    same = all(a == b or (a[1] == '1000' and a[:8] == b[:8] and b[8] == '') for a, b in zip(o, n))
    check(same, f'[{order}] old lineup rows kept, only Zudomon flags cleared')
    check(sum(1 for a in o if a[1] == '1000' and a[8]) == 56 and not any(b[8] for b in n if b[1] == '1000'),
          f'[{order}] all 56 Zudomon flags gone, other groups keep theirs')
    check(sum(1 for b in n if b[8]) == sum(1 for a in o if a[8] and a[1] != '1000'), f'[{order}] flag count of other shops unchanged')
    check([b[:8] for b in n[-11:]] == [[str(100099901 + i), '1000', '', str(9901 + i), '', '-1', '-1', '-1'] for i in range(11)],
          f'[{order}] new rows sell recipes 9901-9911 at Zudomon')
    # patching twice adds nothing
    print(subprocess.run([exe, 'shop', dst, dst + '2'], capture_output=True, text=True).stdout.strip())
    check(mbe.read(dst + '2') == new, f'[{order}] second pass changes nothing')

src, dst = f'{tmp}/develop.mbe', f'{tmp}/develop.out.mbe'
mbe.write(src, [('develop_item', dh, drow)])
orig = mbe.read(src)
print(subprocess.run([exe, 'develop', src, dst], capture_output=True, text=True).stdout.strip())
new = mbe.read(dst)['develop_item']
check(new[:-11] == orig['develop_item'], 'develop_item: old recipes unchanged')
check(all(r[0] == str(9901 + i) and r[1] == str(901 + i) and r[5] == '10000' and r[6] == '0' and r[8] == '0'
          for i, r in enumerate(new[-11:])), 'develop_item: recipes 9901-9911 make eggs 901-911 for 10000, no materials')
sys.exit(1 if fails else 0)
