# 51. 화면 · 버튼 연결 — 기기에서 게임 플레이

> 52 에서 바뀐 것: `m42 key` · `m42 hold` → `key` · `hold` (service/input, 런처에서도 쓴다). 끝내기는 SELECT+START 일시정지 메뉴의 "나가기". 게임 스레드는 `m42_game.c` 로 나뉘었다 ([52](52-launcher.md)).

> 2026-12-18, V261218R26. 첫 보드 (SER 4FA650B94175F3E0). 런타임 mono42-studio `e489383`.

## 1. 무엇을 왜

50 의 게임 스레드 (코어 1) 가 실제 버튼을 읽어 한 프레임을 돌리고, 런타임 화면 (`m42_fb()`) 을 LCD 로 보낸다. 사람은 기기 버튼으로, Claude 는 CLI 로 버튼을 넣고 화면을 캡처해 같은 게임을 한다.

```
버튼 (실제 | m42 key · hold) → m42_btn_set → m42_vm_frame → st7305Write(m42_fb()) — TE 를 기다려 보낸다
```

| | 내용 |
|---|---|
| 화면 형식 | 따로 할 일 없음 — 31 에서 `st7305` 의 fb 를 런타임과 같게 만들었다 (400×300, 한 줄 50 B, MSB 왼쪽, **1 = 검정**). 로드맵의 "fb 비트 뜻 통일" 은 기기 쪽에서 끝. 11_game `app_api` 의 1 = 흰색은 52 의 MONO42 판에서 따르지 않는다 |
| 버튼 순서 | 따로 할 일 없음 — 22 에서 버튼 채널을 런타임 순서 (up down left right a b start select) 로 정했다. `buttonGetData()` 의 비트가 곧 `m42_btn_set()` 마스크 |
| 박자 | `st7305Write()` 가 TE (26.7 Hz) 를 기다려 보낸다 → 한 프레임이 37.5 ms 안이면 화면 갱신마다 한 프레임. 넘으면 그 프레임은 다음 TE 로 (`late` 로 센다) |
| 정보 화면 | 게임 동안 끈다 (`infoSetEnable(false)` 는 그리던 것이 끝날 때까지 기다린다). LCD 드라이버에 잠금이 없어 화면은 한 곳만 그린다 |
| 오류 | Lua 오류면 화면에 내용과 "SELECT+START: quit" 를 그리고 기다린다 |
| 끝내기 | 실제 SELECT+START 를 1 초, 또는 `m42 stop`. 52 런처의 PAUSE 가 이 자리를 맡는다 |

- 지금 돌릴 수 있는 게임은 펌웨어에 박은 것 (`m42 info` 의 works) 이다. 버튼만으로 하는 것은 blocks · bricks · cube. 터치 (bugtap) · 기울기 (tiltball) · 소리 · 진동은 54, SD 의 카트는 53.
- LCD 로 보내는 일 (묶기 0.8 ms + TE 기다리기) 을 지금은 게임 스레드 (코어 1) 가 한다. 코어 0 으로 넘길지는 55.

## 2. 막혔던 지점

- **화면 캡처가 실패했다 (`SHOT FAIL`)** — 캡처 버퍼 37 KB 를 SRAM `malloc` 으로 받는데, 50 부터 Lua 힙 SRAM 몫 160 KB 를 쥐고 있어 24 KB 밖에 없었다. 캡처는 급하지 않아 PSRAM (`memMalloc`) 으로.
- `m42 stat` 의 fps 가 31 로 나왔다 — 초를 정수로 나눠서. ms 로 계산해 26.7.

## 3. 해 본 것

| 게임 | 결과 |
|---|---|
| blocks | 타이틀 → START → 게임. CLI 로 왼쪽 · 오른쪽 · A 돌리기 · B 떨어뜨리기, 점수 78. 26.7 fps, 평균 3.9 ms, 최대 12.3 ms, late 0, 힙 58 KB 모두 SRAM |
| cube | 스테이지 1 화면. 26.4 fps, 평균 22.5 ms, 최대 40.3 ms, late 2 (172 프레임), 힙 272 KB (SRAM 158 + PSRAM 129) |

![blocks — CLI 로 둔 몇 수](images/51-blocks.png)
![cube 스테이지 1](images/51-cube.png)

- `m42 stop` 뒤 정보 화면이 다시 그려진다 (`info info` → enable on). 폴트 기록 없음.

## 4. CLI

```
m42 run 게임              게임 시작 (바로 돌아온다). 게임 = m42 info 의 works
m42 key a+right [ms]      버튼을 ms (기본 100) 동안 누른다. 이름은 + 로 잇는다
m42 hold left | none      풀 때까지 누르고 있기
m42 stat                  fps · 프레임 평균/최대 · late · 힙 · 오류
m42 stop                  끝
python3 tools/lcd_shot.py out.png   지금 LCD 화면 (baram-term 을 거쳐)
```

Claude 가 플레이할 때: `m42 run` → `m42 key …` 와 `lcd_shot.py` 를 번갈아. `m42 key` 하나가 CLI 왕복 (약 0.2 초) 이라 빠른 반응이 필요한 장면은 어렵다.

## 5. 검증 방법

1. `m42 run blocks` → 기기 화면에 타이틀. 기기 START 또는 `m42 key start` → 게임.
2. 기기 버튼과 `m42 key` 둘 다로 블록이 움직이는지.
3. `m42 stat` — 26.7 fps 안팎, late 0.
4. SELECT+START 1 초 → 정보 화면으로 돌아온다.

## 확인 필요

- [ ] 사람이 기기 버튼으로 해 보기 — 반응 · 끊김 · SELECT+START 로 나가기 (Claude 는 CLI 로만 했다)
- [ ] CUBE 를 실제로 돌려 무거운 장면에서 끊김이 보이는지 (55 의 출발점)
- [ ] 게임 중 USB · CLI 가 계속 살아 있는지 오래 (몇 분 이상) 돌려 보기
