#include "cmd_game.h"
#include "cmd_dev.h"
#include "cmd_file.h"
#include "mem.h"
#include "ui/app/game/game.h"
#include "service/input/input.h"
#include "lcd/st7305.h"
#include <string.h>
#include <stdio.h>


#ifdef _USE_HW_CMD

static uint8_t *shot_buf    = NULL;           // PSRAM 15000 B, offset 0 에서 다시 찍는다
static uint32_t shot_cnt    = 0;
static uint32_t shot_us     = 0;
static uint16_t stat_ms     = 0;              // 0 = 통계 이벤트 끔
static uint32_t stat_pre_ms = 0;
static uint32_t log_events  = 0;
static uint32_t log_bytes   = 0;
static uint32_t stat_events = 0;
static char     log_buf[CMD_MAX_DATA_LENGTH - 8];




void cmdGameInit(void)
{
}

static void statMake(game_stat_wire_t *w)
{
  game_stat_t st;

  gameGetStat(&st);
  memset(w, 0, sizeof(*w));
  w->state    = (uint8_t)st.state;
  w->hold     = (uint8_t)inputGetHold();
  w->fps_x10  = st.run_ms ? (uint16_t)((uint64_t)st.frames * 10000 / st.run_ms) : 0;
  snprintf(w->id, sizeof(w->id), "%s", st.id);
  w->frames   = st.frames;
  w->run_ms   = st.run_ms;
  w->avg_us   = st.avg_us;
  w->max_us   = st.max_us;
  w->late     = st.late;
  w->heap_kb  = (uint16_t)st.heap_kb;
  w->sram_kb  = (uint16_t)st.sram_kb;
  w->psram_kb = (uint16_t)st.psram_kb;
  w->log_drop = (uint16_t)gameLogDropped();
  w->snd_under = st.snd_under;
}

// RUN: [id] — 다른 게임이 돌면 GAME_RUNNING (먼저 STOP)
static void gameRunCmd(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  char          id[64];
  uint32_t      l = 0;
  int           i;

  while (l < pkt->length && l < sizeof(id) - 1 && pkt->data[l] != 0)
  {
    id[l] = (char)pkt->data[l];
    l++;
  }
  id[l] = 0;
  if (l == 0)
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (gameIsRunning())
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_GAME_RUNNING, NULL, 0);
  gameListLock();
  i = gameFind(id);
  gameListUnlock();
  if (i < 0)
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_NOT_FOUND, NULL, 0);
  cmdSendResp(p_cmd, pkt->cmd, gameRun(i) ? CMD_OK : ERR_FILE_GAME_RUNNING, NULL, 0);
}

// SHOT: [offset u16][len u16] → [total u16][offset u16] + data. offset 0 이면 새로 찍는다
static void gameShot(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  static uint8_t resp[CMD_MAX_DATA_LENGTH];
  uint32_t      off, len;

  if (pkt->length < 4)
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_BAD_ARG, NULL, 0);
  off = (uint32_t)pkt->data[0] | ((uint32_t)pkt->data[1] << 8);
  len = (uint32_t)pkt->data[2] | ((uint32_t)pkt->data[3] << 8);
  if (shot_buf == NULL && (shot_buf = memMalloc(GAME_SHOT_BYTES)) == NULL)
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_NO_MEM, NULL, 0);
  if (off == 0)
  {
    uint32_t t0 = micros();
    if (!st7305Snapshot(shot_buf))
      return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_IO, NULL, 0);
    shot_us = micros() - t0;
    shot_cnt++;
  }
  if (off > GAME_SHOT_BYTES)
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_BAD_ARG, NULL, 0);
  len = constrain(len, 0, sizeof(resp) - 4);
  len = constrain(len, 0, GAME_SHOT_BYTES - off);
  resp[0] = (uint8_t)(GAME_SHOT_BYTES & 0xFF);
  resp[1] = (uint8_t)(GAME_SHOT_BYTES >> 8);
  resp[2] = (uint8_t)(off & 0xFF);
  resp[3] = (uint8_t)(off >> 8);
  memcpy(&resp[4], &shot_buf[off], len);
  cmdSendResp(p_cmd, pkt->cmd, CMD_OK, resp, 4 + len);
}

// KEY: [mask u8][ms u16] — ms > 0: 그만큼 눌렀다 뗀다, ms = 0: 뗄 때까지 누르고 있기 (mask 0 = 모두 뗌)
// 비트 = 버튼 순서 up down left right a b start select (m42_btn_set 과 같다)
static void gameKey(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  uint8_t       mask;
  uint16_t      ms;

  if (pkt->length < 3)
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_BAD_ARG, NULL, 0);
  mask = pkt->data[0];
  ms   = (uint16_t)(pkt->data[1] | (pkt->data[2] << 8));
  if (ms > 0)
    inputKey(mask, ms);
  else
    inputHold(mask);
  cmdSendResp(p_cmd, pkt->cmd, CMD_OK, NULL, 0);
}

bool cmdGameProcess(cmd_t *p_cmd)
{
  switch (p_cmd->packet.cmd)
  {
    case GAME_CMD_RUN:
      gameRunCmd(p_cmd);
      break;

    case GAME_CMD_STOP:
      if (gameIsRunning())
        gameStop();                                 // 끝날 때까지 (최대 3 초)
      cmdSendResp(p_cmd, GAME_CMD_STOP, gameIsRunning() ? ERR_FILE_GAME_RUNNING : CMD_OK, NULL, 0);
      break;

    case GAME_CMD_SHOT:
      gameShot(p_cmd);
      break;

    case GAME_CMD_KEY:
      gameKey(p_cmd);
      break;

    case GAME_CMD_STAT:
    {
      game_stat_wire_t w;
      statMake(&w);
      cmdSendResp(p_cmd, GAME_CMD_STAT, CMD_OK, (uint8_t *)&w, sizeof(w));
      break;
    }

    case GAME_CMD_STAT_EVENT:                       // [period_ms u16] 0 = 끔
      if (p_cmd->packet.length < 2)
      {
        cmdSendResp(p_cmd, GAME_CMD_STAT_EVENT, ERR_FILE_BAD_ARG, NULL, 0);
        break;
      }
      stat_ms = (uint16_t)(p_cmd->packet.data[0] | (p_cmd->packet.data[1] << 8));
      if (stat_ms > 0 && stat_ms < GAME_STAT_EVENT_MIN_MS)
        stat_ms = GAME_STAT_EVENT_MIN_MS;
      cmdSendResp(p_cmd, GAME_CMD_STAT_EVENT, CMD_OK, NULL, 0);
      break;

    case GAME_CMD_TOUCH:                            // [mode u8][x i16][y i16][ms u16]
    case GAME_CMD_TILT:                             // [mode u8][x i16][y i16][z i16][ms u16]
    {
      cmd_packet_t *pkt  = &p_cmd->packet;
      bool          tilt = pkt->cmd == GAME_CMD_TILT;
      int16_t       v[3] = {0, 0, 0};
      uint16_t      ms;
      uint32_t      need = tilt ? 9 : 7;

      if (pkt->length < need)
      {
        cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_BAD_ARG, NULL, 0);
        break;
      }
      memcpy(v, &pkt->data[1], tilt ? 6 : 4);
      memcpy(&ms, &pkt->data[need - 2], 2);
      if (pkt->data[0] == 0)
        gameInjectRelease(!tilt, tilt);
      else if (tilt)
        gameInjectTilt(v[0], v[1], v[2], ms);
      else
        gameInjectTouch(true, v[0], v[1], ms);
      cmdSendResp(p_cmd, pkt->cmd, CMD_OK, NULL, 0);
      break;
    }

    default:
      if (p_cmd->packet.cmd >= 0x0300 && p_cmd->packet.cmd <= 0x03FF)
      {
        cmdSendResp(p_cmd, p_cmd->packet.cmd, ERR_CMD_NO_CMD, NULL, 0);
        return true;
      }
      return false;
  }
  return true;
}

// 로그: 붙은 PC 가 없으면 버린다 (게임 스레드 고리가 차지 않게)
void cmdGameLogFlush(cmd_t *p_cmd)
{
  bool     host = cmdDevIsHostAlive();
  uint32_t n;

  while ((n = gameLogRead(log_buf, sizeof(log_buf))) > 0)
  {
    if (!host)
      continue;
    cmdDevEvent(p_cmd, DEV_EVT_GAME_LOG, log_buf, n);
    log_events++;
    log_bytes += n;
  }
}

void cmdGameUpdate(cmd_t *p_cmd)
{
  bool host = cmdDevIsHostAlive();

  cmdGameLogFlush(p_cmd);

  if (stat_ms == 0 || !host)
    return;
  if (millis() - stat_pre_ms < stat_ms)
    return;
  stat_pre_ms = millis();
  if (!gameIsRunning())
    return;

  game_stat_wire_t w;
  statMake(&w);
  cmdDevEvent(p_cmd, DEV_EVT_GAME_STAT, &w, sizeof(w));
  stat_events++;
}

void cmdGameCliInfo(void)
{
  game_stat_wire_t w;

  statMake(&w);
  cliPrintf("state    : %d '%s', %d frames, %d.%d fps, avg %d us, max %d us, late %d\n", w.state, w.id,
            (int)w.frames, w.fps_x10 / 10, w.fps_x10 % 10, (int)w.avg_us, (int)w.max_us, (int)w.late);
  cliPrintf("heap     : %d KB (sram %d, psram %d), snd under %d, hold 0x%02X\n", w.heap_kb, w.sram_kb, w.psram_kb,
            (int)w.snd_under, w.hold);
  cliPrintf("shot     : %d, last %d us\n", (int)shot_cnt, (int)shot_us);
  cliPrintf("log      : %d events, %d B, dropped %d lines\n", (int)log_events, (int)log_bytes, (int)gameLogDropped());
  cliPrintf("stat evt : every %d ms, %d sent\n", stat_ms, (int)stat_events);
}

#endif
