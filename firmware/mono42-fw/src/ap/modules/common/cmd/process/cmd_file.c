#include "cmd_file.h"
#include "cdc.h"
#include "mem.h"
#include "ui/app/game/game.h"
#include "service/storage/storage.h"
#include "ff.h"
#include "ui/app/game/gb/gb_game.h"
#include <string.h>
#include <stdio.h>


#ifdef _USE_HW_CMD

#define GAMES_DIR         "/games"
#define ROMS_DIR          "/roms"
#define RESCAN_QUIET_MS   1000                // /games 를 바꾼 뒤 이만큼 조용하면 목록을 다시 읽는다
#define CRC_CHUNK         4096


typedef struct
{
  bool     is_open;
  char     path[STORAGE_PATH_MAX];
  uint8_t *buf;                               // PSRAM
  uint32_t size;
  uint32_t crc;                               // PUT: PC 가 말한 것, GET: 기기가 센 것
  uint32_t got;                               // PUT: 받은 양
  uint32_t last_ms;
  uint32_t t0;
} xfer_t;

static xfer_t   put;
static xfer_t   get;
static uint8_t *save_buf    = NULL;           // SAVE_PUT 을 모은다 (PSRAM, GAME_SAVE_MAX)
static uint32_t save_got    = 0;
static uint32_t save_total  = 0;
static char     save_id[64];

static bool     rescan_req  = false;
static uint32_t rescan_ms   = 0;
static bool     pre_dtr     = false;

// 확인용 (dev file)
static uint32_t put_cnt = 0, put_bytes = 0, put_ms = 0;
static uint32_t get_cnt = 0, get_bytes = 0;
static uint32_t drop_cnt = 0, rescan_cnt = 0;
static uint16_t last_err = 0;
static uint16_t last_err_cmd = 0;

static FIL      fil;                           // cmd 스레드만
static FILINFO  fi;
static uint32_t crc_tbl[256];

static uint8_t  resp[CMD_MAX_DATA_LENGTH];

// 큰 구조체는 cmd 스레드 스택 (3 KB, RTOS 힙이 빠듯하다) 에 올리지 않는다 — cmd 스레드만 쓴다
static game_item_t   g_item;                   // GAME_LIST · GAME_RM
static game_item_t   g_run_item;               // runningDir
static game_status_t g_st;




static void crcInit(void)
{
  for (uint32_t i = 0; i < 256; i++)
  {
    uint32_t c = i;
    for (int k = 0; k < 8; k++)
      c = (c >> 1) ^ (0xEDB88320 & (0 - (c & 1)));
    crc_tbl[i] = c;
  }
}

// zlib crc32 이어 세기 (처음 crc = 0)
static uint32_t crcUpdate(uint32_t crc, const uint8_t *p, uint32_t len)
{
  crc = ~crc;
  while (len--)
    crc = crc_tbl[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

void cmdFileInit(void)
{
  crcInit();
}

static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void     wr16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void     wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

// DATA[off..] 의 글자 (0 으로 끝나거나 DATA 끝까지) → out. 너무 길면 false
static bool argStr(const cmd_packet_t *pkt, uint32_t off, char *out, size_t n)
{
  uint32_t l = 0;

  if (off > pkt->length)
    return false;
  while (off + l < pkt->length && pkt->data[off + l] != 0)
    l++;
  if (l >= n)
    return false;
  memcpy(out, &pkt->data[off], l);
  out[l] = 0;
  return true;
}

// SD 경로: "/" 로 시작, ".." 없음, 길이 안
static bool pathOk(const char *p)
{
  return p[0] == '/' && strstr(p, "..") == NULL && strlen(p) < STORAGE_PATH_MAX - 8;
}

static uint16_t frErr(FRESULT fr)
{
  switch (fr)
  {
    case FR_OK:            return CMD_OK;
    case FR_NO_FILE:
    case FR_NO_PATH:       return ERR_FILE_NOT_FOUND;
    case FR_EXIST:         return ERR_FILE_EXISTS;
    case FR_DENIED:        return ERR_FILE_NOT_EMPTY;   // 비지 않은 폴더 지우기 · 가득 참은 아래에서 따로
    case FR_INVALID_NAME:  return ERR_FILE_BAD_ARG;
    case FR_NOT_READY:
    case FR_NOT_ENABLED:
    case FR_NO_FILESYSTEM: return ERR_FILE_NO_SD;
    default:               return ERR_FILE_IO;
  }
}

static void sendResp(cmd_t *p_cmd, uint16_t err, uint8_t *p_data, uint32_t len)
{
  if (err != CMD_OK)
  {
    last_err     = err;
    last_err_cmd = p_cmd->packet.cmd;
  }
  cmdSendResp(p_cmd, p_cmd->packet.cmd, err, p_data, len);
}

// 도는 게임의 SD 폴더 ("/games/<dir>"). 없거나 내장이면 false
static bool runningDir(char *out, size_t n)
{
  int i;

  gameGetStatus(&g_st);
  if (!g_st.is_running)
    return false;
  gameListLock();
  i = gameFind(g_st.id);
  gameListUnlock();
  if (i < 0 || !gameItem(i, &g_run_item) || g_run_item.where != GAME_SD)
    return false;
  if (g_run_item.kind == GAME_KIND_GB)              // GB 는 롬 파일 (56)
    snprintf(out, n, "%s", g_run_item.dir);
  else
    snprintf(out, n, GAMES_DIR "/%s", g_run_item.dir);
  return true;
}

// path 가 도는 게임 폴더 (또는 그 안) 인가
static bool isRunningPath(const char *path)
{
  char   dir[STORAGE_PATH_MAX];
  size_t l;

  if (!runningDir(dir, sizeof(dir)))
    return false;
  l = strlen(dir);
  return strncasecmp(path, dir, l) == 0 && (path[l] == 0 || path[l] == '/');   // FAT 은 대소문자를 가리지 않는다
}

static bool isRunningId(const char *id)
{
  gameGetStatus(&g_st);
  return g_st.is_running && strcmp(g_st.id, id) == 0;
}

static void touchGames(const char *path)
{
  if (strncasecmp(path, GAMES_DIR "/", sizeof(GAMES_DIR)) == 0 || strcasecmp(path, GAMES_DIR) == 0 ||
      strncasecmp(path, ROMS_DIR "/", sizeof(ROMS_DIR)) == 0 || strcasecmp(path, ROMS_DIR) == 0)   // GB 롬 (56)
  {
    rescan_req = true;
    rescan_ms  = millis();
  }
}

static void mkdirs(const char *full)
{
  char d[STORAGE_PATH_MAX];

  for (const char *p = strchr(full + 1, '/'); p != NULL; p = strchr(p + 1, '/'))
  {
    size_t l = (size_t)(p - full);
    memcpy(d, full, l);
    d[l] = 0;
    f_mkdir(d);                                     // 있으면 FR_EXIST
  }
}

static void xferDrop(xfer_t *x)
{
  memFree(x->buf);
  memset(x, 0, sizeof(*x));
}

static uint16_t sdCheck(void)
{
  return storageIsReady() ? CMD_OK : ERR_FILE_NO_SD;
}


// ── SD 파일 ──

// LS: [start u16][path] → [start u16][count u16][more u8] + 칸 [attr u8][size u32][fdate u16][ftime u16][nlen u8][name]
static void fileLs(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  char          path[STORAGE_PATH_MAX];
  DIR           dir;
  uint16_t      start, count = 0, idx = 0;
  uint32_t      w = 5;
  uint8_t       more = 0;
  FRESULT       fr;

  if (pkt->length < 3 || !argStr(pkt, 2, path, sizeof(path)) || (path[0] != '/'))
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (sdCheck() != CMD_OK)
    return sendResp(p_cmd, ERR_FILE_NO_SD, NULL, 0);
  start = rd16(&pkt->data[0]);
  fr    = f_opendir(&dir, path);
  if (fr != FR_OK)
    return sendResp(p_cmd, frErr(fr), NULL, 0);
  while (f_readdir(&dir, &fi) == FR_OK && fi.fname[0] != 0)
  {
    uint32_t nl = strlen(fi.fname);

    if (idx++ < start)
      continue;
    if (w + 10 + nl > sizeof(resp))
    {
      more = 1;
      break;
    }
    resp[w] = (fi.fattrib & AM_DIR) ? 1 : 0;
    wr32(&resp[w + 1], (uint32_t)fi.fsize);
    wr16(&resp[w + 5], fi.fdate);
    wr16(&resp[w + 7], fi.ftime);
    resp[w + 9] = (uint8_t)nl;
    memcpy(&resp[w + 10], fi.fname, nl);
    w += 10 + nl;
    count++;
  }
  f_closedir(&dir);
  wr16(&resp[0], start);
  wr16(&resp[2], count);
  resp[4] = more;
  sendResp(p_cmd, CMD_OK, resp, w);
}

// CRC: [path] → [size u32][crc u32]
static void fileCrc(cmd_t *p_cmd)
{
  char     path[STORAGE_PATH_MAX];
  uint8_t *buf;
  uint32_t crc = 0, size = 0;
  UINT     n;
  FRESULT  fr;

  if (!argStr(&p_cmd->packet, 0, path, sizeof(path)) || !pathOk(path))
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (sdCheck() != CMD_OK)
    return sendResp(p_cmd, ERR_FILE_NO_SD, NULL, 0);
  if ((buf = memMalloc(CRC_CHUNK)) == NULL)
    return sendResp(p_cmd, ERR_FILE_NO_MEM, NULL, 0);
  fr = f_open(&fil, path, FA_READ);
  if (fr == FR_OK)
  {
    while ((fr = f_read(&fil, buf, CRC_CHUNK, &n)) == FR_OK && n > 0)
    {
      crc   = crcUpdate(crc, buf, n);
      size += n;
    }
    f_close(&fil);
  }
  memFree(buf);
  if (fr != FR_OK)
    return sendResp(p_cmd, frErr(fr), NULL, 0);
  wr32(&resp[0], size);
  wr32(&resp[4], crc);
  sendResp(p_cmd, CMD_OK, resp, 8);
}

// PUT_BEGIN: [size u32][crc u32][path]
static void filePutBegin(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  char          path[STORAGE_PATH_MAX];
  uint32_t      size;

  if (pkt->length < 9 || !argStr(pkt, 8, path, sizeof(path)) || !pathOk(path))
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  size = rd32(&pkt->data[0]);
  if (size > FILE_PUT_MAX)
    return sendResp(p_cmd, ERR_FILE_NO_MEM, NULL, 0);
  if (sdCheck() != CMD_OK)
    return sendResp(p_cmd, ERR_FILE_NO_SD, NULL, 0);
  if (isRunningPath(path))
    return sendResp(p_cmd, ERR_FILE_GAME_RUNNING, NULL, 0);

  xferDrop(&put);                                   // 앞의 것은 버린다
  if ((put.buf = memMalloc(size ? size : 1)) == NULL)
    return sendResp(p_cmd, ERR_FILE_NO_MEM, NULL, 0);
  put.is_open = true;
  put.size    = size;
  put.crc     = rd32(&pkt->data[4]);
  put.got     = 0;
  put.last_ms = millis();
  put.t0      = millis();
  snprintf(put.path, sizeof(put.path), "%s", path);
  sendResp(p_cmd, CMD_OK, NULL, 0);
}

// PUT_DATA: [offset u32][data] → [got u32]. offset 은 받은 양과 같아야 한다 (같은 조각을 다시 보내면 받아 준다)
static void filePutData(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  uint32_t      off, len;

  if (!put.is_open)
    return sendResp(p_cmd, ERR_FILE_NO_SESSION, NULL, 0);
  if (pkt->length < 4)
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  off = rd32(&pkt->data[0]);
  len = pkt->length - 4;
  if (off > put.got || off + len > put.size)
  {
    wr32(&resp[0], put.got);
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, resp, 4);
  }
  memcpy(&put.buf[off], &pkt->data[4], len);
  if (off + len > put.got)
    put.got = off + len;
  put.last_ms = millis();
  wr32(&resp[0], put.got);
  sendResp(p_cmd, CMD_OK, resp, 4);
}

// PUT_END: → [size u32][crc u32][ms u32]. crc 가 맞으면 폴더를 만들고 storageSave (원자적)
static void filePutEnd(cmd_t *p_cmd)
{
  uint32_t crc;
  uint16_t err = CMD_OK;
  FATFS   *p_fs;
  DWORD    free_clust;

  if (!put.is_open)
    return sendResp(p_cmd, ERR_FILE_NO_SESSION, NULL, 0);
  crc = crcUpdate(0, put.buf, put.size);
  if (put.got != put.size)
    err = ERR_FILE_BAD_ARG;
  else if (crc != put.crc)
    err = ERR_FILE_CRC;
  else if (sdCheck() != CMD_OK)
    err = ERR_FILE_NO_SD;
  else if (isRunningPath(put.path))
    err = ERR_FILE_GAME_RUNNING;
  else if (f_getfree("", &free_clust, &p_fs) == FR_OK &&
           (uint64_t)free_clust * p_fs->csize * FF_MIN_SS < (uint64_t)put.size + 64 * 1024)
    err = ERR_FILE_NO_SPACE;
  else
  {
    mkdirs(put.path);
    if (!storageSave(put.path, put.buf, put.size))
      err = ERR_FILE_IO;
  }
  if (err == CMD_OK)
  {
    put_cnt++;
    put_bytes += put.size;
    put_ms     = millis() - put.t0;
    touchGames(put.path);
    wr32(&resp[0], put.size);
    wr32(&resp[4], crc);
    wr32(&resp[8], put_ms);
  }
  xferDrop(&put);
  sendResp(p_cmd, err, err == CMD_OK ? resp : NULL, err == CMD_OK ? 12 : 0);
}

static void filePutAbort(cmd_t *p_cmd)
{
  xferDrop(&put);
  sendResp(p_cmd, CMD_OK, NULL, 0);
}

// GET_BEGIN: [path] → [size u32][crc u32]. 통째로 PSRAM 에 읽어 둔다
static void fileGetBegin(cmd_t *p_cmd)
{
  char     path[STORAGE_PATH_MAX];
  uint32_t len;
  FRESULT  fr;

  if (!argStr(&p_cmd->packet, 0, path, sizeof(path)) || !pathOk(path))
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (sdCheck() != CMD_OK)
    return sendResp(p_cmd, ERR_FILE_NO_SD, NULL, 0);
  xferDrop(&get);
  fr = f_stat(path, &fi);
  if (fr != FR_OK || (fi.fattrib & AM_DIR))
    return sendResp(p_cmd, fr != FR_OK ? frErr(fr) : ERR_FILE_BAD_ARG, NULL, 0);
  if (fi.fsize > FILE_PUT_MAX || (get.buf = memMalloc(fi.fsize ? (uint32_t)fi.fsize : 1)) == NULL)
    return sendResp(p_cmd, ERR_FILE_NO_MEM, NULL, 0);
  if (!storageLoad(path, get.buf, (uint32_t)fi.fsize, &len))
  {
    xferDrop(&get);
    return sendResp(p_cmd, ERR_FILE_IO, NULL, 0);
  }
  get.is_open = true;
  get.size    = len;
  get.crc     = crcUpdate(0, get.buf, len);
  get.last_ms = millis();
  snprintf(get.path, sizeof(get.path), "%s", path);
  get_cnt++;
  wr32(&resp[0], get.size);
  wr32(&resp[4], get.crc);
  sendResp(p_cmd, CMD_OK, resp, 8);
}

// GET_DATA: [offset u32][len u16] → data (끝이면 0 B). 마지막 조각을 주면 버린다
static void fileGetData(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  uint32_t      off, len;

  if (!get.is_open)
    return sendResp(p_cmd, ERR_FILE_NO_SESSION, NULL, 0);
  if (pkt->length < 6)
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  off = rd32(&pkt->data[0]);
  len = rd16(&pkt->data[4]);
  if (off > get.size)
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  len = constrain(len, 0, sizeof(resp));
  len = constrain(len, 0, get.size - off);
  memcpy(resp, &get.buf[off], len);
  get.last_ms = millis();
  get_bytes  += len;
  sendResp(p_cmd, CMD_OK, resp, len);
}

// 폴더째 지우기. keep_save = 맨 위 save.m42 는 남긴다 (그 폴더도 남는다)
static FRESULT rmTree(char *path, size_t n, int depth, bool keep_save)
{
  DIR     dir;
  FRESULT fr;
  size_t  l = strlen(path);

  fr = f_stat(path, &fi);
  if (fr != FR_OK)
    return fr;
  if (!(fi.fattrib & AM_DIR))
    return f_unlink(path);
  if (depth > 6)
    return FR_DENIED;
  fr = f_opendir(&dir, path);
  if (fr != FR_OK)
    return fr;
  while ((fr = f_readdir(&dir, &fi)) == FR_OK && fi.fname[0] != 0)
  {
    bool is_dir = (fi.fattrib & AM_DIR) != 0;

    if (keep_save && depth == 0 && !is_dir && strcmp(fi.fname, "save.m42") == 0)
      continue;
    if (snprintf(path + l, n - l, "/%s", fi.fname) >= (int)(n - l))
    {
      path[l] = 0;
      fr = FR_INVALID_NAME;
      break;
    }
    f_closedir(&dir);                               // 안을 지우는 동안 열어 두지 않는다 — 처음부터 다시 읽는다
    fr = is_dir ? rmTree(path, n, depth + 1, false) : f_unlink(path);
    path[l] = 0;
    if (fr != FR_OK || f_opendir(&dir, path) != FR_OK)
      return fr != FR_OK ? fr : FR_INT_ERR;
  }
  f_closedir(&dir);
  if (fr != FR_OK)
    return fr;
  if (keep_save && depth == 0)
  {
    FRESULT r = f_unlink(path);                     // save.m42 가 남았으면 FR_DENIED — 그대로 둔다
    return (r == FR_DENIED) ? FR_OK : r;
  }
  return f_unlink(path);
}

// RM: [flags u8 (b0 폴더째)][path]
static void fileRm(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  char          path[STORAGE_PATH_MAX];
  FRESULT       fr;

  if (pkt->length < 2 || !argStr(pkt, 1, path, sizeof(path)) || !pathOk(path) || strlen(path) < 2 ||
      strcasecmp(path, GAMES_DIR) == 0)
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (sdCheck() != CMD_OK)
    return sendResp(p_cmd, ERR_FILE_NO_SD, NULL, 0);
  if (isRunningPath(path))
    return sendResp(p_cmd, ERR_FILE_GAME_RUNNING, NULL, 0);
  fr = (pkt->data[0] & 1) ? rmTree(path, sizeof(path), 0, false) : f_unlink(path);
  touchGames(path);
  sendResp(p_cmd, frErr(fr), NULL, 0);
}

// MKDIR: [path] — 중간 폴더도. 있으면 OK
static void fileMkdir(cmd_t *p_cmd)
{
  char    path[STORAGE_PATH_MAX + 1];
  FRESULT fr;

  if (!argStr(&p_cmd->packet, 0, path, sizeof(path) - 1) || !pathOk(path))
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (sdCheck() != CMD_OK)
    return sendResp(p_cmd, ERR_FILE_NO_SD, NULL, 0);
  strcat(path, "/");
  mkdirs(path);
  path[strlen(path) - 1] = 0;
  fr = f_stat(path, &fi);
  sendResp(p_cmd, fr == FR_OK && (fi.fattrib & AM_DIR) ? CMD_OK : ERR_FILE_IO, NULL, 0);
}


// ── 게임 ──

static uint32_t putStr(uint32_t w, const char *s)
{
  uint32_t l = strlen(s);

  resp[w] = (uint8_t)l;
  memcpy(&resp[w + 1], s, l);
  return w + 1 + l;
}

// GAME_LIST: [start u16] → [gen u32][total u16][start u16][count u16]
//   + 칸 [where u8][flags u8 (b0 저장 있음, b1 도는 중)][size u32][save_size u32][id][title][version][dir] (글자 = len u8 + 글자)
static void gameList(cmd_t *p_cmd)
{
  game_item_t   *p_it = &g_item;
  uint16_t      start, total, count = 0;
  uint32_t      gen, w = 10;

  if (p_cmd->packet.length < 2)
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  start = rd16(&p_cmd->packet.data[0]);
  gameGetStatus(&g_st);
  gameListLock();                                   // 쪽 사이에 목록이 바뀌면 gen 이 달라진다 — PC 가 처음부터
  gen   = gameListGen();
  total = (uint16_t)gameCount();
  for (int i = start; i < total; i++)
  {
    uint32_t need;

    if (!gameItem(i, p_it))
      break;
    need = 10 + 4 + strlen(p_it->id) + strlen(p_it->title) + strlen(p_it->version) + strlen(p_it->dir);
    if (w + need > sizeof(resp))
      break;
    resp[w]     = (uint8_t)p_it->where;
    resp[w + 1] = (p_it->save_size >= 0 ? 1 : 0) | (g_st.is_running && strcmp(g_st.id, p_it->id) == 0 ? 2 : 0);
    wr32(&resp[w + 2], p_it->size);
    wr32(&resp[w + 6], p_it->save_size >= 0 ? (uint32_t)p_it->save_size : 0);
    w = putStr(w + 10, p_it->id);
    w = putStr(w, p_it->title);
    w = putStr(w, p_it->version);
    w = putStr(w, p_it->dir);
    count++;
  }
  gameListUnlock();
  wr32(&resp[0], gen);
  wr16(&resp[4], total);
  wr16(&resp[6], start);
  wr16(&resp[8], count);
  sendResp(p_cmd, CMD_OK, resp, w);
}

// 이름으로 게임 칸 (없으면 false)
static bool findItem(const char *id, game_item_t *p_it)
{
  int i;

  gameListLock();
  i = gameFind(id);
  gameListUnlock();
  return i >= 0 && gameItem(i, p_it) && strcmp(p_it->id, id) == 0;
}

// GAME_RM: [flags u8 (b0 저장 남김)][id]
static void gameRm(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  game_item_t  *p_it = &g_item;
  char          id[64];
  char          path[STORAGE_PATH_MAX];
  FRESULT       fr;

  if (pkt->length < 2 || !argStr(pkt, 1, id, sizeof(id)))
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (!findItem(id, p_it))
    return sendResp(p_cmd, ERR_FILE_NOT_FOUND, NULL, 0);
  if (p_it->where == GAME_BUILTIN)
    return sendResp(p_cmd, ERR_FILE_BUILTIN, NULL, 0);
  if (isRunningId(id))
    return sendResp(p_cmd, ERR_FILE_GAME_RUNNING, NULL, 0);
  if (sdCheck() != CMD_OK)
    return sendResp(p_cmd, ERR_FILE_NO_SD, NULL, 0);
  if (p_it->kind == GAME_KIND_GB)                   // 롬 파일 하나 + 저장 <이름>.sav (56)
  {
    fr = f_unlink(p_it->dir);
    gbGameSavePath(p_it->dir, path, sizeof(path));
    if (fr == FR_OK && !(pkt->data[0] & 1) && f_unlink(path) == FR_NO_FILE)
      fr = FR_OK;
  }
  else
  {
    snprintf(path, sizeof(path), GAMES_DIR "/%s", p_it->dir);
    fr = rmTree(path, sizeof(path), 0, (pkt->data[0] & 1) != 0);
  }
  rescan_req = true;                                // 바로 다시 읽는다
  rescan_ms  = millis() - RESCAN_QUIET_MS;
  sendResp(p_cmd, frErr(fr), NULL, 0);
}

static void gameScan(cmd_t *p_cmd)
{
  rescan_req = true;
  rescan_ms  = millis() - RESCAN_QUIET_MS;
  sendResp(p_cmd, CMD_OK, NULL, 0);
}


// ── 저장 ──

// SAVE_GET: [offset u32][id] → [total u32] + 조각. 없으면 NOT_FOUND
static void saveGet(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  char          id[64];
  uint8_t      *buf;
  int32_t       len;
  uint32_t      off, n;

  if (pkt->length < 5 || !argStr(pkt, 4, id, sizeof(id)))
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  off = rd32(&pkt->data[0]);
  if (gameFind(id) < 0)
    return sendResp(p_cmd, ERR_FILE_NOT_FOUND, NULL, 0);
  if ((buf = memMalloc(GAME_SAVE_MAX)) == NULL)
    return sendResp(p_cmd, ERR_FILE_NO_MEM, NULL, 0);
  len = gameSaveGet(id, buf, GAME_SAVE_MAX);
  if (len < 0 || off > (uint32_t)len)
  {
    memFree(buf);
    return sendResp(p_cmd, len == -1 ? ERR_FILE_NOT_FOUND : len < 0 ? ERR_FILE_IO : ERR_FILE_BAD_ARG, NULL, 0);
  }
  n = constrain((uint32_t)len - off, 0, sizeof(resp) - 4);
  wr32(&resp[0], (uint32_t)len);
  memcpy(&resp[4], &buf[off], n);
  memFree(buf);
  sendResp(p_cmd, CMD_OK, resp, 4 + n);
}

// SAVE_PUT: [total u32][offset u32][id_len u8][id][data] → [got u32]. 다 모이면 쓴다
static void savePut(cmd_t *p_cmd)
{
  cmd_packet_t *pkt = &p_cmd->packet;
  char          id[64];
  uint32_t      total, off, il, len;

  if (pkt->length < 9 || (il = pkt->data[8]) == 0 || il >= sizeof(id) || 9 + il > pkt->length)
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  total = rd32(&pkt->data[0]);
  off   = rd32(&pkt->data[4]);
  memcpy(id, &pkt->data[9], il);
  id[il] = 0;
  len    = pkt->length - 9 - il;
  if (total > GAME_SAVE_MAX)
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (gameFind(id) < 0)
    return sendResp(p_cmd, ERR_FILE_NOT_FOUND, NULL, 0);
  if (isRunningId(id))
    return sendResp(p_cmd, ERR_FILE_GAME_RUNNING, NULL, 0);

  if (off == 0)                                     // 처음 조각: 새로 모은다
  {
    if (save_buf == NULL && (save_buf = memMalloc(GAME_SAVE_MAX)) == NULL)
      return sendResp(p_cmd, ERR_FILE_NO_MEM, NULL, 0);
    save_got   = 0;
    save_total = total;
    snprintf(save_id, sizeof(save_id), "%s", id);
  }
  if (save_buf == NULL || strcmp(save_id, id) != 0 || total != save_total || off != save_got || off + len > total)
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  memcpy(&save_buf[off], &pkt->data[9 + il], len);
  save_got += len;
  wr32(&resp[0], save_got);
  if (save_got < save_total)
    return sendResp(p_cmd, CMD_OK, resp, 4);

  bool ok = gameSavePut(id, save_buf, save_total);
  memFree(save_buf);
  save_buf = NULL;
  sendResp(p_cmd, ok ? CMD_OK : ERR_FILE_IO, resp, 4);
}

// SAVE_DEL: [id]. 없어도 OK
static void saveDel(cmd_t *p_cmd)
{
  char id[64];

  if (!argStr(&p_cmd->packet, 0, id, sizeof(id)) || id[0] == 0)
    return sendResp(p_cmd, ERR_FILE_BAD_ARG, NULL, 0);
  if (gameFind(id) < 0)
    return sendResp(p_cmd, ERR_FILE_NOT_FOUND, NULL, 0);
  if (isRunningId(id))
    return sendResp(p_cmd, ERR_FILE_GAME_RUNNING, NULL, 0);
  sendResp(p_cmd, gameSaveDel(id) ? CMD_OK : ERR_FILE_IO, NULL, 0);
}


bool cmdFileProcess(cmd_t *p_cmd)
{
  switch (p_cmd->packet.cmd)
  {
    case FILE_CMD_LS:         fileLs(p_cmd);       break;
    case FILE_CMD_CRC:        fileCrc(p_cmd);      break;
    case FILE_CMD_PUT_BEGIN:  filePutBegin(p_cmd); break;
    case FILE_CMD_PUT_DATA:   filePutData(p_cmd);  break;
    case FILE_CMD_PUT_END:    filePutEnd(p_cmd);   break;
    case FILE_CMD_PUT_ABORT:  filePutAbort(p_cmd); break;
    case FILE_CMD_GET_BEGIN:  fileGetBegin(p_cmd); break;
    case FILE_CMD_GET_DATA:   fileGetData(p_cmd);  break;
    case FILE_CMD_RM:         fileRm(p_cmd);       break;
    case FILE_CMD_MKDIR:      fileMkdir(p_cmd);    break;
    case FILE_CMD_GAME_LIST:  gameList(p_cmd);     break;
    case FILE_CMD_GAME_RM:    gameRm(p_cmd);       break;
    case FILE_CMD_GAME_SCAN:  gameScan(p_cmd);     break;
    case FILE_CMD_SAVE_GET:   saveGet(p_cmd);      break;
    case FILE_CMD_SAVE_PUT:   savePut(p_cmd);      break;
    case FILE_CMD_SAVE_DEL:   saveDel(p_cmd);      break;
    default:
      if (p_cmd->packet.cmd >= 0x0200 && p_cmd->packet.cmd <= 0x02FF)
      {
        sendResp(p_cmd, ERR_CMD_NO_CMD, NULL, 0);
        return true;
      }
      return false;
  }
  return true;
}

void cmdFileUpdate(void)
{
  bool dtr = cdcIsConnect(HW_CDC_CH_DATA);

  // 끊김: 포트가 닫혔거나 (DTR 이 켜져 있다가 꺼짐) 오래 조용하면 모은 것을 버린다
  if ((pre_dtr && !dtr) || (put.is_open && millis() - put.last_ms > FILE_IDLE_MS))
  {
    if (put.is_open)
      drop_cnt++;
    xferDrop(&put);
  }
  if ((pre_dtr && !dtr) || (get.is_open && millis() - get.last_ms > FILE_IDLE_MS))
    xferDrop(&get);
  pre_dtr = dtr;

  if (rescan_req && millis() - rescan_ms >= RESCAN_QUIET_MS && !put.is_open)
  {
    rescan_req = false;
    rescan_cnt++;
    gameRescan();
  }
}

void cmdFileCliInfo(void)
{
  cliPrintf("put      : %s %s %d / %d B\n", put.is_open ? "open" : "-", put.path, (int)put.got, (int)put.size);
  cliPrintf("get      : %s %s %d B\n", get.is_open ? "open" : "-", get.path, (int)get.size);
  cliPrintf("done     : put %d (%d B, last %d ms), get %d (%d B), dropped %d, rescan %d\n", (int)put_cnt,
            (int)put_bytes, (int)put_ms, (int)get_cnt, (int)get_bytes, (int)drop_cnt, (int)rescan_cnt);
  cliPrintf("last err : 0x%04X on cmd 0x%04X\n", last_err, last_err_cmd);
}

#endif
