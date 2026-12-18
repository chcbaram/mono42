#!/usr/bin/env python3
"""펌웨어에 박을 게임 (내장 게임) 의 자산 · 카트 표를 만든다 (53 앞, studio 82b1d2d 요청).

  mkgames.py <builtin-games.json> <games 폴더> <out.S> <out.inc>

  입력   studio tools/builtin-games.py 의 출력 (cart.json 의 "builtin": true 인 게임만)
         [{id, title, version, author, fps, entry, cover, dir, files: [...]}, ...]
  out.S   게임 파일마다 .incbin (m42_assets.S 와 같은 ASSET 모양, 끝에 0 한 바이트)
  out.inc m42_game.c 가 include 한다 — extern 선언 · 게임마다 m42_file_t 표 · carts[]
  out.S.deps  넣은 파일 경로 한 줄씩 — m42.cmake 가 out.S 의 OBJECT_DEPENDS 로 (.incbin 은 컴파일러가 의존을 모른다)

  - files[0] 은 늘 entry (m42_game.c 가 files[0] 을 진입점으로 연다). 나머지는 도구가 준 순서 (정렬).
  - 기호 이름은 g<게임 번호>_<파일 번호> — 파일 이름에 무엇이 와도 C 이름이 깨지지 않게.
  - 문자열 (제목 등) 은 UTF-8 그대로 C 문자열로 (", \\ 만 이스케이프).
  - 내용이 같으면 파일을 다시 쓰지 않는다 (불필요한 다시 빌드를 막는다).
  - 같은 입력이면 같은 출력.
"""
import json
import os
import sys


def c_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def write_if_changed(path, text):
    if os.path.isfile(path) and open(path, encoding="utf-8").read() == text:
        return False
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    return True


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    json_path, games_dir, out_s, out_inc = sys.argv[1:]
    games = json.load(open(json_path, encoding="utf-8"))
    if not games:
        sys.exit("mkgames: 내장 게임이 없다 (cart.json 의 builtin 이 모두 false)")

    s = ["/* m42_games.S — mkgames.py 가 만든다. 고치지 않는다 (studio cart.json 의 builtin 을 바꾼다) */",
         '  .section .rodata.m42_games, "a"',
         "  .balign 4"]
    inc = ["/* m42_games.inc — mkgames.py 가 만든다. 고치지 않는다 (studio cart.json 의 builtin 을 바꾼다)",
           " * m42_game.c 가 include 한다: 내장 게임의 파일 표와 carts[] */",
           ""]
    tables = []
    rows = []

    for gi, g in enumerate(games):
        files = list(g["files"])
        entry = g.get("entry", "main.lua")
        if entry not in files:
            sys.exit(f"mkgames: {g['id']}: entry {entry} 이 files 에 없다")
        files.remove(entry)
        files.insert(0, entry)

        decl = []
        ents = []
        for fi, name in enumerate(files):
            sym = f"g{gi}_{fi}"
            path = os.path.abspath(os.path.join(games_dir, g["dir"], name))
            if not os.path.isfile(path):
                sys.exit(f"mkgames: 파일이 없다: {path}")
            s.append(f"  .global {sym}; {sym}: .incbin {c_str(path)}; .global {sym}_end; {sym}_end: .byte 0; .balign 4")
            decl.append(f"extern const char {sym}[], {sym}_end[];")
            ents.append(f"{{{c_str(name)}, {sym}, {sym}_end}}")
        inc.append(f"// {g['id']} ({g['dir']}/) — {len(files)} files")
        inc.extend(decl)
        tables.append(f"static const m42_file_t f_g{gi}[] = {{{', '.join(ents)}, {{NULL}}}};")
        rows.append(f"  {{{c_str(g['id'])}, {c_str(g['title'])}, {c_str(g['version'])}, {c_str(g['author'])}, f_g{gi}}},")

    inc.append("")
    inc.extend(tables)
    inc.append("")
    inc.append("static const m42_cart_t carts[] = {")
    inc.extend(rows)
    inc.append("};")
    s.append("")
    inc.append("")

    os.makedirs(os.path.dirname(os.path.abspath(out_s)), exist_ok=True)
    deps = [os.path.abspath(os.path.join(games_dir, g["dir"], n)) for g in games for n in g["files"]]
    ch = write_if_changed(out_s + ".deps", "\n".join(deps) + "\n")
    ch |= write_if_changed(out_s, "\n".join(s))
    ch |= write_if_changed(out_inc, "\n".join(inc))
    n_files = sum(len(g["files"]) for g in games)
    print(f"mkgames: {len(games)} games, {n_files} files ({', '.join(g['id'] for g in games)})"
          f"{'' if ch else ' — unchanged'}")


if __name__ == "__main__":
    main()
