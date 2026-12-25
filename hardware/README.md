# 하드웨어

MONO42 보드의 회로도 · PCB 와 생산 파일. 보드 버전은 뒷면 실크에 있는 `V261225` 다.

| 경로 | 내용 |
|---|---|
| [`MONO42/`](MONO42) | EasyEDA Pro 프로젝트 (폴더형 `.eprj3`). 회로도 4쪽 (MCU · DEVICES · POWER · BLE), 2층 PCB |
| [`production/`](production) | JLCPCB 주문용 거버, BOM, 부품 좌표 (CPL) |
| [`SCH_SCH-MONO42_2026-12-14.pdf`](SCH_SCH-MONO42_2026-12-14.pdf) | 회로도 PDF (V0.1) |
| [`E73-2G4M08S1C-module-schematic.png`](E73-2G4M08S1C-module-schematic.png) | BLE 모듈 안 회로 (Ebyte 그림, MIT 아님) |

## 프로젝트 열기

EasyEDA Pro 클라이언트에서 `MONO42/MONO42.eprj3` 를 연다. 2026-12-25 에 온라인 프로젝트 MONO42 를 내보내 변환한 것이고, 백업용 보드 `MONO42_1` 은 뺐다. **온라인 프로젝트와 자동으로 맞춰지지 않는다.** 한쪽을 고치면 다른 쪽은 그대로다.

## 생산 파일

| 파일 | 내용 |
|---|---|
| `Gerber_MONO42_V261225.zip` | 거버와 드릴. 부품 구멍 10, 비아 428 |
| `BOM_MONO42_V261225.csv` | 51종 122개, LCSC 부품 번호 포함 |
| `CPL_MONO42_V261225.csv` | 122개, 모두 뒷면 |

- **PCB 를 고치면 다시 뽑는다.**
- BOM · 좌표에 없는 것: 버튼 패드 SW2 ~ SW9, 스피커 접점 SPK_N · SPK_P, 진동 모터 MOT1, BLE-SWD 핀헤더 H2.
- EasyEDA v4.1.140 은 비아 구멍을 `Drill_PTH_Through.DRL` 과 `Drill_PTH_Through_Via.DRL` 에 두 번 넣는다. 여기 거버는 앞 파일에 부품 구멍만 남겼다.
- 확인한 것 (2026-12-25): DRC 0건. 거버와 드릴만으로 다시 그려 넷 96개가 모두 이어지고 단락이 없다.
- 확인하지 못한 것: 이 버전은 아직 제작하지 않았다. 부품 방향은 주문할 때 JLCPCB 미리보기로 본다.
