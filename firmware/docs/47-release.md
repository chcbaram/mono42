# 47. GitHub 릴리스 — 이미지 묶음

기기에 들어가는 이미지 넷을 한 릴리스로 낸다. studio 의 Device update 창이 최신 릴리스를 받아 굽는다 (studio `docs/14-device-update.md` 「GitHub 릴리스」).

## 묶음

| 파일 | kind | 내용 |
|---|---|---|
| `mono42-fw-app.bin` | firmware | 앱 (TAG 포함) |
| `mono42-fonts.bin` | fonts | 글꼴 자산 (`asset.bin`) |
| `mono42-rf-nrf52.bin` | module | 무선 모듈 (`zephyr.bin`) |
| `mono42-boot.uf2` | boot | 부트로더. 새 보드 · 부트로더 업데이트용 (BOOTSEL 드라이브에 복사). studio 의 새 보드 세팅이 쓴다 ([35](35-ble.md) 4절) |
| `manifest.json` | | `format` 1 · 판 · 날짜 · 커밋 · 파일마다 `kind` · `name` · `version` · `size` · `sha256` |
| `LICENSES.txt` | | 이 저장소와 이미지에 들어간 오픈소스의 고지 |

- 태그 · 릴리스 이름 = **앱 판** (`V261224R17`). 모듈이나 부트로더만 바뀌어도 앱 판을 올려서 낸다
- studio 는 GitHub API 로 최신 판을 찾아 그 릴리스의 `manifest.json` 을 받는다. API 가 안 될 때만 `releases/latest/download/` 를 쓴다 (새 릴리스를 몇 분 늦게 알았다). **릴리스 태그 = manifest 의 `version`**, 파일 이름도 바꾸지 않는다
- `format` 이 1 이 아니면 studio 가 거절한다. 모르는 `kind` 는 건너뛴다 → 파일을 더하는 것은 `format` 을 그대로 두고 해도 된다

## 내는 법

```bash
cd firmware/mono42-fw
python3 tools/mkrelease.py              # 셋 다 빌드 → build/release/<앱 판>/ (올리지 않는다)
python3 tools/mkrelease.py --publish    # 위 + GitHub 릴리스 (공개!)
```

모듈 빌드에 NCS v3.1.0 이 있어야 한다 (다른 자리면 `NCS_ROOT`). `--publish` 는 `gh` 로그인을 쓴다.

올리기 전에 [changelog.md](changelog.md) 에 그 판의 변경사항을 한국어로 짧게 적는다. 그 절이 릴리스 설명이 된다.

도구가 막는 것: 변경사항이 없음 (올릴 때) · 이미지 안의 판이 `hw_def.h` 와 다름 · 이미지에 개인 경로 (`/Users/` · `/home/`) · 라이선스 파일 없음 · (올릴 때) 커밋하지 않은 것 · `origin/main` 이 아닌 커밋.

올리기 전에 studio 로 먼저 본다: `python3 -m http.server -d build/release/<판>` 을 띄우고 `MONO42_RELEASE_URL=http://127.0.0.1:8000/ mono42-studio`.

## 라이선스

이미지에 들어간 것은 링크 맵으로 골랐다. MIT · BSD · Apache-2.0 · OFL (글꼴) · Nordic 5-Clause (모듈의 MPSL · SoftDevice Controller · 암호) 이고, `src/` 와 런타임에 GPL 문구는 없다. sdio_rp2350 은 MIT. libgcc 는 GCC Runtime Library Exception 이라 고지에 넣지 않았다. **라이브러리를 더하면 `mkrelease.py` 의 `NOTICES` 에도 더한다.**

Nordic 5-Clause 는 Nordic 칩에서만 쓰는 조건이다. nRF52840 모듈용이라 맞다.

## 확인 (2026-12-24)

- 로컬 서버의 묶음으로 studio 창에서 V261224R16 (판 글자만 바꾼 시험 빌드) → R17 3.3 초, 글꼴 · 모듈은 same 이라 보내지 않음
- 새 폴더에서 빌드한 앱과 크기가 같다 (871,824 B)
- 첫 릴리스 V261224R17 을 올리고 GitHub 에서 받아 확인: `studio device update --latest` 로 R16 → R17
- 부트로더 UF2 를 릴리스에서 받아 굽기: 첫 보드와 다른 보드에서 studio 새 보드 세팅으로 됨. 플래시가 통째로 빈 새 보드인지는 확인하지 못했다
