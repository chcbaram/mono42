#ifndef BOOT_CMD_H_
#define BOOT_CMD_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "def.h"


/*
 * 부트 · 업데이트 cmd 셋 (MONO42 43). 부트로더 (mono42-boot) 와 앱 (mono42-fw) 이 같은 파일을 쓴다.
 * 두 프로젝트에 같은 파일을 둔다 (독립 프로젝트, 41). 고치면 둘 다 고친다.
 * xiao-stm32c5 boot_cmd.h 를 가져왔다 — 명령 번호 · 응답 구조는 같고, MONO42 에서 더한 것은 ★ (사용자 확인 2026-12-18).
 *
 *   명령          부트로더                                         앱
 *   INFO          mode BOOT                                        mode APP
 *   VERSION       앱 TAG 판정 · 크기 · CRC · 버전                   같다
 *   FW_BEGIN      [size][target] 대상 자리를 정한다. FW 면 TAG 섹터를 먼저 지운다   —
 *   FW_ERASE      ★ [offset][len] 이 있으면 그 범위만 (64 KB 블록 지우기), 없으면 size 전체   —
 *   FW_WRITE      [offset][data] offset 은 256 B (페이지) 단위, 조각은 HW_CMD_MAX_DATA_LENGTH - 4 까지   —
 *   FW_READ       [offset][len][target]                            —
 *   FW_END        다시 판정해 [size][crc] (FW: TAG 는 PC 가 맨 마지막에 쓴다)   —
 *   FW_CRC        ★ [offset][len][target] → [crc] CRC32 (zlib). PC 가 블록마다 견줘 바뀐 곳만 쓴다   —
 *   FW_UPDATE     앱으로 (리셋)                                    부트 요청을 남기고 리셋 → 부트로더에 머문다
 *   FW_JUMP       앱으로 (리셋)                                    —
 *   RESET         리셋                                             리셋
 */
#define BOOT_CMD_INFO             0x0000
#define BOOT_CMD_VERSION          0x0001
#define BOOT_CMD_FW_BEGIN         0x0002    // [size:4] [target:1]
#define BOOT_CMD_FW_ERASE         0x0003    // ★ [offset:4] [len:4] (없으면 size 전체)
#define BOOT_CMD_FW_WRITE         0x0004    // [offset:4] [data]
#define BOOT_CMD_FW_READ          0x0005    // [offset:4] [len:4] [target:1]
#define BOOT_CMD_FW_END           0x0006    // -> [size:4] [crc:4]
#define BOOT_CMD_FW_VERIFY        0x0007
#define BOOT_CMD_FW_UPDATE        0x0008
#define BOOT_CMD_FW_JUMP          0x0009
#define BOOT_CMD_FW_CRC           0x000A    // ★ [offset:4] [len:4] [target:1] -> [crc:4]
#define BOOT_CMD_BAUD             0x0020    // USB CDC 라 쓰지 않는다 (WRONG_CMD)
#define BOOT_CMD_RESET            0x0021

#define BOOT_TARGET_FW            0         // 앱 (TAG 섹터 + 이미지)
#define BOOT_TARGET_BOOT          1         // 읽기만. 부트로더는 UF2 로만 고친다
#define BOOT_TARGET_DATA          2         // 없음
#define BOOT_TARGET_ASSET         3         // ★ 자산 영역 (글꼴, M42A)

#define BOOT_CMD_VER              1



/*
 * INFO 응답. 앞 104 바이트는 FRDM · weact 와 같다. cmd_ver 부터가 확장이다.
 * MONO42: data_addr · data_size = 자산 영역, family_id = UF2 absolute 가족.
 */
typedef struct
{
  uint32_t magic;
  uint32_t mode;              // HW_DEV_MODE_BOOT / HW_DEV_MODE_APP
  uint32_t boot_addr;         // 부트로더
  uint32_t boot_size;
  uint32_t firm_addr;         // TAG 시작
  uint32_t firm_vec_addr;     // 앱 벡터 시작
  uint32_t firm_size;         // TAG + 앱 영역
  uint32_t tag_size;
  uint32_t max_fw_size;       // 앱 최대
  uint32_t family_id;         // UF2 family
  char     name[32];
  char     version[32];

  uint32_t cmd_ver;           // 여기부터 확장
  uint32_t boot2_addr;        // 없음 : 0
  uint32_t data_addr;         // MONO42 : 자산 영역
  uint32_t data_size;
  uint32_t baud;              // USB CDC : 0
} __attribute__((packed)) boot_info_t;

typedef struct
{
  uint8_t  img_type;          // BootImgType_t
  uint8_t  rsv[3];
  uint32_t fw_size;
  uint32_t fw_crc;
  char     name[32];
  char     version[32];
} __attribute__((packed)) boot_version_t;


#ifdef __cplusplus
}
#endif

#endif
