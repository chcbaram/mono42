#include "m42_store.h"
#include "cmsis_os2.h"
#include "mem.h"
#include "flash.h"
#include "psram.h"
#include "common/cmd/process/cmd_file.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/*
 * m42_store — 플래시 게임 영역 · RAM 실행 묶음 (64). 설명은 m42_store.h
 *
 *   플래시 덩어리 (64 KB 블록 n 개, 블록 경계에서 시작)
 *     [store_head_t 96 B][store_ent_t × files][0xFF 채움 → 4 KB 단위 head_size]
 *     [파일 0][0][맞춤][파일 1][0][맞춤] …   파일은 4 B 정렬, 끝에 0 하나 (Lua 소스를 바로 쓴다)
 *   머리의 crc 는 머리 (crc = 0 으로) + 표. 맞지 않으면 그 덩어리는 없는 것 (빈 자리).
 *   쓰는 차례: 블록 지우기 → 파일 → 표 · 머리 (첫 4 KB 를 맨 끝에) → 읽어 crc 확인 → 앞 판 첫 4 KB 지우기.
 */


#define STORE_MAGIC        0x4732344DU        // "M42G"
#define STORE_FMT          1
#define STORE_SECTOR       4096
#define STORE_STAGE_IDLE_MS 60000             // 모으다 이만큼 조용하면 버린다
#define STORE_GC_MAX       (STORE_FILES_MAX * 2)
#define STORE_YIELD_BYTES  (16 * 1024)        // 이만큼 쓸 때마다 (지우기는 64 KB 마다) 1 틱 양보 — 확정이 길면 CLI · 런처가 굶는다

typedef struct __attribute__((packed))
{
  uint32_t magic;
  uint16_t fmt;
  uint16_t files;
  uint32_t seq;                               // 쓸 때마다 +1 — 같은 폴더가 둘이면 큰 것
  uint32_t head_size;                         // 머리 + 표 (4 KB 단위)
  uint32_t used;                              // 덩어리에서 쓴 바이트 (머리 포함)
  char     dir[STORE_DIR_MAX];
  uint32_t rsv[6];
  uint32_t crc;
} store_head_t;                               // 96 B

typedef struct __attribute__((packed))
{
  char     name[STORE_NAME_MAX];
  uint32_t off;                               // 덩어리 처음부터
  uint32_t size;
  uint32_t crc;
} store_ent_t;                                // 68 B

_Static_assert(sizeof(store_head_t) == STORE_HEAD_BASE, "store head");
_Static_assert(sizeof(store_ent_t) == STORE_ENTRY_SIZE, "store entry");
_Static_assert(STORE_FLASH_OFS % STORE_BLOCK == 0 && STORE_FLASH_SIZE % STORE_BLOCK == 0, "store area");

typedef struct
{
  uint32_t            ofs;                    // 플래시 오프셋
  uint32_t            blocks;
  const store_head_t *head;                   // XIP
} fgame_t;

typedef struct
{
  char     name[STORE_NAME_MAX];
  uint8_t *buf;                               // PSRAM (끝에 0)
  uint32_t size;
  uint32_t crc;
  bool     rm;                                // 다음 확정에서 뺀다
} sfile_t;

typedef struct
{
  const char    *name;
  const uint8_t *src;
  uint32_t       size;
  uint32_t       crc;
  uint8_t       *own;                         // RAM 묶음: 넘겨받은 버퍼 (그대로 옮긴다)
} merge_t;


static osMutexId_t h_lock = NULL;

static fgame_t  fl[STORE_FLASH_GAMES] PSRAM_BSS;   // 정적 SRAM 을 늘리면 Lua 몫이 8 KB 단위로 준다 — 작은 표도 PSRAM
static int      fl_cnt   = 0;
static uint32_t fl_seq   = 0;

static sfile_t  ram[STORE_FILES_MAX] PSRAM_BSS;
static int      ram_cnt  = 0;
static bool     ram_loaded = false;
static char     ram_dir[STORE_DIR_MAX];
static char    *ram_save = NULL;
static size_t   ram_save_len = 0;

static sfile_t      stage[STORE_FILES_MAX] PSRAM_BSS;
static int          stage_cnt   = 0;
static game_where_t stage_where = GAME_BUILTIN;   // BUILTIN = 없음
static char         stage_dir[STORE_DIR_MAX];
static uint32_t     stage_bytes = 0;
static uint32_t     stage_ms    = 0;

static merge_t  mg[STORE_FILES_MAX] PSRAM_BSS;
static void    *gc[STORE_GC_MAX] PSRAM_BSS;
static int      gc_cnt = 0;

static uint32_t crc_tbl[256] PSRAM_BSS;
static uint32_t last_ms = 0, erase_ms = 0, write_ms = 0;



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

static uint32_t crc32(uint32_t crc, const uint8_t *p, uint32_t len)
{
  crc = ~crc;
  while (len--)
    crc = crc_tbl[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

static uint32_t align(uint32_t v, uint32_t a)
{
  return (v + a - 1) / a * a;
}

static const uint8_t *xip(uint32_t ofs)
{
  return (const uint8_t *)(XIP_BASE + ofs);
}

static const store_ent_t *flEnt(const fgame_t *g, int k)
{
  return (const store_ent_t *)((const uint8_t *)g->head + sizeof(store_head_t)) + k;
}

static uint32_t headCrc(const store_head_t *h)
{
  store_head_t t = *h;

  t.crc = 0;
  return crc32(crc32(0, (const uint8_t *)&t, sizeof(t)), (const uint8_t *)(h + 1), (uint32_t)h->files * sizeof(store_ent_t));
}


// ── 플래시 목록 ──

static void flashScan(void)
{
  fl_cnt = 0;
  for (uint32_t b = 0; b < STORE_BLOCKS && fl_cnt < STORE_FLASH_GAMES;)
  {
    uint32_t            ofs = STORE_FLASH_OFS + b * STORE_BLOCK;
    const store_head_t *h   = (const store_head_t *)xip(ofs);
    uint32_t            blocks;
    int                 dup = -1;

    if (h->magic != STORE_MAGIC || h->fmt != STORE_FMT || h->files == 0 || h->files > STORE_FILES_MAX ||
        h->head_size < sizeof(store_head_t) + h->files * sizeof(store_ent_t) || h->used < h->head_size ||
        h->used > STORE_FLASH_SIZE - b * STORE_BLOCK || h->dir[STORE_DIR_MAX - 1] != 0 || headCrc(h) != h->crc)
    {
      b++;
      continue;
    }
    blocks = align(h->used, STORE_BLOCK) / STORE_BLOCK;
    if (h->seq > fl_seq)
      fl_seq = h->seq;
    for (int i = 0; i < fl_cnt && dup < 0; i++)
      if (strcmp(fl[i].head->dir, h->dir) == 0)
        dup = i;
    if (dup >= 0)                                  // 확정 도중 꺼졌다 — seq 가 큰 것 (작은 것의 블록은 빈 자리로)
    {
      if (h->seq > fl[dup].head->seq)
        fl[dup] = (fgame_t){ofs, blocks, h};
    }
    else
    {
      fl[fl_cnt++] = (fgame_t){ofs, blocks, h};
    }
    b += blocks;
  }
}

// 이어진 빈 블록 n 개 — 첫 블록 번호, 없으면 -1 (가장 작은 들어가는 틈에: 큰 틈을 남긴다)
static int flashFindFree(uint32_t n, uint32_t *p_free, uint32_t *p_max)
{
  static bool used[STORE_BLOCKS] PSRAM_BSS;
  int         best = -1;
  uint32_t    best_len = UINT32_MAX, free = 0, max = 0;

  memset(used, 0, sizeof(used));
  for (int i = 0; i < fl_cnt; i++)
    for (uint32_t k = 0; k < fl[i].blocks; k++)
      used[(fl[i].ofs - STORE_FLASH_OFS) / STORE_BLOCK + k] = true;
  for (uint32_t b = 0; b < STORE_BLOCKS;)
  {
    uint32_t len = 0;
    if (used[b])
    {
      b++;
      continue;
    }
    while (b + len < STORE_BLOCKS && !used[b + len])
      len++;
    free += len;
    if (len > max)
      max = len;
    if (n > 0 && len >= n && len < best_len)
    {
      best     = (int)b;
      best_len = len;
    }
    b += len;
  }
  if (p_free) *p_free = free;
  if (p_max)  *p_max  = max;
  return best;
}


// ── 공통 ──

bool storeInit(void)
{
  const osMutexAttr_t attr = {.name = "m42_store", .attr_bits = osMutexRecursive | osMutexPrioInherit};

  crcInit();
  h_lock = osMutexNew(&attr);
  flashScan();
  logPrintf("[OK] m42 store : %d flash games, seq %d\n", fl_cnt, (int)fl_seq);
  return h_lock != NULL;
}

void storeLock(void)
{
  osMutexAcquire(h_lock, osWaitForever);
}

void storeUnlock(void)
{
  osMutexRelease(h_lock);
}

bool storePath(const char *path, game_where_t *p_where, char *dir, size_t dn, char *rel, size_t rn)
{
  const char *p;
  const char *slash;

  if (strncmp(path, "/flash", 6) == 0 && (path[6] == 0 || path[6] == '/'))
  {
    *p_where = GAME_FLASH;
    p        = path + 6;
  }
  else if (strncmp(path, "/ram", 4) == 0 && (path[4] == 0 || path[4] == '/'))
  {
    *p_where = GAME_RAM;
    p        = path + 4;
  }
  else
  {
    return false;
  }
  dir[0] = 0;
  snprintf(rel, rn, "-");                          // 뿌리 ("/flash")
  if (*p == 0 || strcmp(p, "/") == 0)
    return true;
  if (strncmp(p, "/games", 6) != 0 || (p[6] != 0 && p[6] != '/'))
  {
    snprintf(rel, rn, "?");                        // games 밖은 없다
    return true;
  }
  p += 6;
  rel[0] = 0;
  if (*p == 0 || strcmp(p, "/") == 0)
    return true;
  p++;
  slash = strchr(p, '/');
  if (slash == NULL)
  {
    snprintf(dir, dn, "%s", p);
  }
  else
  {
    snprintf(dir, dn, "%.*s", (int)(slash - p), p);
    snprintf(rel, rn, "%s", slash + 1);
    size_t l = strlen(rel);
    if (l > 0 && rel[l - 1] == '/')
      rel[l - 1] = 0;
  }
  return true;
}

int storeCount(game_where_t where)
{
  if (where == GAME_FLASH)
    return fl_cnt;
  return (where == GAME_RAM && ram_loaded) ? 1 : 0;
}

const char *storeDir(game_where_t where, int game)
{
  if (game < 0 || game >= storeCount(where))
    return NULL;
  return where == GAME_FLASH ? fl[game].head->dir : ram_dir;
}

int storeFind(game_where_t where, const char *dir)
{
  for (int i = 0; i < storeCount(where); i++)
    if (strcmp(storeDir(where, i), dir) == 0)
      return i;
  return -1;
}

int storeFileCount(game_where_t where, int game)
{
  if (game < 0 || game >= storeCount(where))
    return 0;
  return where == GAME_FLASH ? fl[game].head->files : ram_cnt;
}

bool storeFile(game_where_t where, int game, int k, store_file_view_t *p)
{
  if (k < 0 || k >= storeFileCount(where, game))
    return false;
  if (where == GAME_FLASH)
  {
    const store_ent_t *e = flEnt(&fl[game], k);
    p->name = e->name;
    p->data = xip(fl[game].ofs + e->off);
    p->size = e->size;
    p->crc  = e->crc;
  }
  else
  {
    p->name = ram[k].name;
    p->data = ram[k].buf;
    p->size = ram[k].size;
    p->crc  = ram[k].crc;
  }
  return true;
}

bool storeFileFind(game_where_t where, int game, const char *name, store_file_view_t *p)
{
  for (int k = 0; k < storeFileCount(where, game); k++)
    if (storeFile(where, game, k, p) && strcmp(p->name, name) == 0)
      return true;
  return false;
}

uint32_t storeGameSize(game_where_t where, int game)
{
  store_file_view_t v;
  uint32_t          sum = 0;

  for (int k = 0; k < storeFileCount(where, game); k++)
    if (storeFile(where, game, k, &v))
      sum += v.size;
  return sum;
}

uint32_t storeNeed(int files, const uint32_t *sizes)
{
  uint32_t n = align(STORE_HEAD_BASE + (uint32_t)files * STORE_ENTRY_SIZE, STORE_SECTOR);

  for (int k = 0; k < files; k++)
    n += align(sizes[k] + 1, 4);
  return align(n, STORE_BLOCK);
}


// ── 모으기 ──

static void gcPush(void *p)
{
  if (p == NULL)
    return;
  if (gc_cnt < STORE_GC_MAX)
    gc[gc_cnt++] = p;
  else
    memFree(p);                                    // 넘치면 바로 (목록을 다시 만들기 전에 RAM 을 두 번 바꾼 드문 경우)
}

void storeGc(void)
{
  storeLock();
  for (int i = 0; i < gc_cnt; i++)
    memFree(gc[i]);
  gc_cnt = 0;
  storeUnlock();
}

static void stageDrop(void)
{
  for (int i = 0; i < stage_cnt; i++)
    memFree(stage[i].buf);
  stage_cnt   = 0;
  stage_bytes = 0;
  stage_where = GAME_BUILTIN;
  stage_dir[0] = 0;
}

static bool stageOpen(game_where_t where, const char *dir)
{
  if (stage_where != where || strcmp(stage_dir, dir) != 0)
  {
    stageDrop();
    if (strlen(dir) >= STORE_DIR_MAX)
      return false;
    stage_where = where;
    snprintf(stage_dir, sizeof(stage_dir), "%s", dir);
  }
  stage_ms = millis();
  return true;
}

static sfile_t *stageFind(const char *name)
{
  for (int i = 0; i < stage_cnt; i++)
    if (strcmp(stage[i].name, name) == 0)
      return &stage[i];
  return NULL;
}

void storeStageUpdate(void)
{
  if (stage_cnt > 0 && millis() - stage_ms >= STORE_STAGE_IDLE_MS)
  {
    logPrintf("[W_] m42 store : stage %s dropped (idle)\n", stage_dir);
    storeLock();
    stageDrop();
    storeUnlock();
  }
}

// 앞 판 + 모은 것 − 지운 것 → mg[] (이름순). 개수, 넘치면 -1
static int mergeBuild(int old, game_where_t where, uint32_t *p_bytes)
{
  int               n = 0;
  store_file_view_t v;

  *p_bytes = 0;
  for (int k = 0; old >= 0 && k < storeFileCount(where, old); k++)
  {
    sfile_t *s;
    storeFile(where, old, k, &v);
    if ((s = stageFind(v.name)) != NULL)           // 새것 · 지운 것은 아래에서
      continue;
    mg[n++] = (merge_t){v.name, v.data, v.size, v.crc, where == GAME_RAM ? ram[k].buf : NULL};
  }
  for (int i = 0; i < stage_cnt; i++)
  {
    if (stage[i].rm)
      continue;
    if (n >= STORE_FILES_MAX)
      return -1;
    mg[n++] = (merge_t){stage[i].name, stage[i].buf, stage[i].size, stage[i].crc, stage[i].buf};
  }
  for (int i = 1; i < n; i++)                      // 이름순 (끼워 넣기)
    for (int k = i; k > 0 && strcmp(mg[k - 1].name, mg[k].name) > 0; k--)
    {
      merge_t t = mg[k];
      mg[k]     = mg[k - 1];
      mg[k - 1] = t;
    }
  for (int i = 0; i < n; i++)
    *p_bytes += mg[i].size;
  return n;
}


// ── 플래시에 쓰기 ──

typedef struct
{
  uint8_t *buf;                               // SRAM 4 KB (malloc) — PSRAM · 플래시 원본은 쓰는 동안 못 읽는다
  uint32_t ofs;                               // 다음에 쓸 플래시 오프셋 (buf[0] 자리)
  uint32_t fill;
  uint32_t since;                             // 앞 양보 뒤로 쓴 바이트
  bool     ok;
} writer_t;

static void wrFlush(writer_t *w)
{
  if (w->fill == 0 || !w->ok)
    return;
  if (!flashWrite(w->ofs, w->buf, w->fill))
    w->ok = false;
  w->ofs   += w->fill;
  w->since += w->fill;
  w->fill   = 0;
  if (w->since >= STORE_YIELD_BYTES)
  {
    w->since = 0;
    delay(1);
  }
}

static void wrPut(writer_t *w, const uint8_t *p, uint32_t len)
{
  while (len > 0 && w->ok)
  {
    uint32_t n = STORE_SECTOR - w->fill;
    if (n > len)
      n = len;
    memcpy(&w->buf[w->fill], p, n);
    w->fill += n;
    p       += n;
    len     -= n;
    if (w->fill == STORE_SECTOR)
      wrFlush(w);
  }
}

static uint16_t flashCommit(int old, int n, uint32_t *p_ms)
{
  uint32_t      sizes[STORE_FILES_MAX];
  uint32_t      need, head_size, off, t0 = millis();
  int           b;
  writer_t      w = {0};
  uint8_t      *head = NULL;
  store_head_t *h;
  uint16_t      err = CMD_OK;

  for (int i = 0; i < n; i++)
    sizes[i] = mg[i].size;
  need      = storeNeed(n, sizes);
  head_size = align(STORE_HEAD_BASE + (uint32_t)n * STORE_ENTRY_SIZE, STORE_SECTOR);
  if ((b = flashFindFree(need / STORE_BLOCK, NULL, NULL)) < 0)
    return ERR_FILE_NO_SPACE;
  if ((w.buf = malloc(STORE_SECTOR)) == NULL || (head = memMalloc(head_size)) == NULL)
  {
    free(w.buf);
    return ERR_FILE_NO_MEM;
  }

  // 1) 지우기 (64 KB 씩 — 그동안 두 코어가 멈춘다)
  uint32_t base = STORE_FLASH_OFS + (uint32_t)b * STORE_BLOCK;
  for (uint32_t k = 0; k < need / STORE_BLOCK && err == CMD_OK; k++)
  {
    if (!flashErase(base + k * STORE_BLOCK, STORE_BLOCK))
      err = ERR_FILE_IO;
    delay(1);
  }
  erase_ms = millis() - t0;

  // 2) 파일 (머리 자리 뒤부터)
  memset(head, 0xFF, head_size);
  h = (store_head_t *)head;
  memset(h, 0, sizeof(*h));
  w.ofs = base + head_size;
  w.ok  = err == CMD_OK;
  off   = head_size;
  for (int i = 0; i < n && w.ok; i++)
  {
    static const uint8_t zero[4] = {0};
    store_ent_t         *e = (store_ent_t *)(head + sizeof(store_head_t)) + i;
    uint32_t             pad = align(mg[i].size + 1, 4) - mg[i].size;

    memset(e, 0, sizeof(*e));
    snprintf(e->name, sizeof(e->name), "%s", mg[i].name);
    e->off  = off;
    e->size = mg[i].size;
    e->crc  = mg[i].crc;
    wrPut(&w, mg[i].src, mg[i].size);
    wrPut(&w, zero, pad);
    off += mg[i].size + pad;
  }
  wrFlush(&w);

  // 3) 머리 · 표 — 첫 4 KB (magic) 를 맨 끝에
  h->magic     = STORE_MAGIC;
  h->fmt       = STORE_FMT;
  h->files     = (uint16_t)n;
  h->seq       = fl_seq + 1;
  h->head_size = head_size;
  h->used      = off;
  snprintf(h->dir, sizeof(h->dir), "%s", stage_dir);
  h->crc       = headCrc(h);
  for (uint32_t s = STORE_SECTOR; s < head_size && w.ok; s += STORE_SECTOR)
  {
    memcpy(w.buf, head + s, STORE_SECTOR);
    w.ok = flashWrite(base + s, w.buf, STORE_SECTOR);
  }
  if (w.ok)
  {
    memcpy(w.buf, head, STORE_SECTOR);
    w.ok = flashWrite(base, w.buf, STORE_SECTOR);
  }
  if (err == CMD_OK && !w.ok)
    err = ERR_FILE_IO;

  // 4) 읽어 확인
  if (err == CMD_OK)
  {
    const store_head_t *nh = (const store_head_t *)xip(base);
    if (nh->magic != STORE_MAGIC || headCrc(nh) != nh->crc)
      err = ERR_FILE_IO;
    for (int i = 0; i < n && err == CMD_OK; i++)
    {
      const store_ent_t *e = (const store_ent_t *)(nh + 1) + i;
      if (crc32(0, xip(base + e->off), e->size) != e->crc)
        err = ERR_FILE_CRC;
    }
    if (err != CMD_OK)
      flashErase(base, STORE_SECTOR);              // 깨진 새 판은 없는 것으로
  }

  // 5) 앞 판을 지운다 (첫 4 KB)
  if (err == CMD_OK && old >= 0)
    flashErase(fl[old].ofs, STORE_SECTOR);

  write_ms = millis() - t0 - erase_ms;
  free(w.buf);
  memFree(head);
  if (err == CMD_OK)
    fl_seq++;
  flashScan();
  *p_ms = millis() - t0;
  logPrintf("[%s] m42 store : flash %s %d files, %d KB at 0x%06X, erase %d ms, write %d ms\n", err == CMD_OK ? "OK" : "E_",
            stage_dir, n, (int)(need / 1024), (int)base, (int)erase_ms, (int)write_ms);
  return err;
}


// ── RAM 묶음 ──

static uint16_t ramCommit(int old, int n, uint32_t bytes, uint32_t *p_ms)
{
  static sfile_t next[STORE_FILES_MAX] PSRAM_BSS;
  uint32_t       t0 = millis();

  if (bytes > STORE_RAM_MAX)
    return ERR_FILE_NO_SPACE;
  for (int i = 0; i < n; i++)
  {
    snprintf(next[i].name, sizeof(next[i].name), "%s", mg[i].name);
    next[i].buf  = mg[i].own;
    next[i].size = mg[i].size;
    next[i].crc  = mg[i].crc;
    next[i].rm   = false;
  }
  // 새 묶음에 없는 앞 판 버퍼 · 바뀐 것은 버린다 (목록을 다시 만든 뒤에 비운다)
  for (int k = 0; k < ram_cnt; k++)
  {
    bool keep = false;
    for (int i = 0; i < n && !keep; i++)
      keep = next[i].buf == ram[k].buf;
    if (!keep)
      gcPush(ram[k].buf);
  }
  if (old < 0)                                     // 다른 게임 — 저장도 새로
  {
    memFree(ram_save);
    ram_save     = NULL;
    ram_save_len = 0;
  }
  memcpy(ram, next, sizeof(sfile_t) * (size_t)n);
  ram_cnt    = n;
  ram_loaded = true;
  snprintf(ram_dir, sizeof(ram_dir), "%s", stage_dir);
  // 모은 버퍼는 이제 RAM 묶음 것 — stage 에서 떼어 낸다 (지운 표시만 남은 것은 비운다)
  for (int i = 0; i < stage_cnt; i++)
    if (stage[i].rm)
      memFree(stage[i].buf);
  stage_cnt   = 0;
  stage_bytes = 0;
  stage_where = GAME_BUILTIN;
  *p_ms = millis() - t0;
  logPrintf("[OK] m42 store : ram %s %d files, %d KB\n", ram_dir, n, (int)(bytes / 1024));
  return CMD_OK;
}


// ── 바꾸기 ──

uint16_t storeStagePut(game_where_t where, const char *dir, const char *rel, uint8_t *buf, uint32_t size, uint32_t crc,
                       bool *p_commit, uint32_t *p_ms)
{
  sfile_t *s;
  uint16_t err = CMD_OK;
  int      old, n;
  uint32_t bytes;
  bool     is_cart = strcmp(rel, "cart.json") == 0;

  *p_commit = false;
  *p_ms     = 0;
  if (dir[0] == 0 || rel[0] == 0 || strlen(rel) >= STORE_NAME_MAX || strchr(dir, '/') != NULL)
  {
    memFree(buf);
    return ERR_FILE_BAD_ARG;
  }
  buf[size] = 0;
  const char *base = strrchr(rel, '/') ? strrchr(rel, '/') + 1 : rel;
  if (base[0] == '.' || strcmp(rel, "save.m42") == 0)   // 점 파일 · 저장은 넣지 않는다 (저장은 lfs · RAM)
  {
    memFree(buf);
    return CMD_OK;
  }

  storeLock();
  if (!stageOpen(where, dir))
  {
    storeUnlock();
    memFree(buf);
    return ERR_FILE_BAD_ARG;
  }
  if ((s = stageFind(rel)) != NULL)
  {
    stage_bytes -= s->size;
    memFree(s->buf);
  }
  else if (stage_cnt >= STORE_FILES_MAX)
  {
    storeUnlock();
    memFree(buf);
    return ERR_FILE_NO_SPACE;
  }
  else
  {
    s = &stage[stage_cnt++];
    snprintf(s->name, sizeof(s->name), "%s", rel);
  }
  s->buf  = buf;
  s->size = size;
  s->crc  = crc;
  s->rm   = false;
  stage_bytes += size;
  if (stage_bytes > STORE_STAGE_MAX)
    err = ERR_FILE_NO_MEM;

  if (err == CMD_OK && is_cart)                    // 게임 뿌리의 cart.json = 확정
  {
    *p_commit = true;
    old = storeFind(where, dir);
    if (gameRunningAt(where, dir))
      err = ERR_FILE_GAME_RUNNING;
    else if ((n = mergeBuild(old, where, &bytes)) < 0)
      err = ERR_FILE_NO_SPACE;
    else if (where == GAME_FLASH)
      err = flashCommit(old, n, p_ms);
    else
      err = ramCommit(old, n, bytes, p_ms);
    if (where == GAME_FLASH || err != CMD_OK)
      stageDrop();                                 // 실패하면 처음부터 (PC 가 다시 보낸다)
    last_ms = *p_ms;
  }
  storeUnlock();
  return err;
}

uint16_t storeStageRm(game_where_t where, const char *dir, const char *rel)
{
  sfile_t *s;

  if (dir[0] == 0 || rel[0] == 0 || strlen(rel) >= STORE_NAME_MAX)
    return ERR_FILE_BAD_ARG;
  storeLock();
  if (!stageOpen(where, dir))
  {
    storeUnlock();
    return ERR_FILE_BAD_ARG;
  }
  if ((s = stageFind(rel)) == NULL)
  {
    store_file_view_t v;
    int               g = storeFind(where, dir);
    if (g < 0 || !storeFileFind(where, g, rel, &v) || stage_cnt >= STORE_FILES_MAX)
    {
      storeUnlock();
      return ERR_FILE_NOT_FOUND;
    }
    s = &stage[stage_cnt++];
    snprintf(s->name, sizeof(s->name), "%s", rel);
    s->buf  = NULL;
    s->size = 0;
  }
  stage_bytes -= s->size;
  memFree(s->buf);
  s->buf  = NULL;
  s->size = 0;
  s->rm   = true;
  storeUnlock();
  return CMD_OK;
}

uint16_t storeRemove(game_where_t where, const char *dir)
{
  int      g;
  uint16_t err = CMD_OK;
  uint32_t t0 = millis();

  storeLock();
  if (stage_where == where && strcmp(stage_dir, dir) == 0)
    stageDrop();
  g = storeFind(where, dir);
  if (g < 0)
    err = ERR_FILE_NOT_FOUND;
  else if (gameRunningAt(where, dir))
    err = ERR_FILE_GAME_RUNNING;
  else if (where == GAME_FLASH)
  {
    if (!flashErase(fl[g].ofs, STORE_SECTOR))
      err = ERR_FILE_IO;
    flashScan();
  }
  else
  {
    for (int k = 0; k < ram_cnt; k++)
      gcPush(ram[k].buf);
    ram_cnt    = 0;
    ram_loaded = false;
    ram_dir[0] = 0;
    memFree(ram_save);
    ram_save     = NULL;
    ram_save_len = 0;
  }
  last_ms = millis() - t0;
  storeUnlock();
  logPrintf("[%s] m42 store : rm %s %s, %d ms\n", err == CMD_OK ? "OK" : "E_", where == GAME_FLASH ? "flash" : "ram", dir,
            (int)last_ms);
  return err;
}


// ── RAM 저장 ──

const char *storeRamSave(size_t *p_len)
{
  *p_len = ram_save_len;
  return ram_save;
}

bool storeRamSaveSet(const char *data, size_t len)   // data NULL = 지운다
{
  char *p = NULL;

  if (data == NULL)
  {
    storeLock();
    memFree(ram_save);
    ram_save     = NULL;
    ram_save_len = 0;
    storeUnlock();
    return true;
  }
  if ((p = memMalloc(len + 1)) == NULL)
    return false;
  memcpy(p, data, len);
  p[len] = 0;
  storeLock();
  memFree(ram_save);
  ram_save     = p;
  ram_save_len = len;
  storeUnlock();
  return true;
}


void storeGetInfo(store_info_t *p)
{
  uint32_t free = 0, max = 0, ram_bytes = 0;

  memset(p, 0, sizeof(*p));
  storeLock();
  flashFindFree(0, &free, &max);
  for (int k = 0; k < ram_cnt; k++)
    ram_bytes += ram[k].size;
  p->flash_total = STORE_FLASH_SIZE;
  p->flash_free  = free * STORE_BLOCK;
  p->flash_max   = max * STORE_BLOCK;
  p->flash_games = (uint16_t)fl_cnt;
  p->stage_max   = STORE_STAGE_MAX;
  p->ram_max     = STORE_RAM_MAX;
  p->ram_used    = ram_bytes;
  p->ram_loaded  = ram_loaded;
  snprintf(p->ram_dir, sizeof(p->ram_dir), "%s", ram_dir);
  p->last_ms  = last_ms;
  p->erase_ms = erase_ms;
  p->write_ms = write_ms;
  storeUnlock();
}
