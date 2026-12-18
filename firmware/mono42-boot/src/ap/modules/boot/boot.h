#ifndef BOOT_H_
#define BOOT_H_

#include "ap_def.h"


/*
 * boot — 부트로더 본체 (41~)
 *
 * 41: 화면 · CLI. 42: 앱 TAG 검사 → 점프. 43: CDC 1 다운로드.
 *
 * 앱 자리 (MONO42_FLASH_APP_OFS) 처음 4 KB 에 TAG, 그 뒤가 이미지 (tools/mkapp.py 가 만든다).
 * ★ mono42-fw/tools/mkapp.py 와 같은 배치여야 한다.
 */
#define BOOT_TAG_MAGIC      0x5032344D                  // "M42P"
#define BOOT_TAG_FMT        1
#define BOOT_TAG_SIZE       0x1000                      // TAG 섹터
#define BOOT_APP_TAG_ADDR   (XIP_BASE + MONO42_FLASH_APP_OFS)
#define BOOT_APP_IMG_ADDR   (BOOT_APP_TAG_ADDR + BOOT_TAG_SIZE)
#define BOOT_APP_IMG_MAX    (MONO42_FLASH_SLOT_OFS - MONO42_FLASH_APP_OFS - BOOT_TAG_SIZE)

typedef struct
{
  uint32_t magic;
  uint32_t fmt;
  uint32_t addr;                                        // 이미지 XIP 주소 = 점프할 벡터 표
  uint32_t size;
  uint32_t crc;                                         // 이미지 CRC32 (zlib)
  char     ver[32];
  uint32_t tag_crc;                                     // 위 52 B 의 CRC32
} app_tag_t;

typedef enum
{
  BOOT_JUMP,                                            // 앱으로 넘어간다 (화면에 나오지 않는다)
  BOOT_STAY_NO_APP,                                     // TAG 가 없다 (지운 상태 · 옛 이미지)
  BOOT_STAY_BAD_TAG,                                    // TAG 가 깨졌다 · 범위 밖
  BOOT_STAY_BAD_CRC,                                    // 이미지 CRC 가 다르다
  BOOT_STAY_BAD_VECTOR,                                 // 벡터 표 (스택 · 리셋 주소) 가 이상하다
  BOOT_STAY_KEY,                                        // SELECT 를 누른 채 켰다
  BOOT_STAY_REQ,                                        // 앱이 `reset boot` 로 요청했다
} boot_result_t;


void          bootUp(void);                             // main() 처음 — 머물 까닭이 없으면 돌아오지 않는다
boot_result_t bootGetResult(void);                      // 부팅 때 머문 까닭
boot_result_t bootCheckApp(void);                       // 지금 앱을 다시 본다 (TAG · CRC · 벡터 표)
const char   *bootResultStr(boot_result_t result);
uint32_t      bootCrc32(const uint8_t *p_data, uint32_t length);   // CRC32 (zlib)

/*
 * 진행 표시 (46) — cmd (process/cmd_boot.c) 가 상태만 남기고, 그리기는 boot 모듈 update 가 한다 (100 ms 마다 · 바뀔 때만).
 * cmd 처리 안에서 그리면 그동안 USB 가 멈춘다 (weact-h750-boot ui.c 와 같은 나눔).
 * offset · len 은 대상 영역 안의 오프셋 (FW 는 TAG 섹터가 0).
 */
#define BOOT_PROG_BLK_SIZE  0x10000                     // 블록 지도 한 칸 = 64 KB (download.py 의 비교 단위)
#define BOOT_PROG_BLK_MAX   48                          // FW 2944 KB = 46 칸

void bootProgBegin(uint8_t target, uint32_t size);      // FW_BEGIN
void bootProgErase(uint32_t offset, uint32_t len);      // FW_ERASE 가 끝났다
void bootProgWrite(uint32_t offset, uint32_t len);      // FW_WRITE 가 끝났다
void bootProgEnd(bool ok, const char *msg);             // FW_END (msg = 결과 · 실패 원인)
void bootProgFail(const char *msg);                     // 도중 실패 (지우기 · 쓰기)


#endif
