#ifndef GB_GAME_H_
#define GB_GAME_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "ap_def.h"


/*
 * gb_game — 게임보이 · 컬러 롬 한 판 (56)
 *
 * 게임 스레드 (코어 1, m42_game.c) 가 Lua 대신 부른다. 프레임 박자 · 일시정지 · 화면 보내기는 게임 스레드가 한다.
 *
 *   롬      SD 파일 → PSRAM (memMalloc) 에 통째로. 코어는 포인터로 바로 읽는다
 *   상태    코어 상태 (GBC 약 50 KB) · 카트 RAM (최대 32 KB) · 화면 (15000 B) 은 받은 자리 (빌린 Lua SRAM 몫) 에
 *   화면    160x144 4 단계 → 2 배 + 2x2 무늬 (흰 · 25 % · 50 % · 검정), 400x300 가운데 (40, 6)
 *   소리    minigb_apu 16 kHz 스테레오, 한 프레임 = AUDIO_SAMPLES_TOTAL
 *   저장    카트 RAM ↔ 롬 옆 <이름>.sav (바뀌었을 때만 storageSave)
 *   상태    멈춤 메뉴 「상태 저장 · 불러오기」 ↔ 롬 옆 <이름>.st1 (코어 상태 통째 + 카트 RAM, 칸 하나)
 */

#define GB_SCR_X        40
#define GB_SCR_Y        6
#define GB_FPS_X1000    59727                            // 4194304 / 70224

typedef struct
{
  char     title[17];
  bool     is_cgb;                                       // 컬러로 돈다
  uint32_t rom_size;
  uint32_t save_size;                                    // 카트 RAM (0 = 없음)
  uint32_t state_size;                                   // 코어 상태
  uint32_t mem_used;                                     // 받은 자리에서 쓴 것
  uint32_t load_ms;                                      // 롬 읽기
} gb_game_info_t;

typedef struct
{
  bool     exists;                                       // <이름>.st1 이 있다
  bool     usable;                                       // 이 롬 · 이 코어 배치의 것 (롬 해시는 불러올 때 본다)
  uint32_t size;
  uint8_t  year, month, day, hour, min, sec;             // 저장한 시각 (year 0 = 모름, 2000 + year)
} gb_state_info_t;


bool           gbGameOpen(const char *path, bool can_save, void *p_mem, uint32_t mem_size, char *err, uint32_t err_len);   // can_save = false: 표지 찍기 (저장을 읽기만)
void           gbGameClose(void);                        // 저장을 쓰고 롬을 돌려준다
bool           gbGameIsOpen(void);
void           gbGameSetKeys(uint32_t btn_mask);         // BTN_* 비트 (inputGet)
uint32_t       gbGameFrame(bool draw);                   // 한 프레임, 걸린 us
uint32_t       gbGameAudio(const int16_t **pp);          // 방금 프레임의 소리 (스테레오 표본 수)
const uint8_t *gbGameFb(void);                           // 400x300 1 비트 (1 = 검정)
bool           gbGameSaveFlush(void);                    // 바뀌었으면 쓴다. 쓴 게 없거나 성공 = true
void           gbGameGetInfo(gb_game_info_t *p);
void           gbGameSavePath(const char *rom_path, char *out, uint32_t n);
void           gbGameStatePath(const char *rom_path, char *out, uint32_t n);
bool           gbGameStateSave(char *err, uint32_t n);   // 프레임 사이에서 (게임 스레드)
bool           gbGameStateLoad(char *err, uint32_t n);   // err: no state · bad file · other game · old core · bad size · broken
bool           gbGameStateInfo(gb_state_info_t *p);      // 머리만 읽는다
uint32_t       gbGameStateSize(void);
void           gbGameSetOption(const char *p_opt);        // 코어 시험 옵션: idle · noidle (대기 루프 건너뛰기) · single · dual
void           gbGameSetCgbThr(const uint8_t thr[4]);    // GBC 밝기 (0 ~ 255) → 5 단계 경계, 내림차순
void           gbGameGetCgbThr(uint8_t thr[4]);
bool           gbGameCgbPal(uint8_t luma[64], uint16_t rgb[64]);   // 컬러로 돌 때만
void           gbGameCover(uint8_t *dst, int dst_stride);   // 화면 → 200x150 (2x2 에 검정 2 개 이상 = 검정, 무늬 회색이 뭉개지지 않게)


#ifdef __cplusplus
}
#endif

#endif
