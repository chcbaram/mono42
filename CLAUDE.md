# mono42 — Claude Code 작업 규칙

MONO42 (RP2350B 휴대용 게임기) 의 기기 쪽: 전용 부트로더 `mono42-boot` + 펌웨어 `mono42-fw`. PC 쪽은 `~/hdd/git/mono42-studio`.

## 먼저 읽을 것

**[firmware/docs/README.md](firmware/docs/README.md) 의 "다음 작업"** 이 이어서 할 일의 유일한 목록이다. 맨 위 항목부터 한다.
참조 프로젝트 경로 · 확정된 결정과 이유 · 열린 질문은 [firmware/docs/00-context.md](firmware/docs/00-context.md). 핀을 만지기 전에는 [firmware/docs/01-board.md](firmware/docs/01-board.md).

## 규칙

### 공용 부분은 제안 → 확인 → 진행

- **`src/common/` 아래 헤더 (`common/hw/include/*.h` · `def.h` · `core/*`) 나 공용 구조 (계층 · 폴더 배치 · 모듈 방식) 를 바꾸거나 새로 더해야 하면, 무엇을 왜 바꾸는지 먼저 제안하고 확인받은 뒤 진행한다.** 다른 baram 프로젝트와 같이 쓰는 자산이다.
- 기존 파일을 그대로 가져오는 것은 확인 없이 해도 된다. 참고 프로젝트끼리 판이 다르면 차이를 보여 주고 고르게 한다.
- 이 보드에만 필요한 것은 `hw/driver/` · `bsp/board/` · `ap/` 에서 해결한다.

### 문서

- 문서 · 주석은 한국어. 로그 · CLI 출력은 영문.
- 파일 이름은 소문자 kebab-case (`README.md` · `CLAUDE.md` 예외).
- 한 단계를 끝내면 그 단계 문서 (`firmware/docs/NN-*.md`) 를 쓴다: 무엇을 왜 · 막혔던 지점 · 검증 방법 · 확인 필요. 같은 때에 docs/README 의 현재 상태 · 다음 작업 · 로드맵 표를 고치고 날짜를 적는다.
- 결정을 바꾸면 00-context 「확정된 결정과 이유」 에 **이유까지** 남긴다.
- 확인하지 못한 것은 확인하지 못했다고 적는다. 안 되는 길도 적는다.

### 코드

- 계층은 `main → bsp → hw → ap` (qmk-link 관례). 기능 on/off 는 `hw_def.h` 의 `_USE_HW_*`.
- 핀 상수는 보드 헤더 (`src/bsp/board/mono42.h`) 에만 둔다. 드라이버에 숫자를 박지 않는다.
- 플래시에 쓰는 코드는 `flash_safe_execute()` 를 거친다 (XIP 가 멈춘다).
- 새 기능에는 확인용 CLI 명령을 같이 만든다. 디버거 없이 보는 눈이다.
- 펌웨어를 고칠 때마다 버전을 올린다: 앱 `_DEF_FIRMWATRE_VERSION` (`V261219R49`) · 부트로더 (`B261219R8`), 각 `src/hw/hw_def.h`. 형식 V/B + YYMMDD + R + 번호. **날짜가 바뀌면 R 은 1 부터 다시**, 같은 날은 R + 1. 앱 · 부트로더는 따로 센다.
- Lua 런타임 (`mono42-studio/runtime`) 은 이 저장소에서 고치지 않는다. studio 에서 고친다 (00-context).

## 보드와 주고받기

- USB 는 컴포짓 CDC 두 채널 (21단계부터): **CDC 0 = CLI 전용** (baram-term, 로그를 섞지 않는다), **CDC 1 = studio 패킷**.
- baram-term 이 포트를 쥐고 있으면 baram-term 스킬로 명령을 보내고 읽는다. 굽기 전에는 `baram-ctl release`, 끝나면 `resume`.
- 굽기: `python3 firmware/firm-sdk/tools/flash.py <uf2>` — 1200 bps 터치로 BOOTSEL. 보드가 응답하지 않으면 BOOT 누른 채 RESET.
- 보드에 무언가를 쓰기 전에 무엇을 어디에 쓰는지 말하고 시작한다. BOOTSEL ROM 은 늘 살아 있어 플래시로 벽돌이 되지는 않는다.

## 빌드

```bash
cd firmware/mono42-fw            # 시험 펌웨어는 firmware/examples/<이름>
cmake -S . -B build -G Ninja
cmake --build build
```

- `PICO_SDK_PATH` 환경변수를 쓰지 않는다. CMakeLists 가 `firmware/firm-sdk/pico-sdk` 를 직접 지정한다.
- 서브모듈은 `--recursive` 로 받지 않는다 → [firmware/docs/10-dev-environment.md](firmware/docs/10-dev-environment.md).

## 커밋

- 커밋 메시지에 Claude 서명을 넣지 않는다.
