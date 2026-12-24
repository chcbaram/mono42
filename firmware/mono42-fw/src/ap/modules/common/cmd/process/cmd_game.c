#include "cmd_game.h"
#include "cmd_dev.h"
#include "cmd_file.h"
#include "mem.h"
#include "ui/app/game/game.h"
#include "service/input/input.h"
#include "lcd/st7305.h"
#include "cdc.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>


#define RUN_SCAN_WAIT_MS  5000                // RUN 이 목록 다시 읽기를 기다리는 최대 시간 (64)


#ifdef _USE_HW_CMD

static uint8_t *shot_buf    = NULL;           // PSRAM 15000 B, offset 0 에서 다시 찍는다
static uint32_t shot_cnt    = 0;
static uint32_t shot_us     = 0;
static uint16_t stat_ms     = 0;              // 0 = 통계 이벤트 끔
static uint32_t stat_pre_ms = 0;
static uint32_t log_events  = 0;
static uint32_t log_bytes   = 0;
static uint32_t stat_events = 0;
static char     log_buf[CMD_MAX_DATA_LENGTH - 8] PSRAM_BSS;   // 정적 SRAM 은 Lua 몫 (55)
static uint16_t in_ms       = 0;              // 0 = 입력 이벤트 끔
static uint8_t  in_flags    = 0;              // b0 GRAB · b1 바뀔 때만
static uint32_t in_pre_ms   = 0;
static uint32_t in_start_ms = 0;              // 켠 때 — 그 뒤 GAME_INPUT_GRACE_MS 는 PING 을 기다린다
static uint32_t in_keep_ms  = 0;
static uint16_t in_seq      = 0;
static uint32_t in_events   = 0;
static uint32_t in_read_us  = 0;              // 마지막 읽기 시간
static input_wire_t in_last;                  // 마지막으로 보낸 것
static uint8_t *mir_cur     = NULL;           // 그리는 쪽이 복사하는 자리 (15000 B)
static uint8_t *mir_rd      = NULL;           // mir_cur 를 읽는 주소 (PSRAM 이면 캐시를 거치지 않는 주소)
typedef struct
{
  uint32_t hash[ST7305_HEIGHT];               // 보낸 줄의 해시 (줄을 보낼 때마다 갱신)
  uint32_t hnew[ST7305_HEIGHT];
  uint8_t  rows[20 * GAME_MIRROR_ROW_BYTES];   // 캐시 없이 읽은 줄
  uint8_t  buf[sizeof(mirror_head_t) + GAME_MIRROR_DATA_MAX + GAME_MIRROR_ROW_BYTES + 2];
} mirror_work_t;                              // 약 4.5 KB — 정적으로 두면 부팅 때 Lua SRAM 몫이 8 KB 준다. 켤 때 malloc

static mirror_work_t *mir_w = NULL;
static uint8_t  mir_mode    = 0;
static uint8_t  mir_fps_max = GAME_MIRROR_FPS_DEF;
static bool     mir_full    = false;          // 다음 프레임은 전체
static uint32_t mir_got     = 0;              // 마지막으로 본 복사 프레임 수
static uint32_t mir_pre_ms  = 0;
static uint32_t mir_start_ms = 0;
static uint16_t mir_frame   = 0;
static uint32_t mir_fps_ms  = 0;
static uint16_t mir_fps_cnt = 0;
static mirror_stat_t mir_st;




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

static void inputMake(input_wire_t *w)
{
  input_dev_t d;
  uint32_t    t0 = micros();

  inputReadDevice(&d);
  in_read_us = micros() - t0;
  memset(w, 0, sizeof(*w));
  w->seq     = ++in_seq;
  w->buttons = d.buttons;
  w->flags   = (d.touch_down ? INPUT_FLAG_TOUCH : 0) | (d.tilt_ok ? INPUT_FLAG_TILT_OK : 0) |
               (inputIsGrab() ? INPUT_FLAG_GRAB : 0);
  w->touch_x = d.touch_x;
  w->touch_y = d.touch_y;
  w->tilt_x  = d.tilt[0];
  w->tilt_y  = d.tilt[1];
  w->tilt_z  = d.tilt[2];
}

static bool inputChanged(const input_wire_t *a, const input_wire_t *b)
{
  return a->buttons != b->buttons || a->flags != b->flags || a->touch_x != b->touch_x || a->touch_y != b->touch_y ||
         abs(a->tilt_x - b->tilt_x) > GAME_INPUT_TILT_STEP || abs(a->tilt_y - b->tilt_y) > GAME_INPUT_TILT_STEP ||
         abs(a->tilt_z - b->tilt_z) > GAME_INPUT_TILT_STEP;
}

static void inputStop(void)
{
  in_ms    = 0;
  in_flags = 0;
  inputSetGrab(false);
}

static void mirrorStop(void)
{
  if (mir_mode == 0)
    return;
  st7305MirrorSet(NULL);
  mir_mode    = 0;
  mir_st.mode = 0;
  mir_st.fps  = 0;
}

static bool mirrorStart(uint8_t fps_max)
{
  if (mir_cur == NULL)
    mir_cur = memMalloc(ST7305_FB_SIZE);
  if (mir_w == NULL && (mir_w = malloc(sizeof(mirror_work_t))) == NULL)
    mir_w = memMalloc(sizeof(mirror_work_t));      // SRAM 이 모자라면 PSRAM
  if (mir_cur == NULL || mir_w == NULL)
    return false;
  if (mir_mode == 0)
  {
    uint32_t skip, us;

    st7305MirrorInfo(&skip, &us);
    memset(&mir_st, 0, sizeof(mir_st));
    mir_st.skips = skip;                            // 켠 뒤부터 센다 (아래에서 뺀다)
    memset(mir_cur, 0, ST7305_FB_SIZE);
    mir_got = st7305MirrorLock();                   // 지금 화면이 다시 그려지지 않을 수 있다 (런처는 바뀔 때만)
    st7305Snapshot(mir_cur);                        // → 보이는 그대로 (반전 포함) 를 한 장
    if (st7305GetInvert())
      for (uint32_t i = 0; i < ST7305_FB_SIZE; i++)
        mir_cur[i] ^= 0xFF;                         // 복사 자리는 반전 전 fb 형식
    mir_got--;                                      // 이 한 장을 보낼 프레임으로
    st7305MirrorUnlock();
    mir_rd = st7305MirrorSet(mir_cur);              // 캐시를 내보낸 뒤 캐시를 거치지 않는 주소로만 읽는다
  }
  mir_mode     = 1;
  mir_fps_max  = fps_max == 0 ? GAME_MIRROR_FPS_DEF : fps_max;
  mir_full     = true;
  mir_pre_ms   = millis() - 1000;
  mir_start_ms = millis();
  mir_st.mode    = 1;
  mir_st.max_fps = mir_fps_max;
  return true;
}

static uint32_t rowHash(const uint8_t *p)
{
  uint32_t h = 2166136261u;

  for (int i = 0; i < GAME_MIRROR_ROW_BYTES; i++)
    h = (h ^ p[i]) * 16777619u;
  return h;
}

// PackBits (st7305 `lcd shot` 과 같다). 줄마다 따로 줄여 이어 붙여도 이어서 풀린다. 최악 51 B
static uint32_t rowPack(const uint8_t *p_src, uint8_t inv, uint8_t *p_dst)
{
  uint32_t i = 0, n = 0, len = GAME_MIRROR_ROW_BYTES;

  while (i < len)
  {
    uint32_t run = 1;
    while (i + run < len && run < 129 && p_src[i + run] == p_src[i])
      run++;
    if (run >= 2)
    {
      p_dst[n++] = (uint8_t)(0x7E + run);
      p_dst[n++] = p_src[i] ^ inv;
      i += run;
    }
    else
    {
      uint32_t head = n++, cnt = 0;
      while (i < len && cnt < 128 && (i + 1 >= len || p_src[i] != p_src[i + 1]))
      {
        p_dst[n++] = p_src[i++] ^ inv;
        cnt++;
      }
      p_dst[head] = (uint8_t)(cnt - 1);
    }
  }
  return n;
}

// 바뀐 줄 (해시가 다른 줄) 을 줄여 모아 이벤트로. 잠근 동안 그리는 쪽은 복사를 건너뛴다.
// mir_rd 는 PSRAM 을 캐시 없이 읽는다 — 줄 20 개씩 SRAM 으로 옮겨 본다 (게임이 쓰는 XIP 캐시를 밀어내지 않게)
static void mirrorSend(cmd_t *p_cmd)
{
  uint8_t       *buf  = mir_w->buf;
  uint8_t       *rows = mir_w->rows;
  uint32_t      *mir_hash = mir_w->hash;
  uint32_t      *mir_hnew = mir_w->hnew;
  mirror_head_t *h    = (mirror_head_t *)buf;
  uint8_t        inv  = st7305GetInvert() ? 0xFF : 0x00;
  uint32_t       frames, t0 = millis();
  int            y = 0, last = -1;
  bool           ok = true;

  frames = st7305MirrorLock();
  if (frames == mir_got && !mir_full)
  {
    st7305MirrorUnlock();
    return;
  }
  mir_got = frames;

  for (int y0 = 0; y0 < ST7305_HEIGHT; y0 += 20)
  {
    int n = ST7305_HEIGHT - y0 < 20 ? ST7305_HEIGHT - y0 : 20;
    memcpy(rows, &mir_rd[y0 * GAME_MIRROR_ROW_BYTES], n * GAME_MIRROR_ROW_BYTES);
    for (int k = 0; k < n; k++)
    {
      mir_hnew[y0 + k] = rowHash(&rows[k * GAME_MIRROR_ROW_BYTES]);
      if (mir_full || mir_hnew[y0 + k] != mir_hash[y0 + k])
        last = y0 + k;
    }
  }
  if (last >= 0)
    mir_frame++;

  while (y <= last && ok)
  {
    uint32_t len = 0;
    int      n   = 0;

    while (y <= last && !mir_full && mir_hnew[y] == mir_hash[y])
      y++;
    // 이어진 바뀐 줄을 들어가는 만큼 (한 줄 최악 51 B)
    while (y + n <= last && n < GAME_MIRROR_ROWS_MAX && len + GAME_MIRROR_ROW_BYTES + 1 <= GAME_MIRROR_DATA_MAX &&
           (mir_full || mir_hnew[y + n] != mir_hash[y + n]))
    {
      memcpy(rows, &mir_rd[(y + n) * GAME_MIRROR_ROW_BYTES], GAME_MIRROR_ROW_BYTES);
      len += rowPack(rows, inv, &buf[sizeof(mirror_head_t) + len]);
      n++;
    }
    if (n == 0)
      break;
    h->frame = mir_frame;
    h->y     = (uint16_t)y;
    h->n     = (uint8_t)n;
    h->flags = (mir_full ? MIRROR_FLAG_FULL : 0) | (y + n > last ? MIRROR_FLAG_END : 0);

    uint32_t tc = millis();
    if (!cdcIsConnect(HW_CDC_CH_DATA))
    {
      ok = false;
      break;
    }
    len += sizeof(mirror_head_t);
    cmdDevEvent(p_cmd, DEV_EVT_MIRROR, buf, len);
    memcpy(&mir_hash[y], &mir_hnew[y], n * sizeof(uint32_t));
    mir_st.rows  += n;
    mir_st.bytes += len + 1;
    y += n;
    if (millis() - tc >= 50)                        // PC 가 받지 않는다 — 남은 줄은 다음 프레임에
      ok = false;
  }
  st7305MirrorUnlock();

  if (last < 0)
    return;
  if (ok && y > last)
  {
    mir_full = false;
    mir_st.frames++;
    mir_fps_cnt++;
  }
  else
  {
    mir_st.drops++;
  }
  mir_st.send_ms = (uint16_t)(millis() - t0);
}

static void mirrorUpdate(cmd_t *p_cmd, bool host)
{
  if (mir_mode == 0)
    return;
  if (!host && millis() - mir_start_ms < GAME_MIRROR_GRACE_MS)
    host = true;
  if (!host || !cdcIsConnect(HW_CDC_CH_DATA))
  {
    logPrintf("[OK] mirror off (%s)\n", host ? "port closed" : "no ping");
    mirrorStop();
    return;
  }
  if (millis() - mir_fps_ms >= 1000)
  {
    mir_st.fps  = mir_fps_cnt;
    mir_fps_cnt = 0;
    mir_fps_ms  = millis();
  }
  if (millis() - mir_pre_ms < 1000 / mir_fps_max)
    return;
  uint32_t pre = mir_st.frames + mir_st.drops;
  mirrorSend(p_cmd);
  if (mir_st.frames + mir_st.drops != pre)
    mir_pre_ms = millis();
}

static void mirrorStat(mirror_stat_t *p)
{
  uint32_t skip, us;

  st7305MirrorInfo(&skip, &us);
  *p         = mir_st;
  p->skips   = skip - mir_st.skips;
  p->copy_us = (uint16_t)us;
}

// RUN: [id][0][where u8 (있으면)] — 다른 게임이 돌면 GAME_RUNNING (먼저 STOP). where: 0 내장 · 1 SD · 2 플래시 · 3 RAM
static void gameRunCmd(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  char          id[64];
  uint32_t      l = 0;
  int           i;
  game_where_t  where = GAME_WHERE_ANY;

  while (l < pkt->length && l < sizeof(id) - 1 && pkt->data[l] != 0)
  {
    id[l] = (char)pkt->data[l];
    l++;
  }
  id[l] = 0;
  if (pkt->length > l + 1)                          // [id][0][where u8] — where 는 있으면 (64). RAM 은 id 가 비어도 된다
    where = (game_where_t)pkt->data[l + 1];
  if (l == 0 && where != GAME_RAM)
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (gameIsRunning())
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_GAME_RUNNING, NULL, 0);
  for (uint32_t t0 = millis(); gameRescanBusy() && millis() - t0 < RUN_SCAN_WAIT_MS;)
    delay(5);                                       // 설치 확정 바로 뒤 — 새 목록을 기다린다 (64)
  gameListLock();
  i = gameFindWhere(id, where);
  gameListUnlock();
  if (i < 0)
    return (void)cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_NOT_FOUND, NULL, 0);
  cmdSendResp(p_cmd, pkt->cmd, gameRun(i) ? CMD_OK : ERR_FILE_GAME_RUNNING, NULL, 0);
}

// SHOT: [offset u16][len u16] → [total u16][offset u16] + data. offset 0 이면 새로 찍는다
static void gameShot(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  static uint8_t resp[CMD_MAX_DATA_LENGTH] PSRAM_BSS;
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

    case GAME_CMD_MIRROR:                           // [mode u8][max_fps u8]
    {
      cmd_packet_t *pkt = &p_cmd->packet;
      uint8_t       err = CMD_OK;

      if (pkt->length < 1)
        err = ERR_FILE_BAD_ARG;
      else if (pkt->data[0] == 0)
        mirrorStop();
      else if (!mirrorStart(pkt->length >= 2 ? pkt->data[1] : 0))
        err = ERR_FILE_NO_MEM;
      cmdSendResp(p_cmd, pkt->cmd, err, NULL, 0);
      break;
    }

    case GAME_CMD_MIRROR_STAT:                      // → mirror_stat
    {
      mirror_stat_t st;
      mirrorStat(&st);
      cmdSendResp(p_cmd, p_cmd->packet.cmd, CMD_OK, (uint8_t *)&st, sizeof(st));
      break;
    }

    case GAME_CMD_INPUT:                            // → input_wire
    {
      input_wire_t w;
      inputMake(&w);
      cmdSendResp(p_cmd, p_cmd->packet.cmd, CMD_OK, (uint8_t *)&w, sizeof(w));
      break;
    }

    case GAME_CMD_INPUT_EVENT:                      // [period_ms u16][flags u8]
    {
      cmd_packet_t *pkt = &p_cmd->packet;
      uint16_t      ms  = 0;

      if (pkt->length < 2)
      {
        cmdSendResp(p_cmd, pkt->cmd, ERR_FILE_BAD_ARG, NULL, 0);
        break;
      }
      memcpy(&ms, &pkt->data[0], 2);
      if (ms == 0)
      {
        inputStop();
      }
      else
      {
        in_ms     = ms < GAME_INPUT_EVENT_MIN_MS ? GAME_INPUT_EVENT_MIN_MS : ms;
        in_flags  = pkt->length >= 3 ? pkt->data[2] : 0;
        in_pre_ms = millis() - in_ms;               // 바로 한 번
        in_start_ms = millis();
        in_keep_ms = 0;
        memset(&in_last, 0xFF, sizeof(in_last));     // 바뀔 때만이어도 처음 것은 보낸다
        inputSetGrab((in_flags & 1) != 0);
      }
      cmdSendResp(p_cmd, pkt->cmd, CMD_OK, NULL, 0);
      break;
    }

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

static void inputUpdate(cmd_t *p_cmd, bool host)
{
  input_wire_t w;

  if (in_ms == 0)                                  // 패킷으로 켠 것만 맡는다 (CLI `input grab` 은 그대로 둔다)
    return;
  if (!host && millis() - in_start_ms < GAME_INPUT_GRACE_MS)
    host = true;                                   // 켠 바로 뒤 — 첫 PING 을 기다린다
  if (!host || !cdcIsConnect(HW_CDC_CH_DATA))      // PING 3 초 끊김 · 포트 닫힘 → 풀린다
  {
    logPrintf("[OK] input event off (%s)\n", host ? "port closed" : "no ping");
    inputStop();
    return;
  }
  if (millis() - in_pre_ms < in_ms)
    return;
  in_pre_ms = millis();
  inputMake(&w);
  if ((in_flags & 2) && !inputChanged(&w, &in_last) && millis() - in_keep_ms < GAME_INPUT_KEEP_MS)
    return;
  cmdDevEvent(p_cmd, DEV_EVT_INPUT, &w, sizeof(w));
  in_last    = w;
  in_keep_ms = millis();
  in_events++;
}

void cmdGameUpdate(cmd_t *p_cmd)
{
  bool host = cmdDevIsHostAlive();

  cmdGameLogFlush(p_cmd);
  inputUpdate(p_cmd, host);
  mirrorUpdate(p_cmd, host);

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
  {
    mirror_stat_t m;
    mirrorStat(&m);
    cliPrintf("mirror   : %s, max %d fps, %d fps, %d frames, %d rows, %d KB, drop %d, skip %d, copy %d us, send %d ms\n",
              m.mode ? "on" : "off", m.max_fps, m.fps, (int)m.frames, (int)m.rows, (int)(m.bytes / 1024), (int)m.drops,
              (int)m.skips, m.copy_us, m.send_ms);
  }
  cliPrintf("input    : every %d ms%s, grab %s, %d events, seq %d, read %d us\n", in_ms, (in_flags & 2) ? " (changes)" : "",
            inputIsGrab() ? "on" : "off", (int)in_events, in_seq, (int)in_read_us);
}

#endif
