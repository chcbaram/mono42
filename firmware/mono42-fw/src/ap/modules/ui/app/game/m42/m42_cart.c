#include "m42_host.h"
#include "mem.h"
#include "service/storage/storage.h"
#include "ff.h"
#include "fs.h"
#include "ui/app/game/gb/gb_game.h"
#include "m42_store.h"
#include <strings.h>
#include <stdio.h>
#include <string.h>


/*
 * m42_cart — 카트 목록 (내장 + 플래시 + SD) 과 카트 파일 읽기 · 쓰기 (53, 64)
 *
 *   목록     [0, 내장 수) = 펌웨어에 박은 것 (m42_games.inc), 그 뒤 플래시에 설치한 것 (m42_store, 폴더 이름순),
 *            그 뒤 SD /games/<폴더>/cart.json 을 폴더 이름순으로. RAM 실행 게임은 목록 밖 M42_ENT_RAM 한 칸.
 *            플래시 · RAM 은 내장처럼 파일 표 (s_cart) 로 메모리를 바로 읽는다.
 *            m42EntScan() (게임 스레드) 이 SD 를 읽어 새 목록을 만든 뒤 잠금 안에서 한 번에 바꾼다.
 *            런처 · CLI 는 gameListLock() 으로 감싸 읽는다.
 *   파일     m42EntOpen(i) 뒤로 reader (require · save.m42) · writer (save.m42) · stream (음성) 이 그 카트를 본다.
 *            내장은 표에서, 없으면 SD /games/<id>/ (저장). SD 는 처음 읽을 때 PSRAM 에 통째로 올려 두고
 *            m42EntClose() 에서 비운다 (require 가 돌려받은 버퍼는 그때까지 유효해야 한다 — m42.h).
 *   저장     SD 게임: /games/<폴더>/save.m42. 내장 게임: 플래시 lfs save/<id>.m42 (SD 없이도 남는다).
 *            lfs 쓰기는 두 코어를 멈춰 (지우기가 끼면 수십 ms) 바로 쓰지 않고 RAM 에 모았다가
 *            일시정지 · 끝 · SAVE_QUIET_MS 동안 바뀌지 않았을 때만 쓴다 (m42EntSaveFlush). 머리 = 길이 · crc (nvs 와 같은 방식,
 *            닫을 때 한꺼번에 바뀐다).
 *   표지     카트의 cover (cart.json "cover", 내장은 cover.pbm) → 없으면 SD 게임은 찍어 둔 .cover.pbm
 *            (머리 주석에 진입 파일 크기 · 시각 — 게임이 바뀌면 다시 찍는다).
 *
 * 모두 게임 스레드에서 부른다 (목록 읽기만 다른 스레드도 잠금 안에서).
 */


#define SD_MAX          (M42_CART_MAX - 16)   // 플래시 + SD 게임 (내장 몫 16 을 뺀 나머지)
#define GAMES_DIR       "/games"
#define ROMS_DIR        "/roms"               // GB 롬 (56): /roms/gb/ 와, 11_game 처럼 /roms 바로 아래
#define ROMS_GB_DIR     "/roms/gb"
#define CART_JSON_MAX   4096
#define RFILE_MAX       24                    // 한 게임이 읽어 둘 파일 수
#define COVER_FILE      ".cover.pbm"          // 찍어 둔 표지 (studio 도구는 '.' 파일을 건너뛴다)
#define COVER_FILE_MAX  (GAME_COVER_STRIDE * GAME_COVER_H + 128)
#define SAVE_DIR        "save"                // lfs 안 내장 게임 저장 폴더
#define SAVE_MAGIC      0x5653344DU           // "M4SV"
#define SAVE_QUIET_MS   10000                 // 게임 중에는 이만큼 바뀌지 않았을 때만 lfs 에 쓴다

typedef struct
{
  uint32_t magic;
  uint32_t length;
  uint32_t crc;
} save_head_t;


typedef struct
{
  char   name[M42_ENT_STR];
  char  *buf;
  size_t len;
} rfile_t;


static m42_ent_t   ent[M42_CART_MAX] PSRAM_BSS;
static m42_ent_t   ram_ent PSRAM_BSS;           // RAM 실행 게임 (64)
static bool        ram_ok   = false;
static m42_ent_t   scan_tbl[SD_MAX] PSRAM_BSS;
static char        json_buf[CART_JSON_MAX + 1] PSRAM_BSS;
static uint8_t     cover_buf[COVER_FILE_MAX] PSRAM_BSS;
static volatile int      ent_cnt  = 0;
static int               bi_cnt   = 0;        // 내장 수
static volatile uint32_t ent_gen  = 0;
static osMutexId_t       h_lock   = NULL;

static int         cur      = -1;             // 열린 카트
static bool        cur_save = false;          // 저장을 쓴다 (측정은 쓰지 않는다)
static rfile_t     rfile[RFILE_MAX];
static int         rfile_cnt = 0;
static FIL         rd_file;
static FIL         st_file;                   // 음성 stream 이 열어 둔 파일
static char        st_path[STORAGE_PATH_MAX];
static bool        st_open = false;
static char        path_buf[STORAGE_PATH_MAX];
static char       *save_buf  = NULL;         // 내장 게임 저장 (PSRAM). 읽었거나 받은 것
static uint32_t    save_len  = 0;
static bool        save_dirty = false;
static uint32_t    save_ms   = 0;             // 마지막으로 받은 때
static uint32_t    save_cnt  = 0;             // lfs 에 쓴 횟수
static uint32_t    save_us   = 0;             // 마지막 lfs 쓰기 시간
static uint32_t    scan_ms  = 0;
static int         scan_err = 0;              // 마지막 읽기에서 건너뛴 폴더 (cart.json 이 없거나 깨짐)




// ── 목록 ──

static void entFromBuiltin(m42_ent_t *e, const m42_cart_t *c)
{
  memset(e, 0, sizeof(*e));
  e->builtin      = c;
  e->info.id      = c->id;
  e->info.title   = c->title;
  e->info.version = c->version;
  e->info.author  = c->author;
  e->info.where   = GAME_BUILTIN;
  snprintf(e->dir, sizeof(e->dir), "%s", c->id);
  snprintf(e->entry, sizeof(e->entry), "%s", c->files[0].name);
  snprintf(e->cover, sizeof(e->cover), "cover.pbm");
}

// SD · 플래시 · RAM 항목은 글자를 자기 안에 둔다. 표를 옮기면 (memcpy) 포인터를 다시 맞춘다 (where · kind 는 읽을 때 정한 그대로)
static void entFixPtr(m42_ent_t *e)
{
  e->info.id      = e->s_id;
  e->info.title   = e->s_title;
  e->info.version = e->s_version;
  e->info.author  = e->s_author;
  e->builtin      = NULL;
  if (e->info.where == GAME_FLASH || e->info.where == GAME_RAM)
  {
    e->s_cart.id      = e->s_id;
    e->s_cart.title   = e->s_title;
    e->s_cart.version = e->s_version;
    e->s_cart.author  = e->s_author;
    e->s_cart.files   = e->s_files;
    e->builtin        = &e->s_cart;
  }
}

bool m42EntInit(void)
{
  const osMutexAttr_t attr = {.name = "m42_list", .attr_bits = osMutexRecursive | osMutexPrioInherit};

  h_lock = osMutexNew(&attr);
  bi_cnt = m42CartCount();
  if (bi_cnt > M42_CART_MAX - SD_MAX)
    bi_cnt = M42_CART_MAX - SD_MAX;
  for (int i = 0; i < bi_cnt; i++)
    entFromBuiltin(&ent[i], m42CartGet(i));
  ent_cnt = bi_cnt;
  return h_lock != NULL;
}

void m42EntLock(void)
{
  if (h_lock != NULL)
    osMutexAcquire(h_lock, osWaitForever);
}

void m42EntUnlock(void)
{
  if (h_lock != NULL)
    osMutexRelease(h_lock);
}

int m42EntCount(void)
{
  return ent_cnt;
}

int m42EntBuiltinCount(void)
{
  return bi_cnt;
}

uint32_t m42EntGen(void)
{
  return ent_gen;
}

const m42_ent_t *m42EntGet(int i)
{
  if (i == M42_ENT_RAM)
    return ram_ok ? &ram_ent : NULL;
  return (i >= 0 && i < ent_cnt) ? &ent[i] : NULL;
}

int m42EntFindWhere(const char *id, game_where_t where)
{
  if (where == GAME_RAM)
    return (ram_ok && (id == NULL || id[0] == 0 || strcmp(ram_ent.info.id, id) == 0)) ? M42_ENT_RAM : -1;
  for (int i = 0; i < ent_cnt; i++)
  {
    if (strcmp(ent[i].info.id, id) == 0 && (where == GAME_WHERE_ANY || ent[i].info.where == where))
      return i;
  }
  return -1;
}

int m42EntFind(const char *id)
{
  for (int i = 0; i < ent_cnt; i++)
  {
    if (strcmp(ent[i].info.id, id) == 0)
      return i;
  }
  return -1;
}

// cart.json 에서 "key": "값" 하나 (깊이는 보지 않는다 — cart.json 은 평평하다). \uXXXX 는 UTF-8 로
static bool jsonStr(const char *js, const char *key, char *out, size_t n)
{
  char        pat[40];
  const char *p = js;

  snprintf(pat, sizeof(pat), "\"%s\"", key);
  while ((p = strstr(p, pat)) != NULL)
  {
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':')
      continue;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"')
      return false;                                // 글자가 아니다
    p++;

    size_t k = 0;
    while (*p != 0 && *p != '"' && k + 4 < n)
    {
      uint32_t c = (uint8_t)*p++;
      if (c == '\\' && *p != 0)
      {
        char e = *p++;
        switch (e)
        {
          case 'n': c = '\n'; break;
          case 't': c = '\t'; break;
          case 'r': c = '\r'; break;
          case 'b': c = '\b'; break;
          case 'f': c = '\f'; break;
          case 'u':
          {
            c = 0;
            for (int h = 0; h < 4 && *p != 0; h++, p++)
              c = c * 16 + (uint32_t)(*p <= '9' ? *p - '0' : (*p | 0x20) - 'a' + 10);
            if (c >= 0xD800 && c <= 0xDFFF)
              c = '?';                             // 대리 쌍은 넣지 않는다 (글꼴에 없다)
            break;
          }
          default: c = (uint8_t)e; break;          // \" \\ \/
        }
        if (c >= 0x800)      { out[k++] = (char)(0xE0 | (c >> 12)); out[k++] = (char)(0x80 | ((c >> 6) & 0x3F)); out[k++] = (char)(0x80 | (c & 0x3F)); }
        else if (c >= 0x80)  { out[k++] = (char)(0xC0 | (c >> 6)); out[k++] = (char)(0x80 | (c & 0x3F)); }
        else                 { out[k++] = (char)c; }
      }
      else
      {
        out[k++] = (char)c;
      }
    }
    out[k] = 0;
    return true;
  }
  return false;
}

static void cartFromJson(m42_ent_t *e, const char *json, const char *dir);

static int scanOne(const char *dir, m42_ent_t *e)
{
  uint32_t len = 0;

  memset(e, 0, sizeof(*e));
  snprintf(path_buf, sizeof(path_buf), GAMES_DIR "/%s/cart.json", dir);
  if (!storageLoad(path_buf, json_buf, CART_JSON_MAX, &len))
    return -1;
  json_buf[len] = 0;

  e->info.where = GAME_SD;
  cartFromJson(e, json_buf, dir);
  return 0;
}

// cart.json 글자 → 칸 (SD · 플래시 · RAM 이 같이 쓴다)
static void cartFromJson(m42_ent_t *e, const char *json, const char *dir)
{
  snprintf(e->dir, sizeof(e->dir), "%s", dir);
  if (!jsonStr(json, "id", e->s_id, sizeof(e->s_id)) || e->s_id[0] == 0)
    snprintf(e->s_id, sizeof(e->s_id), "%s", dir);
  if (!jsonStr(json, "title", e->s_title, sizeof(e->s_title)) || e->s_title[0] == 0)
    snprintf(e->s_title, sizeof(e->s_title), "%s", dir);
  if (!jsonStr(json, "version", e->s_version, sizeof(e->s_version)))
    snprintf(e->s_version, sizeof(e->s_version), "0.1.0");
  jsonStr(json, "author", e->s_author, sizeof(e->s_author));
  if (!jsonStr(json, "entry", e->entry, sizeof(e->entry)) || e->entry[0] == 0)
    snprintf(e->entry, sizeof(e->entry), "main.lua");
  jsonStr(json, "cover", e->cover, sizeof(e->cover));
  entFixPtr(e);
}

static bool isGbFile(const char *name, bool *p_cgb)
{
  const char *dot = strrchr(name, '.');

  if (name[0] == '.' || dot == NULL)
    return false;
  *p_cgb = strcasecmp(dot, ".gbc") == 0;
  return *p_cgb || strcasecmp(dot, ".gb") == 0;
}

// dir 의 *.gb · *.gbc 를 tbl[n..] 에 (이름순은 부르는 쪽). 같은 id 가 앞에 있으면 건너뛴다
static int scanRoms(const char *dir, m42_ent_t *tbl, int n, int max)
{
  DIR     d;
  FILINFO fno;
  bool    cgb;

  if (f_opendir(&d, dir) != FR_OK)
    return n;
  while (n < max && f_readdir(&d, &fno) == FR_OK && fno.fname[0] != 0)
  {
    m42_ent_t *e = &tbl[n];
    int        dup = 0;

    if ((fno.fattrib & AM_DIR) || !isGbFile(fno.fname, &cgb) || strlen(dir) + strlen(fno.fname) + 2 > M42_ENT_STR)
      continue;
    memset(e, 0, sizeof(*e));
    snprintf(e->dir, sizeof(e->dir), "%s/%s", dir, fno.fname);
    // id 는 31 자까지 (game_status_t · game_stat_t 의 id[32]), 이름은 확장자만 뺀 전체
    snprintf(e->s_title, sizeof(e->s_title), "%.*s", (int)(strrchr(fno.fname, '.') - fno.fname), fno.fname);
    snprintf(e->s_id, sizeof(e->s_id), "%.31s", e->s_title);
    snprintf(e->s_version, sizeof(e->s_version), "%s", cgb ? "GBC" : "GB");
    e->info.kind  = GAME_KIND_GB;
    e->info.where = GAME_SD;
    for (int k = 0; k < n && !dup; k++)
      dup = strcmp(tbl[k].s_id, e->s_id) == 0;
    if (!dup)
      n++;
  }
  f_closedir(&d);
  return n;
}

static void sortTbl(m42_ent_t *tbl, int from, int n, bool by_id)
{
  for (int i = from + 1; i < n; i++)
  {
    for (int k = i; k > from && strcmp(by_id ? tbl[k - 1].s_id : tbl[k - 1].dir, by_id ? tbl[k].s_id : tbl[k].dir) > 0; k--)
    {
      m42_ent_t t = tbl[k];
      tbl[k]      = tbl[k - 1];
      tbl[k - 1]  = t;
    }
  }
}

// 플래시 · RAM 게임 하나 → 칸 (파일 표는 PSRAM 에 새로, entry 가 files[0]). 잠금 (storeLock) 안에서
static bool storeEnt(game_where_t where, int g, m42_ent_t *e)
{
  store_file_view_t v;
  int               n = storeFileCount(where, g), k = 1;

  memset(e, 0, sizeof(*e));
  if (n <= 0 || !storeFileFind(where, g, "cart.json", &v) || (e->s_files = memMalloc(sizeof(m42_file_t) * (n + 1))) == NULL)
    return false;
  e->info.where = where;
  cartFromJson(e, (const char *)v.data, storeDir(where, g));
  if (e->cover[0] == 0)
    snprintf(e->cover, sizeof(e->cover), "cover.pbm");      // 내장과 같이 (없으면 찍는다)
  if (!storeFileFind(where, g, e->entry, &v))
  {
    logPrintf("[E_] m42 %s %s: no entry %s\n", where == GAME_FLASH ? "flash" : "ram", e->dir, e->entry);
    memFree(e->s_files);
    e->s_files = NULL;
    return false;
  }
  e->s_files[0] = (m42_file_t){v.name, (const char *)v.data, (const char *)v.data + v.size};
  for (int i = 0; i < n; i++)
  {
    if (storeFile(where, g, i, &v) && strcmp(v.name, e->entry) != 0)
      e->s_files[k++] = (m42_file_t){v.name, (const char *)v.data, (const char *)v.data + v.size};
  }
  e->s_files[k] = (m42_file_t){NULL, NULL, NULL};
  entFixPtr(e);
  return true;
}

int m42EntScan(void (*on_swap)(void))
{
  DIR      dir;
  FILINFO  fno;
  int      n = 0, nf = 0;
  uint32_t t0 = millis();
  void    *old_files[M42_CART_MAX + 1];
  int      old_n = 0;
  m42_ent_t ram_new;
  bool      ram_new_ok = false;

  scan_err = 0;
  // 플래시에 설치한 것 (폴더 이름순) · RAM 묶음 (64)
  storeLock();
  for (int g = 0; g < storeCount(GAME_FLASH) && n < SD_MAX; g++)
    if (storeEnt(GAME_FLASH, g, &scan_tbl[n]))
      n++;
  sortTbl(scan_tbl, 0, n, false);
  nf = n;
  if (storeCount(GAME_RAM) > 0)
    ram_new_ok = storeEnt(GAME_RAM, 0, &ram_new);
  storeUnlock();

  if (storageIsReady() && f_opendir(&dir, GAMES_DIR) == FR_OK)
  {
    while (n < SD_MAX && f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != 0)
    {
      if (!(fno.fattrib & AM_DIR) || fno.fname[0] == '.' || strlen(fno.fname) >= M42_ENT_STR)
        continue;
      if (scanOne(fno.fname, &scan_tbl[n]) == 0)   // (플래시 칸 뒤에)
        n++;
      else
        scan_err++;                                // cart.json 이 없다 (저장만 있는 내장 게임 폴더 등)
    }
    f_closedir(&dir);
  }

  // 폴더 이름순 (끼워 넣기 — 많아야 수십 개), 그 뒤에 GB 롬 이름순
  sortTbl(scan_tbl, nf, n, false);
  if (storageIsReady())
  {
    int n0 = n;
    n = scanRoms(ROMS_GB_DIR, scan_tbl, n, SD_MAX);
    n = scanRoms(ROMS_DIR, scan_tbl, n, SD_MAX);
    sortTbl(scan_tbl, n0, n, true);
  }

  m42EntLock();
  for (int i = bi_cnt; i < ent_cnt; i++)            // 앞 목록의 파일 표 (바꾼 뒤에 비운다 — 도는 게임은 없다)
    if (ent[i].s_files != NULL)
      old_files[old_n++] = ent[i].s_files;
  if (ram_ok && ram_ent.s_files != NULL)
    old_files[old_n++] = ram_ent.s_files;
  for (int i = 0; i < n; i++)
  {
    ent[bi_cnt + i] = scan_tbl[i];
    entFixPtr(&ent[bi_cnt + i]);
  }
  ent_cnt = bi_cnt + n;
  ram_ok  = ram_new_ok;
  if (ram_ok)
  {
    ram_ent = ram_new;
    entFixPtr(&ram_ent);
  }
  ent_gen++;
  if (on_swap != NULL)
    on_swap();
  m42EntUnlock();
  for (int i = 0; i < old_n; i++)
    memFree(old_files[i]);
  storeGc();                                        // RAM 묶음에서 버린 파일 (이제 아무도 안 본다)

  scan_ms = millis() - t0;
  logPrintf("[OK] m42 scan : %d flash, %d sd games, %d skipped%s, %d ms\n", nf, n - nf, scan_err, ram_ok ? ", ram 1" : "",
            (int)scan_ms);
  return n;
}

void m42EntScanInfo(uint32_t *p_ms, int *p_skip)
{
  *p_ms   = scan_ms;
  *p_skip = scan_err;
}


// ── 열린 카트의 파일 ──

static const m42_file_t *builtinFile(const m42_ent_t *e, const char *name)
{
  if (e->builtin == NULL)
    return NULL;
  for (const m42_file_t *f = e->builtin->files; f->name != NULL; f++)
  {
    if (strcmp(f->name, name) == 0)
      return f;
  }
  return NULL;
}

// "/games/<폴더>/<path>". ".." 이나 너무 긴 이름은 거절 (카트 밖으로 나가지 않게)
static bool sdPath(const m42_ent_t *e, const char *path, char *out, size_t n)
{
  if (path == NULL || path[0] == 0 || path[0] == '/' || strstr(path, "..") != NULL)
    return false;
  return snprintf(out, n, GAMES_DIR "/%s/%s", e->dir, path) < (int)n;
}

void m42EntOpen(int i, bool can_save)
{
  m42EntClose();
  cur      = m42EntGet(i) != NULL ? i : -1;       // RAM 칸 (M42_ENT_RAM) 은 목록 밖 번호 (64)
  cur_save = can_save;
}

int m42EntCurrent(void)
{
  return cur;
}

void m42EntClose(void)
{
  m42EntSaveFlush(true);
  memFree(save_buf);
  save_buf = NULL;
  save_len = 0;
  for (int k = 0; k < rfile_cnt; k++)
    memFree(rfile[k].buf);
  rfile_cnt = 0;
  if (st_open)
    f_close(&st_file);
  st_open = false;
  cur     = -1;
}

// SD 파일을 통째로 PSRAM 에 (끝에 0 하나 더 — Lua 소스로 바로 쓴다)
static char *sdReadAll(const char *full, size_t *p_len)
{
  FSIZE_t size;
  UINT    got = 0;
  char   *buf;

  if (!storageIsReady() || f_open(&rd_file, full, FA_READ) != FR_OK)
    return NULL;
  size = f_size(&rd_file);
  if (size > 4 * 1024 * 1024 || (buf = memMalloc((uint32_t)size + 1)) == NULL)
  {
    f_close(&rd_file);
    return NULL;
  }
  if (f_read(&rd_file, buf, (UINT)size, &got) != FR_OK || got != size)
  {
    f_close(&rd_file);
    memFree(buf);
    return NULL;
  }
  f_close(&rd_file);
  buf[size] = 0;
  *p_len    = (size_t)size;
  return buf;
}

// ── 내장 게임 저장 (lfs) ──

static void savePathId(const char *id, char *out, size_t n)
{
  snprintf(out, n, SAVE_DIR "/%s.m42", id);
}

static void savePath(const m42_ent_t *e, char *out, size_t n)
{
  savePathId(e->info.id, out, n);
}

// lfs save/<id>.m42 에 머리 + 내용. 닫을 때 한꺼번에 바뀐다 (앞 저장은 남는다)
static bool saveWriteLfs(const char *id, const void *data, uint32_t len)
{
  fs_t        file;
  save_head_t head;
  char        name[M42_ENT_STR + 16];
  bool        ok;

  savePathId(id, name, sizeof(name));
  if (!fsIsDir(SAVE_DIR))
    fsMakeDir(SAVE_DIR);
  head.magic  = SAVE_MAGIC;
  head.length = len;
  head.crc    = lfs_crc(0xFFFFFFFF, data, len);
  ok = fsFileOpen(&file, name);
  if (ok)
  {
    ok = fsFileWrite(&file, (uint8_t *)&head, sizeof(head)) == sizeof(head) &&
         fsFileWrite(&file, (uint8_t *)data, len) == (int32_t)len;
    ok = fsFileClose(&file) && ok;
  }
  return ok;
}

// lfs 저장의 머리를 읽는다. 없거나 깨졌으면 false
static bool saveHeadLfs(const char *id, save_head_t *p_head, fs_t *p_file)
{
  char name[M42_ENT_STR + 16];

  savePathId(id, name, sizeof(name));
  if (!fsIsExist(name) || !fsFileOpen(p_file, name))
    return false;
  if (fsFileRead(p_file, (uint8_t *)p_head, sizeof(*p_head)) == sizeof(*p_head) && p_head->magic == SAVE_MAGIC &&
      p_head->length <= M42_SAVE_MAX)
    return true;
  fsFileClose(p_file);
  return false;
}

// lfs 에서 읽어 save_buf 에 (한 번). 없거나 깨졌으면 NULL — 새 게임
static const char *saveLoad(const m42_ent_t *e, size_t *len)
{
  fs_t        file;
  save_head_t head;
  char        name[M42_ENT_STR + 16];
  char       *p;

  if (save_buf != NULL)
  {
    *len = save_len;
    return save_buf;
  }
  if (e->info.where == GAME_RAM)                   // RAM 실행 게임은 RAM 에만 (64)
  {
    size_t      n;
    const char *src = storeRamSave(&n);
    if (src == NULL || (p = memMalloc(n + 1)) == NULL)
      return NULL;
    memcpy(p, src, n);
    p[n]     = 0;
    save_buf = p;
    save_len = n;
    *len     = n;
    return save_buf;
  }
  savePath(e, name, sizeof(name));
  if (!fsIsExist(name) || !fsFileOpen(&file, name))
    return NULL;
  p = NULL;
  if (fsFileRead(&file, (uint8_t *)&head, sizeof(head)) == sizeof(head) && head.magic == SAVE_MAGIC &&
      head.length <= M42_SAVE_MAX && (p = memMalloc(head.length + 1)) != NULL)
  {
    if (fsFileRead(&file, (uint8_t *)p, head.length) != (int32_t)head.length || lfs_crc(0xFFFFFFFF, p, head.length) != head.crc)
    {
      logPrintf("[E_] m42 save %s: broken\n", name);
      memFree(p);
      p = NULL;
    }
  }
  fsFileClose(&file);
  if (p == NULL)
    return NULL;
  p[head.length] = 0;
  save_buf = p;
  save_len = head.length;
  *len     = save_len;
  return save_buf;
}

// 모아 둔 저장을 lfs 에. force = 일시정지 · 끝 (아니면 SAVE_QUIET_MS 동안 조용할 때만)
void m42EntSaveFlush(bool force)
{
  const m42_ent_t *e = m42EntGet(cur);
  char             name[M42_ENT_STR + 16];
  bool             ok;
  uint32_t         t0;

  if (!save_dirty || e == NULL || e->builtin == NULL || (!force && millis() - save_ms < SAVE_QUIET_MS))
    return;
  save_dirty = false;
  t0 = micros();
  savePath(e, name, sizeof(name));
  if (e->info.where == GAME_RAM)
  {
    snprintf(name, sizeof(name), "ram");
    ok = storeRamSaveSet(save_buf, save_len);
  }
  else
    ok = saveWriteLfs(e->info.id, save_buf, save_len);
  save_us = micros() - t0;
  save_cnt++;
  logPrintf("[%s] m42 save %s %d B, %d us\n", ok ? "OK" : "E_", name, (int)save_len, (int)save_us);
}

void m42EntSaveInfo(uint32_t *p_cnt, uint32_t *p_us, bool *p_dirty)
{
  *p_cnt   = save_cnt;
  *p_us    = save_us;
  *p_dirty = save_dirty;
}

const char *m42EntRead(const char *path, size_t *len)
{
  const m42_ent_t  *e = m42EntGet(cur);
  const m42_file_t *f;
  char             *buf;
  size_t            n;

  if (e == NULL || path == NULL)
    return NULL;
  if ((f = builtinFile(e, path)) != NULL)
  {
    *len = (size_t)(f->end - f->src);
    return f->src;
  }
  if (e->builtin != NULL)                          // 내장 게임은 표에 없는 것 중 저장만 (lfs)
    return strcmp(path, M42_SAVE_FILE) == 0 ? saveLoad(e, len) : NULL;
  for (int k = 0; k < rfile_cnt; k++)
  {
    if (strcmp(rfile[k].name, path) == 0)
    {
      *len = rfile[k].len;
      return rfile[k].buf;
    }
  }
  if (rfile_cnt >= RFILE_MAX || strlen(path) >= M42_ENT_STR || !sdPath(e, path, path_buf, sizeof(path_buf)))
    return NULL;
  if ((buf = sdReadAll(path_buf, &n)) == NULL)
    return NULL;
  snprintf(rfile[rfile_cnt].name, sizeof(rfile[rfile_cnt].name), "%s", path);
  rfile[rfile_cnt].buf = buf;
  rfile[rfile_cnt].len = n;
  rfile_cnt++;
  *len = n;
  return buf;
}

// 경로의 폴더를 차례로 만든다 ("/games/x/data/a.lua" → /games, /games/x, /games/x/data)
static void sdMakeDirs(const char *full)
{
  char d[STORAGE_PATH_MAX];

  for (const char *p = strchr(full + 1, '/'); p != NULL; p = strchr(p + 1, '/'))
  {
    size_t l = (size_t)(p - full);
    if (l >= sizeof(d))
      return;
    memcpy(d, full, l);
    d[l] = 0;
    f_mkdir(d);                                    // 있으면 FR_EXIST — 괜찮다
  }
}

int m42EntWrite(const char *path, const char *data, size_t len)
{
  const m42_ent_t *e = m42EntGet(cur);

  if (e != NULL && e->builtin != NULL)
  {
    char *p;
    if (!cur_save || strcmp(path, M42_SAVE_FILE) != 0 || (p = memMalloc(len ? len : 1)) == NULL)
      return -1;
    memcpy(p, data, len);
    memFree(save_buf);
    save_buf   = p;
    save_len   = len;
    save_dirty = true;
    save_ms    = millis();
    return 0;
  }
  if (e == NULL || !cur_save || !storageIsReady() || !sdPath(e, path, path_buf, sizeof(path_buf)))
    return -1;
  sdMakeDirs(path_buf);
  return storageSave(path_buf, data, (uint32_t)len) ? 0 : -1;
}

int m42EntStream(const char *path, uint32_t offset, void *buf, uint32_t len)
{
  const m42_ent_t  *e = m42EntGet(cur);
  const m42_file_t *f;
  UINT              got = 0;

  if (e == NULL)
    return -1;
  if ((f = builtinFile(e, path)) != NULL)
  {
    uint32_t size = (uint32_t)(f->end - f->src);
    if (offset >= size)
      return 0;
    if (len > size - offset)
      len = size - offset;
    memcpy(buf, f->src + offset, len);
    return (int)len;
  }
  if (!sdPath(e, path, path_buf, sizeof(path_buf)))
    return -1;
  if (!st_open || strcmp(st_path, path_buf) != 0)
  {
    if (st_open)
      f_close(&st_file);
    st_open = storageIsReady() && f_open(&st_file, path_buf, FA_READ) == FR_OK;
    if (!st_open)
      return -1;
    snprintf(st_path, sizeof(st_path), "%s", path_buf);
  }
  if (f_lseek(&st_file, offset) != FR_OK || f_read(&st_file, buf, len, &got) != FR_OK)
    return -1;
  return (int)got;
}


// ── 표지 ──

// PBM 머리의 숫자 하나. 빈칸 · 줄바꿈 · '#' 주석은 건너뛴다 (PBM 규칙)
static int pbmNumber(const char **pp, const char *end)
{
  const char *p = *pp;
  int         v = -1;

  while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '#'))
  {
    if (*p == '#')
      while (p < end && *p != '\n') p++;
    else
      p++;
  }
  while (p < end && *p >= '0' && *p <= '9' && v < 100000)
    v = (v < 0 ? 0 : v * 10) + (*p++ - '0');
  *pp = p;
  return v;
}

// cover.pbm (PBM P4, 200 × 150, 1 = 검정, MSB 왼쪽 — 기기 형식 그대로) 를 dst 에. 크기가 다르면 false (00-context 2026-12-18)
bool m42CoverFromPbm(uint8_t *dst, const char *src, const char *end)
{
  const char *p    = src;
  size_t      size = GAME_COVER_STRIDE * GAME_COVER_H;

  if (end - p < 2 || p[0] != 'P' || p[1] != '4')
    return false;
  p += 2;
  if (pbmNumber(&p, end) != GAME_COVER_W || pbmNumber(&p, end) != GAME_COVER_H)
    return false;
  if (p >= end)
    return false;
  p++;                                               // 머리 끝의 빈칸 하나
  if ((size_t)(end - p) < size)
    return false;
  memcpy(dst, p, size);                              // 200 / 8 = 25 B 라 줄 끝 채움이 없다
  return true;
}

// 찍은 표지가 어느 판의 것인지: 진입 파일의 크기 · 날짜 · 시각
static bool coverStamp(const m42_ent_t *e, char *out, size_t n)
{
  FILINFO fno;

  if (!sdPath(e, e->entry, path_buf, sizeof(path_buf)) || f_stat(path_buf, &fno) != FR_OK)
    return false;
  snprintf(out, n, "P4\n# m42 %lu %04X%04X\n%d %d\n", (unsigned long)fno.fsize, fno.fdate, fno.ftime,
           GAME_COVER_W, GAME_COVER_H);
  return true;
}

// 카트 표지 → 찍어 둔 표지 순. how: 1 = 카트의 cover, 2 = 찍어 둔 것
bool m42EntCoverLoad(int i, uint8_t *dst, int *how)
{
  const m42_ent_t  *e = m42EntGet(i);
  const m42_file_t *f;
  uint32_t          len = 0;
  char              head[64];

  *how = 0;
  if (e == NULL || e->info.kind == GAME_KIND_GB)             // GB 는 표지 파일이 없다 — 늘 찍는다
    return false;
  if (e->builtin != NULL)
  {
    if ((f = builtinFile(e, e->cover)) != NULL && m42CoverFromPbm(dst, f->src, f->end))
      *how = 1;
    else if (f != NULL)
      logPrintf("[W_] m42 cover %s: %s is not P4 %dx%d, taking one\n", e->info.id, e->cover, GAME_COVER_W, GAME_COVER_H);
    return *how != 0;
  }

  if (e->cover[0] != 0 && sdPath(e, e->cover, path_buf, sizeof(path_buf)) &&
      storageLoad(path_buf, cover_buf, sizeof(cover_buf), &len))
  {
    if (m42CoverFromPbm(dst, (const char *)cover_buf, (const char *)cover_buf + len))
    {
      *how = 1;
      return true;
    }
    logPrintf("[W_] m42 cover %s: %s is not P4 %dx%d, taking one\n", e->info.id, e->cover, GAME_COVER_W, GAME_COVER_H);
  }
  if (coverStamp(e, head, sizeof(head)) && sdPath(e, COVER_FILE, path_buf, sizeof(path_buf)) &&
      storageLoad(path_buf, cover_buf, sizeof(cover_buf), &len) &&
      len >= strlen(head) && memcmp(cover_buf, head, strlen(head)) == 0 &&
      m42CoverFromPbm(dst, (const char *)cover_buf, (const char *)cover_buf + len))
  {
    *how = 2;
    return true;
  }
  return false;
}

// 찍은 표지를 SD 게임 폴더에 남긴다 (다음 부팅부터 찍지 않는다)
bool m42EntCoverSave(int i, const uint8_t *cover)
{
  const m42_ent_t *e = m42EntGet(i);
  char             head[64];
  size_t           hl, size = GAME_COVER_STRIDE * GAME_COVER_H;

  if (e == NULL || e->builtin != NULL || e->info.kind == GAME_KIND_GB || !storageIsReady() || !coverStamp(e, head, sizeof(head)))
    return false;
  hl = strlen(head);
  memcpy(cover_buf, head, hl);
  memcpy(cover_buf + hl, cover, size);
  if (!sdPath(e, COVER_FILE, path_buf, sizeof(path_buf)))
    return false;
  return storageSave(path_buf, cover_buf, (uint32_t)(hl + size));
}


// ── 기기 게임 관리 (61) — cmd 스레드가 부른다. 도는 게임은 부르는 쪽이 막는다 ──

// cmd 스레드만 쓴다. FILINFO 는 긴 이름이라 ~290 B — cmd 스레드 스택 (2 KB) 에 단계마다 올리지 않는다.
// 재귀 전에 이름을 path 에 옮기므로 단계끼리 같이 써도 된다
static FILINFO item_fi;
static char    item_path[STORAGE_PATH_MAX];

// SD 폴더 안 파일 크기 합 (점 파일 · save.m42 빼고 — 게임 크기). 깊이 4 까지
static uint32_t sdDirSize(char *path, size_t n, int depth)
{
  DIR      dir;
  FILINFO *p_fi = &item_fi;
  uint32_t sum = 0;
  size_t   l   = strlen(path);

  if (depth > 4 || f_opendir(&dir, path) != FR_OK)
    return 0;
  while (f_readdir(&dir, p_fi) == FR_OK && p_fi->fname[0] != 0)
  {
    if (p_fi->fname[0] == '.' || strcmp(p_fi->fname, M42_SAVE_FILE) == 0)
      continue;
    if (p_fi->fattrib & AM_DIR)
    {
      if (snprintf(path + l, n - l, "/%s", p_fi->fname) < (int)(n - l))
        sum += sdDirSize(path, n, depth + 1);
      path[l] = 0;
    }
    else
    {
      sum += (uint32_t)p_fi->fsize;
    }
  }
  f_closedir(&dir);
  return sum;
}

bool m42EntItem(int i, game_item_t *p)
{
  const m42_ent_t *e;
  char            *path = item_path;
  const size_t     path_n = sizeof(item_path);
  bool             builtin;

  memset(p, 0, sizeof(*p));
  m42EntLock();
  e = m42EntGet(i);
  if (e == NULL)
  {
    m42EntUnlock();
    return false;
  }
  p->where = e->info.where;
  snprintf(p->id,      sizeof(p->id),      "%s", e->info.id);
  snprintf(p->title,   sizeof(p->title),   "%s", e->info.title);
  snprintf(p->version, sizeof(p->version), "%s", e->info.version);
  snprintf(p->dir,     sizeof(p->dir),     "%s", e->info.where == GAME_BUILTIN ? "" : e->dir);
  p->kind = e->info.kind;
  builtin = e->builtin != NULL;
  if (builtin)
  {
    for (const m42_file_t *f = e->builtin->files; f->name != NULL; f++)
      p->size += (uint32_t)(f->end - f->src);
  }
  m42EntUnlock();

  p->save_size = -1;
  if (p->where == GAME_RAM)
  {
    size_t n;
    if (storeRamSave(&n) != NULL)
      p->save_size = (int32_t)n;
  }
  else if (builtin)
  {
    fs_t        file;
    save_head_t head;
    if (saveHeadLfs(p->id, &head, &file))
    {
      p->save_size = (int32_t)head.length;
      fsFileClose(&file);
    }
  }
  else if (storageIsReady() && p->kind == GAME_KIND_GB)
  {
    if (f_stat(p->dir, &item_fi) == FR_OK)
      p->size = (uint32_t)item_fi.fsize;
    gbGameSavePath(p->dir, path, path_n);
    if (f_stat(path, &item_fi) == FR_OK)
      p->save_size = (int32_t)item_fi.fsize;
  }
  else if (storageIsReady())
  {
    snprintf(path, path_n, GAMES_DIR "/%s", p->dir);
    p->size = sdDirSize(path, path_n, 0);
    snprintf(path, path_n, GAMES_DIR "/%s/" M42_SAVE_FILE, p->dir);
    if (f_stat(path, &item_fi) == FR_OK)
      p->save_size = (int32_t)item_fi.fsize;
  }
  return true;
}

// 저장 내용 (내장 = lfs 머리를 뗀 것, SD = save.m42). 길이, 없으면 -1, 읽기 실패 -2
// SD 게임 저장 자리: /games/<dir>/save.m42, GB 는 롬 옆 <이름>.sav
static void itemSavePath(const game_item_t *it, char *out, size_t n)
{
  if (it->kind == GAME_KIND_GB)
    gbGameSavePath(it->dir, out, n);
  else
    snprintf(out, n, GAMES_DIR "/%s/" M42_SAVE_FILE, it->dir);
}

int32_t m42EntSaveGet(const char *id, uint8_t *buf, uint32_t max)
{
  game_item_t it;
  int         i = m42EntFind(id);

  if (i < 0 || !m42EntItem(i, &it))
    return -1;
  if (it.where == GAME_BUILTIN || it.where == GAME_FLASH)   // lfs save/<id>.m42
  {
    fs_t        file;
    save_head_t head;
    int32_t     ret = -1;

    if (!saveHeadLfs(id, &head, &file))
      return -1;
    if (head.length <= max && fsFileRead(&file, buf, head.length) == (int32_t)head.length &&
        lfs_crc(0xFFFFFFFF, buf, head.length) == head.crc)
      ret = (int32_t)head.length;
    else
      ret = -2;
    fsFileClose(&file);
    return ret;
  }
  else
  {
    char     path[STORAGE_PATH_MAX];
    uint32_t len;

    if (it.save_size < 0)
      return -1;
    itemSavePath(&it, path, sizeof(path));
    return storageLoad(path, buf, max, &len) ? (int32_t)len : -2;
  }
}

bool m42EntSavePut(const char *id, const uint8_t *data, uint32_t len)
{
  game_item_t it;
  int         i = m42EntFind(id);

  if (i < 0 || len > GAME_SAVE_MAX || !m42EntItem(i, &it))
    return false;
  if (it.where == GAME_BUILTIN || it.where == GAME_FLASH)
    return saveWriteLfs(id, data, len);

  char path[STORAGE_PATH_MAX];
  itemSavePath(&it, path, sizeof(path));
  return storageSave(path, data, len);
}

// 없으면 true (지울 것이 없다)
bool m42EntSaveDel(const char *id)
{
  game_item_t it;
  int         i = m42EntFind(id);

  if (i < 0 || !m42EntItem(i, &it))
    return false;
  return m42EntSaveDelItem(&it);
}

// 칸 그대로 (같은 id 가 내장 · FLASH · SD 에 있어도 그 칸의 저장만, 64 런처 관리 메뉴)
bool m42EntSaveDelItem(const game_item_t *it)
{
  char path[STORAGE_PATH_MAX];

  if (it->where == GAME_RAM)
  {
    storeRamSaveSet(NULL, 0);
    return true;
  }
  if (it->where == GAME_BUILTIN || it->where == GAME_FLASH)
  {
    savePathId(it->id, path, sizeof(path));
    return !fsIsExist(path) || fsFileDel(path);
  }
  itemSavePath(it, path, sizeof(path));
  FRESULT fr = f_unlink(path);
  if (it->kind == GAME_KIND_GB)                     // 상태 저장 <이름>.st1 도 (V261220R2). 없으면 그만
  {
    char st[STORAGE_PATH_MAX];
    FRESULT fs;

    gbGameStatePath(it->dir, st, sizeof(st));
    fs = f_unlink(st);
    if (fs != FR_OK && fs != FR_NO_FILE)
      return false;
  }
  return fr == FR_OK || fr == FR_NO_FILE;
}
