/* nolibc's assert.h does not honor NDEBUG. SQLite release builds require it. */
#include <assert.h>
#include <string.h>
#undef assert
#define assert(x) ((void)0)
static inline size_t db_strspn(const char *s, const char *allowed) {
  size_t i = 0;
  while (s[i] && strchr(allowed, s[i]))
    ++i;
  return i;
}
#define strspn db_strspn
static inline size_t db_strcspn(const char *s, const char *stop) {
  size_t i = 0;
  while (s[i] && !strchr(stop, s[i]))
    ++i;
  return i;
}
static inline char *db_strrchr(const char *s, int c) {
  const char *last = NULL;
  do {
    if (*s == (char)c)
      last = s;
  } while (*s++);
  return (char *)last;
}
#define strcspn db_strcspn
#define strrchr db_strrchr
