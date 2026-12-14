#include "sqlite3.h"
#include <caml/alloc.h>
#include <caml/fail.h>
#include <caml/mlvalues.h>
#include <solo5.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* No host filesystem. SQLite uses its memory pager; the host publishes a
 * complete candidate block volume only after the guest finishes successfully.
 */
#define SECTOR 512
#define MAX_DB (8 * 1024 * 1024)
#define MAX_RESULT (256 * 1024)
static sqlite3 *db;
static solo5_handle_t volume;
static int write_mode;
static unsigned char seed[64];
static int time_now(sqlite3_vfs *v, double *t) {
  *t = 2440587.5 + (double)solo5_clock_wall() / 86400000000000.0;
  return SQLITE_OK;
}
static int random_bytes(sqlite3_vfs *v, int n, char *buf) {
  int used = n < sizeof(seed) ? n : sizeof(seed);
  memcpy(buf, seed, used);
  return used;
}
/* The memory pager handles database pages. Reject filesystem operations if
 * SQLite requests a disk-backed journal or a named temporary file. */
static int no_open(sqlite3_vfs *v, const char *path, sqlite3_file *file,
                   int flags, int *out) {
  file->pMethods = NULL;
  return SQLITE_CANTOPEN;
}
static int no_delete(sqlite3_vfs *v, const char *path, int sync) {
  return SQLITE_READONLY;
}
static int no_access(sqlite3_vfs *v, const char *path, int mode, int *out) {
  *out = 0;
  return SQLITE_OK;
}
static int no_path(sqlite3_vfs *v, const char *path, int size, char *out) {
  return SQLITE_CANTOPEN;
}
static int no_sleep(sqlite3_vfs *v, int microseconds) { return 0; }
static sqlite3_vfs vfs = {.iVersion = 1,
                          .szOsFile = sizeof(sqlite3_file),
                          .xOpen = no_open,
                          .xDelete = no_delete,
                          .xAccess = no_access,
                          .xFullPathname = no_path,
                          .xSleep = no_sleep,
                          .mxPathname = 128,
                          .zName = "volume",
                          .xRandomness = random_bytes,
                          .xCurrentTime = time_now};
int sqlite3_os_init(void) { return sqlite3_vfs_register(&vfs, 1); }
int sqlite3_os_end(void) { return SQLITE_OK; }

static uint32_t size_header(const unsigned char *b) {
  return b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
         ((uint32_t)b[3] << 24);
}
static solo5_handle_t device(const char *name, uint64_t capacity) {
  solo5_handle_t h;
  struct solo5_block_info info;
  if (solo5_block_acquire(name, &h, &info) != SOLO5_R_OK ||
      info.block_size != SECTOR || info.capacity < capacity)
    caml_failwith("invalid block volume");
  return h;
}
static void block(solo5_handle_t h, unsigned offset, void *buf, int write) {
  if ((write ? solo5_block_write(h, offset, buf, SECTOR)
             : solo5_block_read(h, offset, buf, SECTOR)) != SOLO5_R_OK)
    caml_failwith("block I/O failed");
}
CAMLprim value db_request(value unused) {
  unsigned char header[SECTOR];
  solo5_handle_t h = device("request", SECTOR);
  block(h, 0, header, 0);
  unsigned len = size_header(header);
  if (!len || len > 65536 || header[4] > 1)
    caml_failwith("invalid request frame");
  write_mode = header[4];
  memcpy(seed, header + 5, sizeof(seed));
  value result = caml_alloc_string(len);
  for (unsigned i = 0; i < len; i += SECTOR) {
    block(h, SECTOR + i, header, 0);
    memcpy(Bytes_val(result) + i, header, len - i < SECTOR ? len - i : SECTOR);
  }
  return result;
}
CAMLprim value db_writable(value unused) { return Val_bool(write_mode); }
CAMLprim value db_open(value unused) {
  unsigned char header[SECTOR];
  volume = device("database", MAX_DB + SECTOR);
  block(volume, 0, header, 0);
  unsigned n = size_header(header);
  if (n > MAX_DB || n % SECTOR)
    caml_failwith("invalid database volume");
  if (sqlite3_open(":memory:", &db) != SQLITE_OK)
    caml_failwith("cannot open memory database");
  if (n) {
    unsigned char *bytes = sqlite3_malloc64(n);
    if (!bytes)
      caml_failwith("database allocation failed");
    for (unsigned i = 0; i < n; i += SECTOR)
      block(volume, i + SECTOR, bytes + i, 0);
    unsigned flags = SQLITE_DESERIALIZE_FREEONCLOSE |
                     (write_mode ? SQLITE_DESERIALIZE_RESIZEABLE
                                 : SQLITE_DESERIALIZE_READONLY);
    if (sqlite3_deserialize(db, "main", bytes, n, n, flags) != SQLITE_OK)
      caml_failwith("cannot restore database");
  }
  sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, NULL);
  sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, NULL);
  return Val_unit;
}
static int authorize(void *p, int op, const char *a, const char *b,
                     const char *schema, const char *trigger) {
  switch (op) {
  case SQLITE_READ:
  case SQLITE_SELECT:
  case SQLITE_FUNCTION:
  case SQLITE_RECURSIVE:
    return SQLITE_OK;
  case SQLITE_INSERT:
  case SQLITE_UPDATE:
  case SQLITE_DELETE:
  case SQLITE_CREATE_TABLE:
  case SQLITE_DROP_TABLE:
  case SQLITE_ALTER_TABLE:
  case SQLITE_CREATE_INDEX:
  case SQLITE_DROP_INDEX:
  case SQLITE_REINDEX:
  case SQLITE_CREATE_VIEW:
  case SQLITE_DROP_VIEW:
  case SQLITE_CREATE_TRIGGER:
  case SQLITE_DROP_TRIGGER:
    return write_mode ? SQLITE_OK : SQLITE_DENY;
  default:
    return SQLITE_DENY;
  }
}
static void cell(sqlite3_str *out, char type, const unsigned char *bytes,
                 int n) {
  static const char hex[] = "0123456789abcdef";
  if (n > MAX_RESULT / 2 || sqlite3_str_length(out) + n * 2 + 2 > MAX_RESULT)
    caml_failwith("result too large");
  sqlite3_str_appendchar(out, 1, '\t');
  sqlite3_str_appendchar(out, 1, type);
  for (int i = 0; i < n; i++) {
    char pair[] = {hex[bytes[i] >> 4], hex[bytes[i] & 15]};
    sqlite3_str_append(out, pair, 2);
  }
}
CAMLprim value db_execute(value mode, value sql) {
  sqlite3_stmt *stmt = NULL;
  const char *tail, *start = String_val(sql);
  sqlite3_set_authorizer(db, authorize, NULL);
  if (strlen(start) != caml_string_length(sql) ||
      sqlite3_prepare_v2(db, start, -1, &stmt, &tail) != SQLITE_OK || !stmt)
    caml_failwith(sqlite3_errmsg(db));
  while (*tail == ' ' || *tail == '\n' || *tail == '\t' || *tail == '\r')
    tail++;
  if (*tail || (!Bool_val(mode) && !sqlite3_stmt_readonly(stmt)))
    caml_failwith("expected one authorized statement");
  sqlite3_str *out = sqlite3_str_new(db);
  sqlite3_str_appendall(out, "C");
  int cols = sqlite3_column_count(stmt);
  for (int i = 0; i < cols; i++) {
    const char *s = sqlite3_column_name(stmt, i);
    cell(out, 's', (const unsigned char *)s, strlen(s));
  }
  sqlite3_str_appendchar(out, 1, '\n');
  int rc;
  while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
    sqlite3_str_appendall(out, "R");
    for (int i = 0; i < cols; i++) {
      int t = sqlite3_column_type(stmt, i);
      const unsigned char *s = t == SQLITE_BLOB ? sqlite3_column_blob(stmt, i)
                                                : sqlite3_column_text(stmt, i);
      cell(out,
           t == SQLITE_NULL      ? 'n'
           : t == SQLITE_INTEGER ? 'i'
           : t == SQLITE_FLOAT   ? 'f'
           : t == SQLITE_BLOB    ? 'b'
                                 : 's',
           s, sqlite3_column_bytes(stmt, i));
    }
    sqlite3_str_appendchar(out, 1, '\n');
  }
  if (rc != SQLITE_DONE || sqlite3_finalize(stmt) != SQLITE_OK)
    caml_failwith(sqlite3_errmsg(db));
  char *result = sqlite3_str_finish(out);
  if (!result)
    caml_failwith("result allocation failed");
  value ret = caml_copy_string(result);
  sqlite3_free(result);
  return ret;
}
CAMLprim value db_persist(value unused) {
  sqlite3_set_authorizer(db, NULL, NULL);
  sqlite3_int64 n = 0;
  unsigned char *p = sqlite3_serialize(db, "main", &n, 0), header[SECTOR] = {0};
  if (!p && n)
    caml_failwith("serialization failed");
  if (n < 0 || n > MAX_DB || n % SECTOR)
    caml_failwith("database exceeds volume capacity");
  for (int i = 0; i < n; i += SECTOR)
    block(volume, i + SECTOR, p + i, 1);
  for (int i = 0; i < 4; i++)
    header[i] = (unsigned char)((uint64_t)n >> (8 * i));
  block(volume, 0, header, 1);
  sqlite3_free(p);
  return Val_unit;
}
