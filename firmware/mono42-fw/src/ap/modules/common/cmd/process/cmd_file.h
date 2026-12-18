#ifndef CMD_FILE_H_
#define CMD_FILE_H_

/*
 * cmd_file — 파일 · 게임 관리 명령 0x0200 ~ 0x02FF (61, docs/61-file-transfer.md)
 *
 *   SD 파일: LS · CRC · PUT (PSRAM 에 모았다가 END 에서 crc 가 맞으면 storageSave — 원자적) · GET · RM · MKDIR
 *   게임:    GAME_LIST · GAME_RM (내장은 막는다) · GAME_SCAN
 *   저장:    SAVE_GET · SAVE_PUT · SAVE_DEL (내장 = lfs, 머리를 떼고 · 붙인다. SD = save.m42)
 *
 * 도는 게임의 폴더 · 저장은 바꾸지 않는다 (ERR_FILE_GAME_RUNNING).
 * /games 아래를 바꾸면 1 초 조용해진 뒤 목록을 다시 읽는다 → 바뀌었으면 DEV_EVENT LIST_CHANGED.
 */
#include "ap_def.h"
#include "cmd.h"


#define FILE_CMD_LS             0x0200
#define FILE_CMD_CRC            0x0201
#define FILE_CMD_PUT_BEGIN      0x0202
#define FILE_CMD_PUT_DATA       0x0203
#define FILE_CMD_PUT_END        0x0204
#define FILE_CMD_PUT_ABORT      0x0205
#define FILE_CMD_GET_BEGIN      0x0206
#define FILE_CMD_GET_DATA       0x0207
#define FILE_CMD_RM             0x0208
#define FILE_CMD_MKDIR          0x0209

#define FILE_CMD_GAME_LIST      0x0210
#define FILE_CMD_GAME_RM        0x0211
#define FILE_CMD_GAME_SCAN      0x0212

#define FILE_CMD_SAVE_GET       0x0218
#define FILE_CMD_SAVE_PUT       0x0219
#define FILE_CMD_SAVE_DEL       0x021A

// 오류 (ERR 칸). 공용 err_code.h 는 0x0055 까지 — 이 보드 것은 0x0060 대역에 둔다
#define ERR_FILE_NO_SD          0x0060
#define ERR_FILE_NOT_FOUND      0x0061
#define ERR_FILE_EXISTS         0x0062
#define ERR_FILE_NO_SPACE       0x0063
#define ERR_FILE_BUILTIN        0x0064            // 내장 게임은 지울 수 없다 (저장만)
#define ERR_FILE_GAME_RUNNING   0x0065
#define ERR_FILE_CRC            0x0066
#define ERR_FILE_IO             0x0067            // FatFs · lfs 실패
#define ERR_FILE_BAD_ARG        0x0068            // 경로 · 길이 · 차례 (offset)
#define ERR_FILE_NO_MEM         0x0069
#define ERR_FILE_NOT_EMPTY      0x006A            // 폴더가 비지 않았다 (RM 에 recursive 없이)
#define ERR_FILE_NO_SESSION     0x006B            // PUT · GET 을 BEGIN 없이 (또는 시간이 지나 버렸다)

#define FILE_PUT_MAX            (4 * 1024 * 1024)
#define FILE_IDLE_MS            10000             // PUT · GET 이 이만큼 조용하면 버린다


void cmdFileInit(void);
bool cmdFileProcess(cmd_t *p_cmd);            // 0x02xx 이면 처리하고 true
void cmdFileUpdate(void);                     // cmd 스레드가 매 바퀴: 버리기 · 다시 읽기
void cmdFileCliInfo(void);                    // dev file

#endif
