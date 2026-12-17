#!/usr/bin/env python3
"""m42 prof 결과에 함수 이름을 붙여 더한다 (55).

  기기: m42 prof start → (게임 · m42 bench) → m42 prof stop → m42 prof dump  (baram-ctl 로 파일에 받는다)
  PC  : python3 tools/prof.py dump.txt [build/src/mono42-fw.elf] [--all] [--top N]

기본은 m42_vm_frame 안의 표본만 센다 (--all 이면 전부).
"""
import bisect
import re
import subprocess
import sys
from collections import Counter

args = [a for a in sys.argv[1:] if not a.startswith('--')]
opt_all = '--all' in sys.argv
top = 40
for k, a in enumerate(sys.argv):
    if a == '--top':
        top = int(sys.argv[k + 1])
        args = [x for x in args if x != sys.argv[k + 1]]
if not args:
    print(__doc__)
    sys.exit(1)
dump = args[0]
elf = args[1] if len(args) > 1 else 'build/src/mono42-fw.elf'

# 함수 심볼 (주소순)
out = subprocess.run(['arm-none-eabi-nm', '-n', '-S', '--defined-only', elf],
                     capture_output=True, text=True).stdout
syms = []
for line in out.splitlines():
    p = line.split()
    if len(p) == 4 and p[2] in 'tTwW':
        syms.append((int(p[0], 16), int(p[1], 16), p[3]))
addrs = [s[0] for s in syms]


def name_of(pc):
    i = bisect.bisect_right(addrs, pc) - 1
    if i >= 0:
        a, size, n = syms[i]
        if pc < a + max(size, 2):
            return n
    return f'?{pc:08X}'


# 함수 → 묶음 (대충). 위에서부터 먼저 맞는 것
GROUPS = [
    ('Lua GC', r'^(luaC_|luaE_|sweep|propagate|atomic|singlestep|youngcollection|entersweep|reallymarkobject'
               r'|mark|traverse|clear|freeobj|GCTM|luaM_|correctgraylist|genstep|incstep|fullinc|checkSizes'
               r'|remarkupvals|convergeephemerons|restartcollection|sweep2old|sweepgen|finishgencycle)'),
    ('memory pool', r'^(m42PoolRealloc|m42PoolFree|mpool|tlsf|block_|search_suitable|mapping|remove_free'
                    r'|insert_free|adjust_request|memMalloc|memFree|l_alloc)'),
    ('Lua VM', r'^(luaV_|luaD_|luaT_|luaG_|lua_|luaL_|luaO_|luaK_|luaY_|luaX_|luaU_|luaB_|luaF_|luaS_|luaZ_'
               r'|luaH_|aux_|db_|math_|str_|tinsert|tremove|tunpack|tconcat|sort|auxsort|ipairs|next|l_'
               r'|index2value|moveresults|ccall|precallC|luaA_|getgeneric|insertkey|luaH|rehash|numusehash'
               r'|computesizes|setnodevector|auxsetnode|mainpositionTV|getfreepos|equalkey)'),
    ('m42 other', r'^m42_'),
    ('libc', r'^(memcpy|memset|memmove|memcmp|strlen|strcmp|__aeabi|__wrap|_malloc|_free|malloc|free'
             r'|realloc|__gnu|__udiv|__div|__mul)'),
    ('idle / rtos', r'^(prvIdleTask|vPort|xPort|xTask|vTask|prvCheck|__wfi|osDelay|sleep)'),
]


def group_of(n):
    for g, rx in GROUPS:
        if re.match(rx, n):
            return g
    return 'other'


fn = Counter()
grp = Counter()
total = in_frame = 0
period = 0
for line in open(dump, errors='replace'):
    m = re.search(r'prof samples (\d+) in_frame (\d+) period_us (\d+)', line)
    if m:
        period = int(m.group(3))
        continue
    m = re.match(r'^([0-9A-F]{8}) (\d+)$', line.strip())
    if not m:
        continue
    pc = int(m.group(1), 16)
    c = int(m.group(2))
    total += c
    if pc & 1:
        in_frame += c
    elif not opt_all:
        continue
    n = name_of(pc & ~1)
    fn[n] += c
    grp[group_of(n)] += c

n = sum(fn.values())
if n == 0:
    print('no samples')
    sys.exit(1)
print(f'samples {total}, in m42_vm_frame {in_frame} ({in_frame * 100 / max(total, 1):.1f} %), counted {n}'
      + (f', every {period} us' if period else ''))
print('\n== groups ==')
for g, c in grp.most_common():
    print(f'{c * 100 / n:6.1f} %  {g}')
print(f'\n== functions (top {top}) ==')
for f, c in fn.most_common(top):
    print(f'{c * 100 / n:6.1f} %  {f:40s} {group_of(f)}')
