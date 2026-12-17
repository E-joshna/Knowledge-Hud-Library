/*
 * BG09 — Knowledge Hub Library: Complete C Language HTTP Backend Server
 *
 * Pure C99 + Winsock2 (Windows) / POSIX sockets (Linux/macOS), zero external libraries.
 * Serves static frontend from ./public, persists data in ./data, and stores PDFs in ./uploads.
 *
 * Compile on Windows (MinGW / TDM-GCC):
 *   gcc -std=c99 -O2 -Wall c-program/server.c -o bg09_server.exe -lws2_32
 * Compile on Linux/macOS:
 *   gcc -std=c99 -O2 -Wall c-program/server.c -o bg09_server
 */

#ifdef _WIN32
  #ifndef _WIN32_WINNT
    #define _WIN32_WINNT 0x0600
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <direct.h>
  #include <windows.h>
  typedef SOCKET sock_t;
  #define INVALID_SOCK INVALID_SOCKET
  #define close_sock(s) closesocket(s)
  #define make_dir(p) _mkdir(p)
#else
  #include <sys/types.h>
  #include <sys/socket.h>
  #include <sys/stat.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <unistd.h>
  typedef int sock_t;
  #define INVALID_SOCK (-1)
  #define close_sock(s) close(s)
  #define make_dir(p) mkdir(p, 0755)
#endif

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEFAULT_PORT 3000
#define MAX_REQ_BODY (22 * 1024 * 1024)
#define MAX_HDR_BUF  (64 * 1024)

#define MAX_USERS        512
#define MAX_BOOKS        512
#define MAX_FAVORITES    2048
#define MAX_LOANS        2048
#define MAX_REVIEWS      2048
#define MAX_RESERVATIONS 2048
#define MAX_REMINDERS    2048
#define MAX_NOTIFS       4096
#define MAX_ACTIVITY     2048
#define MAX_SESSIONS     512

/* ==================== Data Models ==================== */

typedef struct {
  int id;
  char name[128];
  char email[128];
  char password[128]; /* salt$sha256 */
  char role[16];      /* student | admin */
  char student_id[64];
  char interests[256];
  char created[32];
} User;

typedef struct {
  int id;
  char title[192];
  char author[160];
  char isbn[48];
  char category[64];
  char publisher[128];
  char year[16];
  char language[32];
  int pages;
  char description[1024];
  char cover[256];
  int total;
  int available;
  char building[64];
  char floor[32];
  char room[64];
  char rack[48];
  char shelf[48];
  char pdf[160];
  int pdf_allowed;
  char created[32];
} Book;

typedef struct {
  int user_id;
  int book_id;
} Favorite;

typedef struct {
  int id;
  int user_id;
  int book_id;
  char status[16]; /* borrowed | returned */
  char due[32];
  char returned_at[32];
  char created[32];
  int renewed;
} Loan;

typedef struct {
  int id;
  int user_id;
  int book_id;
  int page_num;
  char note_text[1024];
  char updated[32];
} StudyNote;

typedef struct {
  int id;
  int user_id;
  int book_id;
  char book_title[192];
  int minutes;
  char mode[32];
  char created[32];
} StudySession;

typedef struct {
  int id;
  char title[192];
  char author[160];
  char category[64];
  char requested_by[128];
  int votes;
  char status[24]; /* pending | added */
  char created[32];
} BookRequest;

typedef struct {
  int id;
  int user_id;
  int book_id;
  int rating;
  char body[1024];
  char created[32];
} Review;

typedef struct {
  int id;
  int user_id;
  int book_id;
  char created[32];
} Reservation;

typedef struct {
  int id;
  int user_id;
  char title[192];
  char at[40];
  int active;
} Reminder;

typedef struct {
  int id;
  int user_id;
  char title[192];
  char message[512];
  int read;
  char created[32];
} Notification;

typedef struct {
  int id;
  int admin_id;
  char action[48];
  char details[256];
  char created[32];
} Activity;

typedef struct {
  char token[48];
  int user_id;
  time_t expires;
} Session;

typedef struct {
  User users[MAX_USERS];           int n_users, next_user_id;
  Book books[MAX_BOOKS];           int n_books, next_book_id;
  Favorite favs[MAX_FAVORITES];    int n_favs;
  Loan loans[MAX_LOANS];           int n_loans, next_loan_id;
  Review reviews[MAX_REVIEWS];     int n_reviews, next_review_id;
  Reservation resv[MAX_RESERVATIONS]; int n_resv, next_resv_id;
  Reminder rems[MAX_REMINDERS];    int n_rems, next_rem_id;
  Notification notifs[MAX_NOTIFS]; int n_notifs, next_notif_id;
  Activity acts[MAX_ACTIVITY];     int n_acts, next_act_id;
  StudyNote notes[MAX_REVIEWS];    int n_notes, next_note_id;
  StudySession st_sess[MAX_LOANS]; int n_st_sess, next_st_id;
  BookRequest reqs[MAX_USERS];     int n_reqs, next_req_id;
  Session sessions[MAX_SESSIONS];  int n_sessions;
} Store;

static Store *G = NULL;
static char g_root_dir[512] = ".";

/* ==================== String & Utility Helpers ==================== */

static void safe_copy(char *dst, size_t dst_sz, const char *src) {
  if (!dst || dst_sz == 0) return;
  if (!src) { dst[0] = '\0'; return; }
  size_t len = strlen(src);
  if (len >= dst_sz) len = dst_sz - 1;
  memcpy(dst, src, len);
  dst[len] = '\0';
}

static void trim_ws(char *s) {
  if (!s) return;
  size_t len = strlen(s);
  size_t start = 0;
  while (start < len && isspace((unsigned char)s[start])) start++;
  while (len > start && isspace((unsigned char)s[len - 1])) len--;
  if (start > 0 && len > start) memmove(s, s + start, len - start);
  s[len - start] = '\0';
}

static void to_lower_str(char *dst, size_t sz, const char *src) {
  size_t i = 0;
  if (!src) { if (sz) dst[0] = '\0'; return; }
  for (; src[i] && i + 1 < sz; i++) dst[i] = (char)tolower((unsigned char)src[i]);
  dst[i] = '\0';
}

static int ci_cmp(const char *a, const char *b) {
  if (!a) a = "";
  if (!b) b = "";
  while (*a && *b) {
    int ca = tolower((unsigned char)*a);
    int cb = tolower((unsigned char)*b);
    if (ca != cb) return ca - cb;
    a++; b++;
  }
  return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static const char *ci_str(const char *hay, const char *needle) {
  if (!needle || !needle[0]) return hay;
  if (!hay) return NULL;
  size_t nlen = strlen(needle);
  for (; *hay; hay++) {
    size_t i = 0;
    while (i < nlen && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
    if (i == nlen) return hay;
  }
  return NULL;
}

static void now_iso_offset(char *out, size_t sz, long add_seconds) {
  time_t t = time(NULL) + add_seconds;
  struct tm *utc = gmtime(&t);
  if (!utc) { safe_copy(out, sz, "2026-01-01T00:00:00Z"); return; }
  strftime(out, sz, "%Y-%m-%dT%H:%M:%SZ", utc);
}

static void url_decode(char *dst, size_t sz, const char *src) {
  size_t o = 0;
  for (size_t i = 0; src[i] && o + 1 < sz; i++) {
    if (src[i] == '+') {
      dst[o++] = ' ';
    } else if (src[i] == '%' && isxdigit((unsigned char)src[i + 1]) && isxdigit((unsigned char)src[i + 2])) {
      char hex[3] = { src[i + 1], src[i + 2], '\0' };
      dst[o++] = (char)strtol(hex, NULL, 16);
      i += 2;
    } else {
      dst[o++] = src[i];
    }
  }
  dst[o] = '\0';
}

/* ==================== Dynamic String Builder ==================== */

typedef struct {
  char *data;
  size_t len;
  size_t cap;
} Buf;

static void buf_init(Buf *b, size_t init_cap) {
  b->cap = init_cap > 64 ? init_cap : 256;
  b->len = 0;
  b->data = (char *)malloc(b->cap);
  if (b->data) b->data[0] = '\0';
}

static void buf_free(Buf *b) {
  free(b->data);
  b->data = NULL;
  b->len = b->cap = 0;
}

static void buf_ensure(Buf *b, size_t extra) {
  if (!b->data) return;
  if (b->len + extra + 1 <= b->cap) return;
  size_t ncap = b->cap * 2;
  while (ncap < b->len + extra + 1) ncap *= 2;
  char *nb = (char *)realloc(b->data, ncap);
  if (nb) { b->data = nb; b->cap = ncap; }
}

static void buf_addn(Buf *b, const char *s, size_t n) {
  if (!s || n == 0) return;
  buf_ensure(b, n);
  if (!b->data) return;
  memcpy(b->data + b->len, s, n);
  b->len += n;
  b->data[b->len] = '\0';
}

static void buf_adds(Buf *b, const char *s) {
  if (s) buf_addn(b, s, strlen(s));
}

static void buf_addc(Buf *b, char c) {
  buf_addn(b, &c, 1);
}

static void buf_add_int(Buf *b, int v) {
  char tmp[32];
  snprintf(tmp, sizeof(tmp), "%d", v);
  buf_adds(b, tmp);
}

static void buf_add_double1(Buf *b, double v) {
  char tmp[32];
  snprintf(tmp, sizeof(tmp), "%.1f", v);
  buf_adds(b, tmp);
}

static void buf_add_json_str(Buf *b, const char *s) {
  buf_addc(b, '"');
  if (s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
      unsigned char c = *p;
      if (c == '"') buf_adds(b, "\\\"");
      else if (c == '\\') buf_adds(b, "\\\\");
      else if (c == '\b') buf_adds(b, "\\b");
      else if (c == '\f') buf_adds(b, "\\f");
      else if (c == '\n') buf_adds(b, "\\n");
      else if (c == '\r') buf_adds(b, "\\r");
      else if (c == '\t') buf_adds(b, "\\t");
      else if (c < 0x20) {
        char u[8];
        snprintf(u, sizeof(u), "\\u%04x", c);
        buf_adds(b, u);
      } else {
        buf_addc(b, (char)c);
      }
    }
  }
  buf_addc(b, '"');
}

/* ==================== SHA-256 Password Hashing ==================== */

static const uint32_t SHA_K[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

#define ROR32(x,n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_hex(const unsigned char *data, size_t len, char out_hex[65]) {
  uint32_t state[8] = {
    0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
    0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
  };
  uint64_t bitlen = (uint64_t)len * 8;
  size_t padded = ((len + 9 + 63) / 64) * 64;
  unsigned char *msg = (unsigned char *)calloc(1, padded);
  memcpy(msg, data, len);
  msg[len] = 0x80;
  for (int i = 0; i < 8; i++) msg[padded - 1 - i] = (unsigned char)((bitlen >> (8 * i)) & 0xff);

  for (size_t off = 0; off < padded; off += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
      w[i] = ((uint32_t)msg[off + i*4] << 24) | ((uint32_t)msg[off + i*4 + 1] << 16) |
             ((uint32_t)msg[off + i*4 + 2] << 8) | (uint32_t)msg[off + i*4 + 3];
    }
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = ROR32(w[i-15], 7) ^ ROR32(w[i-15], 18) ^ (w[i-15] >> 3);
      uint32_t s1 = ROR32(w[i-2], 17) ^ ROR32(w[i-2], 19) ^ (w[i-2] >> 10);
      w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=state[0],b=state[1],c=state[2],d=state[3],e=state[4],f=state[5],g=state[6],h=state[7];
    for (int i = 0; i < 64; i++) {
      uint32_t S1 = ROR32(e, 6) ^ ROR32(e, 11) ^ ROR32(e, 25);
      uint32_t ch = (e & f) ^ ((~e) & g);
      uint32_t t1 = h + S1 + ch + SHA_K[i] + w[i];
      uint32_t S0 = ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = S0 + maj;
      h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
  }
  free(msg);
  for (int i = 0; i < 8; i++) sprintf(out_hex + i*8, "%08x", state[i]);
  out_hex[64] = '\0';
}

static void random_hex(char *out, size_t nbytes) {
  static const char hex[] = "0123456789abcdef";
  for (size_t i = 0; i < nbytes; i++) {
    unsigned int r = (unsigned int)rand() ^ ((unsigned int)clock() << 3);
    out[i*2] = hex[(r >> 4) & 0x0f];
    out[i*2 + 1] = hex[r & 0x0f];
  }
  out[nbytes*2] = '\0';
}

static void hash_password(const char *plain, char *out, size_t sz) {
  char salt[17], input[512], digest[65];
  random_hex(salt, 8);
  snprintf(input, sizeof(input), "%s:%s", salt, plain ? plain : "");
  sha256_hex((const unsigned char *)input, strlen(input), digest);
  snprintf(out, sz, "%s$%s", salt, digest);
}

static int verify_password(const char *plain, const char *stored) {
  const char *sep = strchr(stored, '$');
  if (!sep) return 0;
  char salt[32], input[512], digest[65];
  size_t slen = (size_t)(sep - stored);
  if (slen >= sizeof(salt)) return 0;
  memcpy(salt, stored, slen);
  salt[slen] = '\0';
  snprintf(input, sizeof(input), "%s:%s", salt, plain ? plain : "");
  sha256_hex((const unsigned char *)input, strlen(input), digest);
  return strcmp(digest, sep + 1) == 0;
}

/* ==================== Flat-File Persistence ==================== */

static void write_esc_field(FILE *fp, const char *s) {
  if (!s) return;
  for (const char *p = s; *p; p++) {
    if (*p == '\\') fputs("\\\\", fp);
    else if (*p == '|') fputs("\\p", fp);
    else if (*p == '\n') fputs("\\n", fp);
    else if (*p == '\r') fputs("\\r", fp);
    else fputc(*p, fp);
  }
}

static void unesc_field(const char *src, char *dst, size_t sz) {
  size_t o = 0;
  for (size_t i = 0; src[i] && o + 1 < sz; i++) {
    if (src[i] == '\\' && src[i + 1]) {
      i++;
      if (src[i] == 'n') dst[o++] = '\n';
      else if (src[i] == 'r') dst[o++] = '\r';
      else if (src[i] == 'p') dst[o++] = '|';
      else dst[o++] = src[i];
    } else {
      dst[o++] = src[i];
    }
  }
  dst[o] = '\0';
}

static int split_pipe(char *line, char *fields[], int max_fields) {
  int n = 0;
  size_t len = strlen(line);
  while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
  fields[n++] = line;
  for (char *p = line; *p && n < max_fields; p++) {
    if (*p == '|') {
      *p = '\0';
      fields[n++] = p + 1;
    }
  }
  return n;
}

static void data_path(char *out, size_t sz, const char *name) {
  snprintf(out, sz, "%s/data/%s", g_root_dir, name);
}

static void save_users(void) {
  char path[512]; data_path(path, sizeof(path), "users.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_users; i++) {
    User *u = &G->users[i];
    fprintf(fp, "%d|", u->id);
    write_esc_field(fp, u->name); fputc('|', fp);
    write_esc_field(fp, u->email); fputc('|', fp);
    write_esc_field(fp, u->password); fputc('|', fp);
    write_esc_field(fp, u->role); fputc('|', fp);
    write_esc_field(fp, u->student_id); fputc('|', fp);
    write_esc_field(fp, u->interests); fputc('|', fp);
    write_esc_field(fp, u->created); fputc('\n', fp);
  }
  fclose(fp);
}

static void save_books(void) {
  char path[512]; data_path(path, sizeof(path), "books.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_books; i++) {
    Book *b = &G->books[i];
    fprintf(fp, "%d|", b->id);
    write_esc_field(fp, b->title); fputc('|', fp);
    write_esc_field(fp, b->author); fputc('|', fp);
    write_esc_field(fp, b->isbn); fputc('|', fp);
    write_esc_field(fp, b->category); fputc('|', fp);
    write_esc_field(fp, b->publisher); fputc('|', fp);
    write_esc_field(fp, b->year); fputc('|', fp);
    write_esc_field(fp, b->language); fputc('|', fp);
    fprintf(fp, "%d|", b->pages);
    write_esc_field(fp, b->description); fputc('|', fp);
    write_esc_field(fp, b->cover); fputc('|', fp);
    fprintf(fp, "%d|%d|", b->total, b->available);
    write_esc_field(fp, b->building); fputc('|', fp);
    write_esc_field(fp, b->floor); fputc('|', fp);
    write_esc_field(fp, b->room); fputc('|', fp);
    write_esc_field(fp, b->rack); fputc('|', fp);
    write_esc_field(fp, b->shelf); fputc('|', fp);
    write_esc_field(fp, b->pdf); fputc('|', fp);
    fprintf(fp, "%d|", b->pdf_allowed);
    write_esc_field(fp, b->created); fputc('\n', fp);
  }
  fclose(fp);
}

static void save_favs(void) {
  char path[512]; data_path(path, sizeof(path), "favorites.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_favs; i++) fprintf(fp, "%d|%d\n", G->favs[i].user_id, G->favs[i].book_id);
  fclose(fp);
}

static void save_loans(void) {
  char path[512]; data_path(path, sizeof(path), "loans.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_loans; i++) {
    Loan *l = &G->loans[i];
    fprintf(fp, "%d|%d|%d|", l->id, l->user_id, l->book_id);
    write_esc_field(fp, l->status); fputc('|', fp);
    write_esc_field(fp, l->due); fputc('|', fp);
    write_esc_field(fp, l->returned_at); fputc('|', fp);
    write_esc_field(fp, l->created);
    fprintf(fp, "|%d\n", l->renewed);
  }
  fclose(fp);
}

static void save_notes(void) {
  char path[512]; data_path(path, sizeof(path), "notes.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_notes; i++) {
    StudyNote *n = &G->notes[i];
    fprintf(fp, "%d|%d|%d|%d|", n->id, n->user_id, n->book_id, n->page_num);
    write_esc_field(fp, n->note_text); fputc('|', fp);
    write_esc_field(fp, n->updated); fputc('\n', fp);
  }
  fclose(fp);
}

static void save_study_sessions(void) {
  char path[512]; data_path(path, sizeof(path), "study_sessions.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_st_sess; i++) {
    StudySession *st = &G->st_sess[i];
    fprintf(fp, "%d|%d|%d|", st->id, st->user_id, st->book_id);
    write_esc_field(fp, st->book_title); fputc('|', fp);
    fprintf(fp, "%d|", st->minutes);
    write_esc_field(fp, st->mode); fputc('|', fp);
    write_esc_field(fp, st->created); fputc('\n', fp);
  }
  fclose(fp);
}

static void save_requests(void) {
  char path[512]; data_path(path, sizeof(path), "requests.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_reqs; i++) {
    BookRequest *r = &G->reqs[i];
    fprintf(fp, "%d|", r->id);
    write_esc_field(fp, r->title); fputc('|', fp);
    write_esc_field(fp, r->author); fputc('|', fp);
    write_esc_field(fp, r->category); fputc('|', fp);
    write_esc_field(fp, r->requested_by); fputc('|', fp);
    fprintf(fp, "%d|", r->votes);
    write_esc_field(fp, r->status); fputc('|', fp);
    write_esc_field(fp, r->created); fputc('\n', fp);
  }
  fclose(fp);
}

static void save_reviews(void) {
  char path[512]; data_path(path, sizeof(path), "reviews.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_reviews; i++) {
    Review *r = &G->reviews[i];
    fprintf(fp, "%d|%d|%d|%d|", r->id, r->user_id, r->book_id, r->rating);
    write_esc_field(fp, r->body); fputc('|', fp);
    write_esc_field(fp, r->created); fputc('\n', fp);
  }
  fclose(fp);
}

static void save_resv(void) {
  char path[512]; data_path(path, sizeof(path), "reservations.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_resv; i++) {
    Reservation *r = &G->resv[i];
    fprintf(fp, "%d|%d|%d|", r->id, r->user_id, r->book_id);
    write_esc_field(fp, r->created); fputc('\n', fp);
  }
  fclose(fp);
}

static void save_rems(void) {
  char path[512]; data_path(path, sizeof(path), "reminders.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_rems; i++) {
    Reminder *r = &G->rems[i];
    fprintf(fp, "%d|%d|", r->id, r->user_id);
    write_esc_field(fp, r->title); fputc('|', fp);
    write_esc_field(fp, r->at);
    fprintf(fp, "|%d\n", r->active);
  }
  fclose(fp);
}

static void save_notifs(void) {
  char path[512]; data_path(path, sizeof(path), "notifications.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_notifs; i++) {
    Notification *n = &G->notifs[i];
    fprintf(fp, "%d|%d|", n->id, n->user_id);
    write_esc_field(fp, n->title); fputc('|', fp);
    write_esc_field(fp, n->message); fputc('|', fp);
    fprintf(fp, "%d|", n->read);
    write_esc_field(fp, n->created); fputc('\n', fp);
  }
  fclose(fp);
}

static void save_acts(void) {
  char path[512]; data_path(path, sizeof(path), "activity.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  for (int i = 0; i < G->n_acts; i++) {
    Activity *a = &G->acts[i];
    fprintf(fp, "%d|%d|", a->id, a->admin_id);
    write_esc_field(fp, a->action); fputc('|', fp);
    write_esc_field(fp, a->details); fputc('|', fp);
    write_esc_field(fp, a->created); fputc('\n', fp);
  }
  fclose(fp);
}

static void save_sessions(void) {
  char path[512]; data_path(path, sizeof(path), "sessions.dat");
  FILE *fp = fopen(path, "w"); if (!fp) return;
  time_t now = time(NULL);
  for (int i = 0; i < G->n_sessions; i++) {
    if (G->sessions[i].expires > now) {
      fprintf(fp, "%s|%d|%lu\n", G->sessions[i].token, G->sessions[i].user_id, (unsigned long)G->sessions[i].expires);
    }
  }
  fclose(fp);
}

static void load_store(void) {
  char path[512], line[4096], *f[32];
  FILE *fp;

  G->next_user_id = 1;
  data_path(path, sizeof(path), "users.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_users < MAX_USERS) {
      if (split_pipe(line, f, 8) >= 8) {
        User *u = &G->users[G->n_users++];
        u->id = atoi(f[0]);
        unesc_field(f[1], u->name, sizeof(u->name));
        unesc_field(f[2], u->email, sizeof(u->email));
        unesc_field(f[3], u->password, sizeof(u->password));
        unesc_field(f[4], u->role, sizeof(u->role));
        unesc_field(f[5], u->student_id, sizeof(u->student_id));
        unesc_field(f[6], u->interests, sizeof(u->interests));
        unesc_field(f[7], u->created, sizeof(u->created));
        if (u->id >= G->next_user_id) G->next_user_id = u->id + 1;
      }
    }
    fclose(fp);
  }

  G->next_book_id = 1;
  data_path(path, sizeof(path), "books.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_books < MAX_BOOKS) {
      if (split_pipe(line, f, 21) >= 21) {
        Book *b = &G->books[G->n_books++];
        b->id = atoi(f[0]);
        unesc_field(f[1], b->title, sizeof(b->title));
        unesc_field(f[2], b->author, sizeof(b->author));
        unesc_field(f[3], b->isbn, sizeof(b->isbn));
        unesc_field(f[4], b->category, sizeof(b->category));
        unesc_field(f[5], b->publisher, sizeof(b->publisher));
        unesc_field(f[6], b->year, sizeof(b->year));
        unesc_field(f[7], b->language, sizeof(b->language));
        b->pages = atoi(f[8]);
        unesc_field(f[9], b->description, sizeof(b->description));
        unesc_field(f[10], b->cover, sizeof(b->cover));
        b->total = atoi(f[11]);
        b->available = atoi(f[12]);
        unesc_field(f[13], b->building, sizeof(b->building));
        unesc_field(f[14], b->floor, sizeof(b->floor));
        unesc_field(f[15], b->room, sizeof(b->room));
        unesc_field(f[16], b->rack, sizeof(b->rack));
        unesc_field(f[17], b->shelf, sizeof(b->shelf));
        unesc_field(f[18], b->pdf, sizeof(b->pdf));
        b->pdf_allowed = atoi(f[19]);
        unesc_field(f[20], b->created, sizeof(b->created));
        if (b->id >= G->next_book_id) G->next_book_id = b->id + 1;
      }
    }
    fclose(fp);
  }

  data_path(path, sizeof(path), "favorites.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_favs < MAX_FAVORITES) {
      if (split_pipe(line, f, 2) >= 2) {
        G->favs[G->n_favs].user_id = atoi(f[0]);
        G->favs[G->n_favs].book_id = atoi(f[1]);
        G->n_favs++;
      }
    }
    fclose(fp);
  }

  G->next_loan_id = 1;
  data_path(path, sizeof(path), "loans.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_loans < MAX_LOANS) {
      int nf = split_pipe(line, f, 8);
      if (nf >= 7) {
        Loan *l = &G->loans[G->n_loans++];
        l->id = atoi(f[0]);
        l->user_id = atoi(f[1]);
        l->book_id = atoi(f[2]);
        unesc_field(f[3], l->status, sizeof(l->status));
        unesc_field(f[4], l->due, sizeof(l->due));
        unesc_field(f[5], l->returned_at, sizeof(l->returned_at));
        unesc_field(f[6], l->created, sizeof(l->created));
        l->renewed = (nf >= 8) ? atoi(f[7]) : 0;
        if (l->id >= G->next_loan_id) G->next_loan_id = l->id + 1;
      }
    }
    fclose(fp);
  }

  G->next_note_id = 1;
  data_path(path, sizeof(path), "notes.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_notes < MAX_REVIEWS) {
      if (split_pipe(line, f, 6) >= 6) {
        StudyNote *n = &G->notes[G->n_notes++];
        n->id = atoi(f[0]);
        n->user_id = atoi(f[1]);
        n->book_id = atoi(f[2]);
        n->page_num = atoi(f[3]);
        unesc_field(f[4], n->note_text, sizeof(n->note_text));
        unesc_field(f[5], n->updated, sizeof(n->updated));
        if (n->id >= G->next_note_id) G->next_note_id = n->id + 1;
      }
    }
    fclose(fp);
  }

  G->next_st_id = 1;
  data_path(path, sizeof(path), "study_sessions.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_st_sess < MAX_LOANS) {
      if (split_pipe(line, f, 7) >= 7) {
        StudySession *st = &G->st_sess[G->n_st_sess++];
        st->id = atoi(f[0]);
        st->user_id = atoi(f[1]);
        st->book_id = atoi(f[2]);
        unesc_field(f[3], st->book_title, sizeof(st->book_title));
        st->minutes = atoi(f[4]);
        unesc_field(f[5], st->mode, sizeof(st->mode));
        unesc_field(f[6], st->created, sizeof(st->created));
        if (st->id >= G->next_st_id) G->next_st_id = st->id + 1;
      }
    }
    fclose(fp);
  }

  G->next_review_id = 1;
  data_path(path, sizeof(path), "reviews.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_reviews < MAX_REVIEWS) {
      if (split_pipe(line, f, 6) >= 6) {
        Review *r = &G->reviews[G->n_reviews++];
        r->id = atoi(f[0]);
        r->user_id = atoi(f[1]);
        r->book_id = atoi(f[2]);
        r->rating = atoi(f[3]);
        unesc_field(f[4], r->body, sizeof(r->body));
        unesc_field(f[5], r->created, sizeof(r->created));
        if (r->id >= G->next_review_id) G->next_review_id = r->id + 1;
      }
    }
    fclose(fp);
  }

  G->next_resv_id = 1;
  data_path(path, sizeof(path), "reservations.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_resv < MAX_RESERVATIONS) {
      if (split_pipe(line, f, 4) >= 4) {
        Reservation *r = &G->resv[G->n_resv++];
        r->id = atoi(f[0]);
        r->user_id = atoi(f[1]);
        r->book_id = atoi(f[2]);
        unesc_field(f[3], r->created, sizeof(r->created));
        if (r->id >= G->next_resv_id) G->next_resv_id = r->id + 1;
      }
    }
    fclose(fp);
  }

  G->next_rem_id = 1;
  data_path(path, sizeof(path), "reminders.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_rems < MAX_REMINDERS) {
      int nf = split_pipe(line, f, 5);
      if (nf >= 4) {
        Reminder *r = &G->rems[G->n_rems++];
        r->id = atoi(f[0]);
        r->user_id = atoi(f[1]);
        unesc_field(f[2], r->title, sizeof(r->title));
        unesc_field(f[3], r->at, sizeof(r->at));
        r->active = (nf >= 5) ? atoi(f[4]) : 1;
        if (r->id >= G->next_rem_id) G->next_rem_id = r->id + 1;
      }
    }
    fclose(fp);
  }

  G->next_notif_id = 1;
  data_path(path, sizeof(path), "notifications.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_notifs < MAX_NOTIFS) {
      if (split_pipe(line, f, 6) >= 6) {
        Notification *n = &G->notifs[G->n_notifs++];
        n->id = atoi(f[0]);
        n->user_id = atoi(f[1]);
        unesc_field(f[2], n->title, sizeof(n->title));
        unesc_field(f[3], n->message, sizeof(n->message));
        n->read = atoi(f[4]);
        unesc_field(f[5], n->created, sizeof(n->created));
        if (n->id >= G->next_notif_id) G->next_notif_id = n->id + 1;
      }
    }
    fclose(fp);
  }

  G->next_act_id = 1;
  data_path(path, sizeof(path), "activity.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_acts < MAX_ACTIVITY) {
      if (split_pipe(line, f, 5) >= 5) {
        Activity *a = &G->acts[G->n_acts++];
        a->id = atoi(f[0]);
        a->admin_id = atoi(f[1]);
        unesc_field(f[2], a->action, sizeof(a->action));
        unesc_field(f[3], a->details, sizeof(a->details));
        unesc_field(f[4], a->created, sizeof(a->created));
        if (a->id >= G->next_act_id) G->next_act_id = a->id + 1;
      }
    }
    fclose(fp);
  }

  G->next_req_id = 1;
  data_path(path, sizeof(path), "requests.dat");
  if ((fp = fopen(path, "r"))) {
    while (fgets(line, sizeof(line), fp) && G->n_reqs < MAX_USERS) {
      if (split_pipe(line, f, 8) >= 8) {
        BookRequest *r = &G->reqs[G->n_reqs++];
        r->id = atoi(f[0]);
        unesc_field(f[1], r->title, sizeof(r->title));
        unesc_field(f[2], r->author, sizeof(r->author));
        unesc_field(f[3], r->category, sizeof(r->category));
        unesc_field(f[4], r->requested_by, sizeof(r->requested_by));
        r->votes = atoi(f[5]);
        unesc_field(f[6], r->status, sizeof(r->status));
        unesc_field(f[7], r->created, sizeof(r->created));
        if (r->id >= G->next_req_id) G->next_req_id = r->id + 1;
      }
    }
    fclose(fp);
  }

  data_path(path, sizeof(path), "sessions.dat");
  if ((fp = fopen(path, "r"))) {
    time_t now = time(NULL);
    while (fgets(line, sizeof(line), fp) && G->n_sessions < MAX_SESSIONS) {
      if (split_pipe(line, f, 3) >= 3) {
        time_t exp = (time_t)strtoul(f[2], NULL, 10);
        if (exp > now) {
          Session *s = &G->sessions[G->n_sessions++];
          safe_copy(s->token, sizeof(s->token), f[0]);
          s->user_id = atoi(f[1]);
          s->expires = exp;
        }
      }
    }
    fclose(fp);
  }
}

static void add_notif(int uid, const char *title, const char *msg) {
  if (G->n_notifs >= MAX_NOTIFS) {
    memmove(&G->notifs[0], &G->notifs[1], sizeof(Notification) * (MAX_NOTIFS - 1));
    G->n_notifs--;
  }
  Notification *n = &G->notifs[G->n_notifs++];
  n->id = G->next_notif_id++;
  n->user_id = uid;
  safe_copy(n->title, sizeof(n->title), title);
  safe_copy(n->message, sizeof(n->message), msg);
  n->read = 0;
  now_iso_offset(n->created, sizeof(n->created), 0);
  save_notifs();
}

static void add_activity(int admin_id, const char *action, const char *details) {
  if (G->n_acts >= MAX_ACTIVITY) {
    memmove(&G->acts[0], &G->acts[1], sizeof(Activity) * (MAX_ACTIVITY - 1));
    G->n_acts--;
  }
  Activity *a = &G->acts[G->n_acts++];
  a->id = G->next_act_id++;
  a->admin_id = admin_id;
  safe_copy(a->action, sizeof(a->action), action);
  safe_copy(a->details, sizeof(a->details), details);
  now_iso_offset(a->created, sizeof(a->created), 0);
  save_acts();
}

static User *find_user_by_email(const char *email);

static void seed_defaults(void) {
  char now[32];
  now_iso_offset(now, sizeof(now), 0);

  int has_admin = 0, has_student = 0;
  for (int i = 0; i < G->n_users; i++) {
    if (ci_cmp(G->users[i].email, "admin@bg09.local") == 0) has_admin = 1;
    if (ci_cmp(G->users[i].email, "student@bg09.local") == 0) has_student = 1;
  }

  if (!has_admin && G->n_users < MAX_USERS) {
    User *u = &G->users[G->n_users++];
    memset(u, 0, sizeof(*u));
    u->id = G->next_user_id++;
    safe_copy(u->name, sizeof(u->name), "Library Admin");
    safe_copy(u->email, sizeof(u->email), "admin@bg09.local");
    hash_password("ChangeMe123!", u->password, sizeof(u->password));
    safe_copy(u->role, sizeof(u->role), "admin");
    safe_copy(u->created, sizeof(u->created), now);
    save_users();
  }

  if (!has_student && G->n_users < MAX_USERS) {
    User *u = &G->users[G->n_users++];
    memset(u, 0, sizeof(*u));
    u->id = G->next_user_id++;
    safe_copy(u->name, sizeof(u->name), "Aarav Sharma");
    safe_copy(u->email, sizeof(u->email), "student@bg09.local");
    hash_password("Student123!", u->password, sizeof(u->password));
    safe_copy(u->role, sizeof(u->role), "student");
    safe_copy(u->student_id, sizeof(u->student_id), "BG09-2026-042");
    safe_copy(u->interests, sizeof(u->interests), "Computer Science, Science, Fiction");
    safe_copy(u->created, sizeof(u->created), now);
    save_users();
    add_notif(u->id, "Welcome to Knowledge Hub Library", "Your student account is ready. Explore the catalog and set study reminders anytime.");
  }

  const struct {
    const char *title, *author, *isbn, *cat, *pub, *year, *lang;
    int pages;
    const char *desc;
    int total, avail;
    const char *bldg, *flr, *room, *rack, *shelf, *pdf;
    int pdf_allowed;
  } seeds[] = {
    {"The Alchemist","Paulo Coelho","978-0062315007","Fiction","HarperOne","1988","English",208,"A philosophical novel about Santiago, an Andalusian shepherd boy who journeys to Egypt in search of treasure and personal legend.",4,3,"A Block","1","Room 101","Rack 01","Shelf 02","",0},
    {"Wings of Fire","A. P. J. Abdul Kalam","978-8173711466","Biography","Universities Press","1999","English",180,"An inspiring autobiography tracing Dr. Kalam's journey from Rameswaram to leading India's space and missile programs.",3,3,"A Block","1","Room 101","Rack 02","Shelf 01","",0},
    {"Atomic Habits","James Clear","978-0735211292","Self-help","Avery","2018","English",320,"A practical framework for building good habits, breaking bad ones, and mastering tiny behaviors that lead to remarkable results.",5,4,"B Block","2","Room 204","Rack 03","Shelf 04","",0},
    {"A Brief History of Time","Stephen Hawking","978-0553380163","Science","Bantam Books","1988","English",256,"A landmark exploration of cosmology, black holes, space-time, and the origins of the universe written for curious minds.",3,2,"B Block","2","Room 205","Rack 01","Shelf 03","",0},
    {"Clean Code","Robert C. Martin","978-0132350884","Computer Science","Prentice Hall","2008","English",464,"A handbook of agile software craftsmanship covering naming, functions, refactoring, testing, and maintainable system architecture.",4,4,"C Block","1","Lab 102","Rack 01","Shelf 01","",0},
    {"Introduction to Algorithms","Thomas H. Cormen","978-0262046305","Computer Science","MIT Press","2022","English",1312,"Comprehensive reference covering data structures, graph algorithms, dynamic programming, and computational complexity.",3,1,"C Block","1","Lab 102","Rack 02","Shelf 03","",0},
    {"The C Programming Language","Brian W. Kernighan & Dennis Ritchie","978-0131103627","Computer Science","Prentice Hall","1988","English",272,"The classic concise guide to C syntax, pointers, memory management, and systems programming fundamentals. Includes BG09 Open Lab Quick Reference PDF.",4,4,"C Block","1","Lab 102","Rack 01","Shelf 04","open-c-reference.pdf",1},
    {"Sapiens: A Brief History of Humankind","Yuval Noah Harari","978-0062316097","History","Harper","2015","English",464,"An expansive narrative examining how Homo sapiens shaped societies, agriculture, science, and shared human stories.",3,2,"A Block","2","Room 202","Rack 04","Shelf 02","",0},
    {"Cosmos","Carl Sagan","978-0345539434","Science","Ballantine Books","1980","English",432,"A poetic and scientifically rich journey through astronomy, evolution, and humanity's place in the vast universe.",2,2,"B Block","2","Room 205","Rack 02","Shelf 02","",0},
    {"Deep Work","Cal Newport","978-1455586691","Self-help","Grand Central Publishing","2016","English",296,"Rules for focused success in a distracted world, designed for students, researchers, and knowledge workers.",3,3,"B Block","2","Room 204","Rack 03","Shelf 02","",0},
    {"Linear Algebra Done Right","Sheldon Axler","978-3031410253","Mathematics","Springer","2024","English",390,"A conceptual approach to vector spaces, eigenvalues, inner product spaces, and linear operators.",2,0,"C Block","2","Room 208","Rack 01","Shelf 02","",0},
    {"1984","George Orwell","978-0451524935","Fiction","Signet Classic","1949","English",328,"A dystopian masterpiece exploring surveillance, truth, language, and individual freedom.",4,4,"A Block","1","Room 101","Rack 03","Shelf 01","",0},
    {"Relativity: The Special and General Theory","Albert Einstein","978-0486417141","Science","Dover Publications","1916","English",168,"Einstein's accessible public-domain exposition of special and general relativity, space-time, and gravitation.",4,4,"B Block","2","Room 205","Rack 02","Shelf 01","open-relativity.pdf",1},
    {"On the Origin of Species","Charles Darwin","978-0451529060","Science","John Murray","1859","English",502,"The foundational public-domain work of evolutionary biology introducing natural selection and common descent.",3,3,"B Block","2","Room 205","Rack 03","Shelf 04","open-origin-of-species.pdf",1},
    {"Meditations","Marcus Aurelius","978-0140449334","Philosophy","Penguin Classics","180","English",256,"Private Stoic reflections of Roman Emperor Marcus Aurelius on resilience, focus, duty, and calm.",4,4,"A Block","2","Room 202","Rack 01","Shelf 01","open-meditations.pdf",1},
    {"The Republic","Plato","978-0140455113","Philosophy","Oxford University Press","375 BC","English",416,"Plato's classic dialogue exploring justice, the Allegory of the Cave, education, and the ideal society.",3,3,"A Block","2","Room 202","Rack 02","Shelf 03","open-republic.pdf",1},
    {"Structure and Interpretation of Computer Programs","Harold Abelson & Gerald Jay Sussman","978-0262510875","Computer Science","MIT Press","1996","English",657,"Classic MIT textbook on abstraction, recursion, interpreters, and computational thinking (Open CC BY-SA study edition).",3,3,"C Block","1","Lab 102","Rack 02","Shelf 02","open-sicp-notes.pdf",1},
    {"The Art of War","Sun Tzu","978-1599869773","Philosophy","Pax Librorum","500 BC","English",120,"Ancient Chinese treatise on strategy, preparation, leadership, and adaptability (Public Domain Open Edition).",4,4,"A Block","2","Room 202","Rack 03","Shelf 01","open-art-of-war.pdf",1},
    {"Frankenstein","Mary Wollstonecraft Shelley","978-0486282114","Fiction","Lackington, Hughes","1818","English",280,"Mary Shelley's classic novel of scientific ambition, creation, and ethics (Public Domain Open Edition).",3,3,"A Block","1","Room 101","Rack 04","Shelf 02","open-frankenstein.pdf",1},
    {"Think Python: How to Think Like a Computer Scientist","Allen B. Downey","978-1491939369","Computer Science","O'Reilly / Green Tea Press","2015","English",292,"Hands-on introduction to Python programming, functions, recursion, and data structures (Open Educational Edition).",4,4,"C Block","1","Lab 102","Rack 03","Shelf 02","open-think-python.pdf",1},
    {"Calculus Made Easy","Silvanus P. Thompson","978-0312185480","Mathematics","Macmillan","1914","English",330,"A crystal-clear, intuitive guide to differential and integral calculus (Public Domain Open Edition).",3,3,"C Block","2","Room 208","Rack 02","Shelf 01","open-calculus-made-easy.pdf",1}
  };
  int count = (int)(sizeof(seeds) / sizeof(seeds[0]));
  int changed = 0;
  for (int i = 0; i < count && G->n_books < MAX_BOOKS; i++) {
    Book *existing = NULL;
    for (int k = 0; k < G->n_books; k++) {
      if (ci_cmp(G->books[k].title, seeds[i].title) == 0) { existing = &G->books[k]; break; }
    }
    if (!existing) {
      Book *b = &G->books[G->n_books++];
      memset(b, 0, sizeof(*b));
      b->id = G->next_book_id++;
      safe_copy(b->title, sizeof(b->title), seeds[i].title);
      safe_copy(b->author, sizeof(b->author), seeds[i].author);
      safe_copy(b->isbn, sizeof(b->isbn), seeds[i].isbn);
      safe_copy(b->category, sizeof(b->category), seeds[i].cat);
      safe_copy(b->publisher, sizeof(b->publisher), seeds[i].pub);
      safe_copy(b->year, sizeof(b->year), seeds[i].year);
      safe_copy(b->language, sizeof(b->language), seeds[i].lang);
      b->pages = seeds[i].pages;
      safe_copy(b->description, sizeof(b->description), seeds[i].desc);
      b->total = seeds[i].total;
      b->available = seeds[i].avail;
      safe_copy(b->building, sizeof(b->building), seeds[i].bldg);
      safe_copy(b->floor, sizeof(b->floor), seeds[i].flr);
      safe_copy(b->room, sizeof(b->room), seeds[i].room);
      safe_copy(b->rack, sizeof(b->rack), seeds[i].rack);
      safe_copy(b->shelf, sizeof(b->shelf), seeds[i].shelf);
      safe_copy(b->pdf, sizeof(b->pdf), seeds[i].pdf);
      b->pdf_allowed = seeds[i].pdf_allowed;
      safe_copy(b->created, sizeof(b->created), now);
      changed = 1;
    } else if (!existing->pdf[0] && seeds[i].pdf[0]) {
      safe_copy(existing->pdf, sizeof(existing->pdf), seeds[i].pdf);
      existing->pdf_allowed = seeds[i].pdf_allowed;
      changed = 1;
    }
  }
  if (changed) save_books();

  /* Seed two extra student readers & realistic initial reviews if no reviews exist yet */
  const struct { const char *name, *email, *sid, *ints; } extra_students[] = {
    {"Priya Nair", "priya@bg09.local", "BG09-2026-088", "Science, Philosophy, Mathematics"},
    {"Rohan Verma", "rohan@bg09.local", "BG09-2026-104", "Computer Science, Self-help, Fiction"}
  };
  for (int i = 0; i < 2; i++) {
    if (!find_user_by_email(extra_students[i].email) && G->n_users < MAX_USERS) {
      User *u = &G->users[G->n_users++];
      memset(u, 0, sizeof(*u));
      u->id = G->next_user_id++;
      safe_copy(u->name, sizeof(u->name), extra_students[i].name);
      safe_copy(u->email, sizeof(u->email), extra_students[i].email);
      hash_password("Student123!", u->password, sizeof(u->password));
      safe_copy(u->role, sizeof(u->role), "student");
      safe_copy(u->student_id, sizeof(u->student_id), extra_students[i].sid);
      safe_copy(u->interests, sizeof(u->interests), extra_students[i].ints);
      safe_copy(u->created, sizeof(u->created), now);
      save_users();
    }
  }

  if (G->n_reviews == 0) {
    User *u1 = find_user_by_email("student@bg09.local");
    User *u2 = find_user_by_email("priya@bg09.local");
    User *u3 = find_user_by_email("rohan@bg09.local");
    const struct { const char *book_title; User *u; int rating; const char *body; } seed_revs[] = {
      {"Clean Code", u1, 5, "Essential reading for writing maintainable functions and clean architecture."},
      {"Clean Code", u2, 5, "Helped our hackathon team refactor messy modules quickly."},
      {"Clean Code", u3, 4, "Dense chapters in the middle, but the naming and testing rules are gold."},
      {"The C Programming Language", u1, 5, "Concise and timeless. The companion lab PDF is super handy."},
      {"The C Programming Language", u3, 4, "Great pointer exercises; take your time with chapter 5."},
      {"Atomic Habits", u1, 5, "Practical 1% daily improvement system for study schedules."},
      {"Atomic Habits", u2, 4, "Clear habit-stacking examples that actually stick."},
      {"Atomic Habits", u3, 3, "Good concepts, though slightly repetitive toward the end."},
      {"Relativity: The Special and General Theory", u2, 5, "Surprisingly readable introduction to space-time."},
      {"Relativity: The Special and General Theory", u1, 4, "Love having the open PDF edition ready to read in browser."},
      {"The Alchemist", u1, 5, "Inspiring story, easy to finish over a weekend."},
      {"The Alchemist", u2, 4, "Memorable quotes and smooth pacing."},
      {"Think Python: How to Think Like a Computer Scientist", u3, 5, "Best beginner-friendly Python book with clear exercises."},
      {"Meditations", u2, 5, "Calm, focused Stoic wisdom for exam stress."}
    };
    int nsr = (int)(sizeof(seed_revs) / sizeof(seed_revs[0]));
    for (int i = 0; i < nsr && G->n_reviews < MAX_REVIEWS; i++) {
      if (!seed_revs[i].u) continue;
      Book *bk = NULL;
      for (int k = 0; k < G->n_books; k++) {
        if (ci_cmp(G->books[k].title, seed_revs[i].book_title) == 0) { bk = &G->books[k]; break; }
      }
      if (!bk) continue;
      Review *r = &G->reviews[G->n_reviews++];
      r->id = G->next_review_id++;
      r->user_id = seed_revs[i].u->id;
      r->book_id = bk->id;
      r->rating = seed_revs[i].rating;
      safe_copy(r->body, sizeof(r->body), seed_revs[i].body);
      safe_copy(r->created, sizeof(r->created), now);
    }
    save_reviews();
  }
}

/* ==================== Lookup & Query Helpers ==================== */

static User *find_user_by_id(int id) {
  for (int i = 0; i < G->n_users; i++) if (G->users[i].id == id) return &G->users[i];
  return NULL;
}

static User *find_user_by_email(const char *email) {
  for (int i = 0; i < G->n_users; i++) if (ci_cmp(G->users[i].email, email) == 0) return &G->users[i];
  return NULL;
}

static Book *find_book_by_id(int id) {
  for (int i = 0; i < G->n_books; i++) if (G->books[i].id == id) return &G->books[i];
  return NULL;
}

static void book_rating_stats(int book_id, double *avg_out, int *cnt_out) {
  int sum = 0, cnt = 0;
  for (int i = 0; i < G->n_reviews; i++) {
    if (G->reviews[i].book_id == book_id) {
      sum += G->reviews[i].rating;
      cnt++;
    }
  }
  *cnt_out = cnt;
  *avg_out = cnt > 0 ? ((double)sum / cnt) : 0.0;
}

static int book_waitlist_count(int book_id) {
  int c = 0;
  for (int i = 0; i < G->n_resv; i++) if (G->resv[i].book_id == book_id) c++;
  return c;
}

static int is_favorite(int uid, int bid) {
  for (int i = 0; i < G->n_favs; i++) {
    if (G->favs[i].user_id == uid && G->favs[i].book_id == bid) return 1;
  }
  return 0;
}

static void append_book_json(Buf *j, const Book *b, int include_admin_fields) {
  double avg = 0.0; int rcnt = 0;
  book_rating_stats(b->id, &avg, &rcnt);
  int wcnt = book_waitlist_count(b->id);

  buf_adds(j, "{\"id\":"); buf_add_int(j, b->id);
  buf_adds(j, ",\"title\":"); buf_add_json_str(j, b->title);
  buf_adds(j, ",\"author\":"); buf_add_json_str(j, b->author);
  buf_adds(j, ",\"isbn\":"); buf_add_json_str(j, b->isbn);
  buf_adds(j, ",\"category\":"); buf_add_json_str(j, b->category);
  buf_adds(j, ",\"publisher\":"); buf_add_json_str(j, b->publisher);
  buf_adds(j, ",\"year\":"); buf_add_json_str(j, b->year);
  buf_adds(j, ",\"language\":"); buf_add_json_str(j, b->language);
  buf_adds(j, ",\"pages\":"); buf_add_int(j, b->pages);
  buf_adds(j, ",\"description\":"); buf_add_json_str(j, b->description);
  buf_adds(j, ",\"cover\":"); buf_add_json_str(j, b->cover);
  buf_adds(j, ",\"total\":"); buf_add_int(j, b->total);
  buf_adds(j, ",\"available\":"); buf_add_int(j, b->available);
  buf_adds(j, ",\"building\":"); buf_add_json_str(j, b->building);
  buf_adds(j, ",\"floor\":"); buf_add_json_str(j, b->floor);
  buf_adds(j, ",\"room\":"); buf_add_json_str(j, b->room);
  buf_adds(j, ",\"rack\":"); buf_add_json_str(j, b->rack);
  buf_adds(j, ",\"shelf\":"); buf_add_json_str(j, b->shelf);
  buf_adds(j, ",\"pdf_available\":"); buf_adds(j, b->pdf[0] ? "true" : "false");
  buf_adds(j, ",\"pdf_authorized\":"); buf_adds(j, b->pdf_allowed ? "true" : "false");
  if (include_admin_fields) {
    buf_adds(j, ",\"pdf_allowed\":"); buf_add_int(j, b->pdf_allowed);
    buf_adds(j, ",\"waitlist_count\":"); buf_add_int(j, wcnt);
  }
  buf_adds(j, ",\"avg_rating\":"); buf_add_double1(j, avg);
  buf_adds(j, ",\"review_count\":"); buf_add_int(j, rcnt);
  buf_adds(j, ",\"created\":"); buf_add_json_str(j, b->created);
  buf_addc(j, '}');
}

static void append_user_json(Buf *j, const User *u) {
  buf_adds(j, "{\"id\":"); buf_add_int(j, u->id);
  buf_adds(j, ",\"name\":"); buf_add_json_str(j, u->name);
  buf_adds(j, ",\"email\":"); buf_add_json_str(j, u->email);
  buf_adds(j, ",\"role\":"); buf_add_json_str(j, u->role);
  buf_adds(j, ",\"student_id\":"); buf_add_json_str(j, u->student_id);
  buf_adds(j, ",\"interests\":"); buf_add_json_str(j, u->interests);
  buf_adds(j, ",\"created\":"); buf_add_json_str(j, u->created);
  buf_addc(j, '}');
}

/* ==================== Form / JSON Request Field Extraction ==================== */

typedef struct {
  char key[64];
  char val[1024];
} KV;

typedef struct {
  KV items[32];
  int count;
  char pdf_filename[160];
  int has_pdf;
} FormFields;

static void form_set(FormFields *ff, const char *k, const char *v) {
  for (int i = 0; i < ff->count; i++) {
    if (strcmp(ff->items[i].key, k) == 0) {
      safe_copy(ff->items[i].val, sizeof(ff->items[i].val), v);
      return;
    }
  }
  if (ff->count < 32) {
    safe_copy(ff->items[ff->count].key, sizeof(ff->items[ff->count].key), k);
    safe_copy(ff->items[ff->count].val, sizeof(ff->items[ff->count].val), v);
    ff->count++;
  }
}

static const char *form_get(const FormFields *ff, const char *k, const char *defval) {
  for (int i = 0; i < ff->count; i++) {
    if (strcmp(ff->items[i].key, k) == 0) return ff->items[i].val;
  }
  return defval;
}

static void parse_json_flat(const char *body, size_t len, FormFields *ff) {
  ff->count = 0;
  ff->has_pdf = 0;
  if (!body || len == 0) return;
  const char *p = body, *end = body + len;
  while (p < end && *p != '{') p++;
  if (p >= end) return;
  p++;
  while (p < end) {
    while (p < end && (isspace((unsigned char)*p) || *p == ',')) p++;
    if (p >= end || *p == '}') break;
    if (*p != '"') { p++; continue; }
    p++;
    char key[64]; size_t ki = 0;
    while (p < end && *p != '"') {
      if (*p == '\\' && p + 1 < end) p++;
      if (ki + 1 < sizeof(key)) key[ki++] = *p;
      p++;
    }
    key[ki] = '\0';
    if (p < end && *p == '"') p++;
    while (p < end && isspace((unsigned char)*p)) p++;
    if (p < end && *p == ':') p++;
    while (p < end && isspace((unsigned char)*p)) p++;

    char val[1024]; size_t vi = 0;
    if (p < end && *p == '"') {
      p++;
      while (p < end && *p != '"') {
        if (*p == '\\' && p + 1 < end) {
          p++;
          char c = *p;
          if (c == 'n') c = '\n';
          else if (c == 'r') c = '\r';
          else if (c == 't') c = '\t';
          if (vi + 1 < sizeof(val)) val[vi++] = c;
        } else {
          if (vi + 1 < sizeof(val)) val[vi++] = *p;
        }
        p++;
      }
      if (p < end && *p == '"') p++;
    } else {
      while (p < end && *p != ',' && *p != '}' && !isspace((unsigned char)*p)) {
        if (vi + 1 < sizeof(val)) val[vi++] = *p;
        p++;
      }
      if (vi == 4 && strncmp(val, "null", 4) == 0) vi = 0;
    }
    val[vi] = '\0';
    form_set(ff, key, val);
  }
}

static const char *mem_find(const char *hay, size_t hlen, const char *needle, size_t nlen) {
  if (!hay || !needle || nlen == 0 || hlen < nlen) return NULL;
  const char *p = hay;
  const char *limit = hay + hlen - nlen + 1;
  while (p < limit) {
    const char *hit = (const char *)memchr(p, (unsigned char)needle[0], (size_t)(limit - p));
    if (!hit) return NULL;
    if (memcmp(hit, needle, nlen) == 0) return hit;
    p = hit + 1;
  }
  return NULL;
}

static int parse_multipart(const char *ct, const char *body, size_t len, FormFields *ff) {
  ff->count = 0;
  ff->has_pdf = 0;
  ff->pdf_filename[0] = '\0';

  const char *bp = ci_str(ct, "boundary=");
  if (!bp) return 0;
  bp += 9;
  char boundary[128] = "--";
  size_t bi = 2;
  if (*bp == '"') {
    bp++;
    while (*bp && *bp != '"' && bi + 1 < sizeof(boundary)) boundary[bi++] = *bp++;
  } else {
    while (*bp && *bp != ';' && !isspace((unsigned char)*bp) && bi + 1 < sizeof(boundary)) boundary[bi++] = *bp++;
  }
  boundary[bi] = '\0';
  size_t blen = strlen(boundary);

  const char *pos = mem_find(body, len, boundary, blen);
  while (pos) {
    pos += blen;
    if (pos + 2 <= body + len && pos[0] == '-' && pos[1] == '-') break;
    if (pos + 2 <= body + len && pos[0] == '\r' && pos[1] == '\n') pos += 2;
    else if (pos < body + len && pos[0] == '\n') pos += 1;

    const char *hdr_end = mem_find(pos, (size_t)((body + len) - pos), "\r\n\r\n", 4);
    size_t sep_len = 4;
    if (!hdr_end) {
      hdr_end = mem_find(pos, (size_t)((body + len) - pos), "\n\n", 2);
      sep_len = 2;
    }
    if (!hdr_end) break;

    size_t hdr_len = (size_t)(hdr_end - pos);
    char hdr[1024];
    if (hdr_len >= sizeof(hdr)) hdr_len = sizeof(hdr) - 1;
    memcpy(hdr, pos, hdr_len);
    hdr[hdr_len] = '\0';

    const char *val_start = hdr_end + sep_len;
    const char *next = mem_find(val_start, (size_t)((body + len) - val_start), boundary, blen);
    if (!next) break;

    size_t val_len = (size_t)(next - val_start);
    if (val_len >= 2 && val_start[val_len - 2] == '\r' && val_start[val_len - 1] == '\n') val_len -= 2;
    else if (val_len >= 1 && val_start[val_len - 1] == '\n') val_len -= 1;

    char name[64] = "", filename[160] = "";
    const char *np = ci_str(hdr, "name=\"");
    if (np) {
      np += 6;
      size_t ni = 0;
      while (*np && *np != '"' && ni + 1 < sizeof(name)) name[ni++] = *np++;
      name[ni] = '\0';
    }
    const char *fp = ci_str(hdr, "filename=\"");
    if (fp) {
      fp += 10;
      size_t fi = 0;
      while (*fp && *fp != '"' && fi + 1 < sizeof(filename)) filename[fi++] = *fp++;
      filename[fi] = '\0';
    }

    if (filename[0] && val_len > 0) {
      size_t flen = strlen(filename);
      if (flen < 4 || ci_cmp(filename + flen - 4, ".pdf") != 0 || val_len > 20 * 1024 * 1024) {
        return -1; /* Invalid PDF */
      }
      char rhex[17], saved_name[96], full_path[512];
      random_hex(rhex, 6);
      snprintf(saved_name, sizeof(saved_name), "%lu-%s.pdf", (unsigned long)time(NULL), rhex);
      snprintf(full_path, sizeof(full_path), "%s/uploads/%s", g_root_dir, saved_name);
      FILE *out = fopen(full_path, "wb");
      if (out) {
        fwrite(val_start, 1, val_len, out);
        fclose(out);
        safe_copy(ff->pdf_filename, sizeof(ff->pdf_filename), saved_name);
        ff->has_pdf = 1;
      }
    } else if (name[0]) {
      char val[1024];
      size_t cpy = val_len < sizeof(val) - 1 ? val_len : sizeof(val) - 1;
      memcpy(val, val_start, cpy);
      val[cpy] = '\0';
      form_set(ff, name, val);
    }
    pos = next;
  }
  return 1;
}

/* ==================== HTTP Request / Response Helpers ==================== */

typedef struct {
  char method[16];
  char path[512];
  char query[512];
  char content_type[256];
  char cookie[512];
  char *body;
  size_t body_len;
} HttpReq;

static void send_all(sock_t s, const char *data, size_t len) {
  size_t sent = 0;
  while (sent < len) {
    int n = send(s, data + sent, (int)((len - sent) > 65536 ? 65536 : (len - sent)), 0);
    if (n <= 0) break;
    sent += (size_t)n;
  }
}

static void send_response(sock_t s, int status, const char *status_text, const char *ct,
                          const char *extra_hdrs, const char *body, size_t body_len) {
  char hdr[2048];
  int hlen = snprintf(
    hdr, sizeof(hdr),
    "HTTP/1.1 %d %s\r\n"
    "Content-Type: %s\r\n"
    "Content-Length: %zu\r\n"
    "X-Content-Type-Options: nosniff\r\n"
    "Connection: close\r\n"
    "%s\r\n",
    status, status_text, ct, body_len, extra_hdrs ? extra_hdrs : ""
  );
  send_all(s, hdr, (size_t)hlen);
  if (body && body_len > 0) send_all(s, body, body_len);
}

static void send_json(sock_t s, int status, const char *json, const char *extra_hdrs) {
  const char *st = status == 200 ? "OK" : status == 400 ? "Bad Request" :
                   status == 401 ? "Unauthorized" : status == 403 ? "Forbidden" :
                   status == 404 ? "Not Found" : status == 409 ? "Conflict" : "Error";
  send_response(s, status, st, "application/json; charset=utf-8", extra_hdrs, json, strlen(json));
}

static void send_error(sock_t s, int status, const char *msg) {
  Buf b; buf_init(&b, 128);
  buf_adds(&b, "{\"error\":"); buf_add_json_str(&b, msg); buf_addc(&b, '}');
  send_json(s, status, b.data, NULL);
  buf_free(&b);
}

static void query_param(const char *query, const char *key, char *out, size_t sz) {
  out[0] = '\0';
  if (!query || !query[0]) return;
  size_t klen = strlen(key);
  const char *p = query;
  while (*p) {
    const char *amp = strchr(p, '&');
    size_t plen = amp ? (size_t)(amp - p) : strlen(p);
    const char *eq = (const char *)memchr(p, '=', plen);
    if (eq && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
      char raw[512];
      size_t vlen = plen - klen - 1;
      if (vlen >= sizeof(raw)) vlen = sizeof(raw) - 1;
      memcpy(raw, eq + 1, vlen);
      raw[vlen] = '\0';
      url_decode(out, sz, raw);
      return;
    }
    if (!amp) break;
    p = amp + 1;
  }
}

static User *current_user(const HttpReq *req) {
  const char *c = req->cookie;
  const char *p = strstr(c, "bg09_sid=");
  if (!p) return NULL;
  p += 9;
  char tok[48]; size_t i = 0;
  while (*p && *p != ';' && !isspace((unsigned char)*p) && i + 1 < sizeof(tok)) tok[i++] = *p++;
  tok[i] = '\0';
  time_t now = time(NULL);
  for (int k = 0; k < G->n_sessions; k++) {
    if (strcmp(G->sessions[k].token, tok) == 0 && G->sessions[k].expires > now) {
      return find_user_by_id(G->sessions[k].user_id);
    }
  }
  return NULL;
}

static void create_session(int uid, char out_cookie[160]) {
  char tok[33];
  random_hex(tok, 16);
  time_t exp = time(NULL) + 43200;
  if (G->n_sessions >= MAX_SESSIONS) {
    memmove(&G->sessions[0], &G->sessions[1], sizeof(Session) * (MAX_SESSIONS - 1));
    G->n_sessions--;
  }
  Session *s = &G->sessions[G->n_sessions++];
  safe_copy(s->token, sizeof(s->token), tok);
  s->user_id = uid;
  s->expires = exp;
  save_sessions();
  snprintf(out_cookie, 160, "Set-Cookie: bg09_sid=%s; Path=/; HttpOnly; SameSite=Lax; Max-Age=43200\r\n", tok);
}

static void clear_session(const HttpReq *req) {
  const char *p = strstr(req->cookie, "bg09_sid=");
  if (!p) return;
  p += 9;
  char tok[48]; size_t i = 0;
  while (*p && *p != ';' && !isspace((unsigned char)*p) && i + 1 < sizeof(tok)) tok[i++] = *p++;
  tok[i] = '\0';
  for (int k = 0; k < G->n_sessions; k++) {
    if (strcmp(G->sessions[k].token, tok) == 0) {
      G->sessions[k] = G->sessions[--G->n_sessions];
      save_sessions();
      return;
    }
  }
}

/* ==================== Static File Serving ==================== */

static const char *mime_for(const char *path) {
  const char *dot = strrchr(path, '.');
  if (!dot) return "application/octet-stream";
  if (ci_cmp(dot, ".html") == 0) return "text/html; charset=utf-8";
  if (ci_cmp(dot, ".css") == 0)  return "text/css; charset=utf-8";
  if (ci_cmp(dot, ".js") == 0)   return "application/javascript; charset=utf-8";
  if (ci_cmp(dot, ".json") == 0) return "application/json; charset=utf-8";
  if (ci_cmp(dot, ".svg") == 0)  return "image/svg+xml";
  if (ci_cmp(dot, ".png") == 0)  return "image/png";
  if (ci_cmp(dot, ".jpg") == 0 || ci_cmp(dot, ".jpeg") == 0) return "image/jpeg";
  if (ci_cmp(dot, ".ico") == 0)  return "image/x-icon";
  if (ci_cmp(dot, ".pdf") == 0)  return "application/pdf";
  return "application/octet-stream";
}

static void serve_file(sock_t s, const char *full_path, const char *ct, const char *extra_hdrs) {
  FILE *fp = fopen(full_path, "rb");
  if (!fp) { send_error(s, 404, "Not found"); return; }
  fseek(fp, 0, SEEK_END);
  long fsz = ftell(fp);
  fseek(fp, 0, SEEK_SET);
  if (fsz < 0) { fclose(fp); send_error(s, 500, "Read failed"); return; }
  char *buf = (char *)malloc((size_t)fsz + 1);
  if (!buf) { fclose(fp); send_error(s, 500, "Out of memory"); return; }
  size_t nread = fread(buf, 1, (size_t)fsz, fp);
  fclose(fp);
  send_response(s, 200, "OK", ct, extra_hdrs, buf, nread);
  free(buf);
}

/* ==================== Book Sorting & Return Logic ==================== */

static char g_sort_mode[32] = "title";
static int cmp_book_idx(const void *pa, const void *pb) {
  const Book *a = &G->books[*(const int *)pa];
  const Book *b = &G->books[*(const int *)pb];
  if (strcmp(g_sort_mode, "author") == 0) {
    int c = ci_cmp(a->author, b->author);
    return c ? c : ci_cmp(a->title, b->title);
  }
  if (strcmp(g_sort_mode, "available") == 0) {
    if (b->available != a->available) return b->available - a->available;
    return ci_cmp(a->title, b->title);
  }
  if (strcmp(g_sort_mode, "rating") == 0) {
    double aa = 0, ab = 0; int ca = 0, cb = 0;
    book_rating_stats(a->id, &aa, &ca);
    book_rating_stats(b->id, &ab, &cb);
    if (ab > aa) return 1;
    if (ab < aa) return -1;
    if (cb != ca) return cb - ca;
    return ci_cmp(a->title, b->title);
  }
  if (strcmp(g_sort_mode, "newest") == 0) {
    return b->id - a->id;
  }
  return ci_cmp(a->title, b->title);
}

static void return_loan_and_notify(Loan *l) {
  safe_copy(l->status, sizeof(l->status), "returned");
  now_iso_offset(l->returned_at, sizeof(l->returned_at), 0);
  Book *b = find_book_by_id(l->book_id);
  if (b && b->available < b->total) {
    b->available++;
    save_books();
  }
  save_loans();
  char msg[320];
  snprintf(msg, sizeof(msg), "\"%s\" has been checked back in.", b ? b->title : "Book");
  add_notif(l->user_id, "Book returned", msg);

  /* Notify first person on waitlist */
  for (int i = 0; i < G->n_resv; i++) {
    if (G->resv[i].book_id == l->book_id) {
      snprintf(msg, sizeof(msg), "A copy of \"%s\" is now available to borrow!", b ? b->title : "your reserved book");
      add_notif(G->resv[i].user_id, "Waitlist copy available", msg);
      break;
    }
  }
}

/* ==================== Pure-C AI Library Assistant ==================== */

static int is_ai_stopword(const char *w) {
  static const char *sw[] = {
    "the","is","are","a","an","in","on","at","to","for","of","with","and","or",
    "me","my","i","we","you","can","could","would","find","show","give","tell",
    "what","where","which","who","how","any","book","books","please","about",
    "want","need","get","list","some","do","have","has","there","this","that",
    "locate","location","shelf","rack","floor","room","block","position",
    "pdf","download","ebook","digital","online","read","recommend","suggest",
    "best","good","similar","should","like","library","stats","count","many",
    NULL
  };
  for (int i = 0; sw[i]; i++) {
    if (strcmp(w, sw[i]) == 0) return 1;
  }
  return 0;
}

static void run_ai_assistant(sock_t s, User *me, const char *raw_msg) {
  char lower_msg[512];
  to_lower_str(lower_msg, sizeof(lower_msg), raw_msg ? raw_msg : "");
  trim_ws(lower_msg);

  int intent_loc = strstr(lower_msg, "where") || strstr(lower_msg, "locate") ||
                   strstr(lower_msg, "location") || strstr(lower_msg, "shelf") ||
                   strstr(lower_msg, "rack") || strstr(lower_msg, "floor") ||
                   strstr(lower_msg, "room") || strstr(lower_msg, "position");
  int intent_pdf = strstr(lower_msg, "pdf") || strstr(lower_msg, "download") ||
                   strstr(lower_msg, "ebook") || strstr(lower_msg, "digital") ||
                   strstr(lower_msg, "read online");
  int intent_rec = strstr(lower_msg, "recommend") || strstr(lower_msg, "suggest") ||
                   strstr(lower_msg, "what should") || strstr(lower_msg, "similar");
  int intent_stats = strstr(lower_msg, "my loan") || strstr(lower_msg, "borrowed") ||
                     strstr(lower_msg, "due") || strstr(lower_msg, "reminder") ||
                     strstr(lower_msg, "how many") || strstr(lower_msg, "stats");
  int intent_greet = (strcmp(lower_msg, "hi") == 0 || strcmp(lower_msg, "hello") == 0 ||
                      strcmp(lower_msg, "hey") == 0 || strstr(lower_msg, "help") != NULL);

  /* Tokenize significant keywords */
  char tokens[16][48];
  int ntok = 0;
  char tmp[512];
  safe_copy(tmp, sizeof(tmp), lower_msg);
  for (size_t i = 0; tmp[i]; i++) {
    if (!isalnum((unsigned char)tmp[i])) tmp[i] = ' ';
  }
  for (char *p = tmp; *p && ntok < 16; ) {
    while (*p == ' ') p++;
    if (!*p) break;
    char *start = p;
    while (*p && *p != ' ') p++;
    if (*p) *p++ = '\0';
    if (strlen(start) >= 2 && !is_ai_stopword(start)) {
      safe_copy(tokens[ntok++], 48, start);
    }
  }

  /* Score books */
  int scores[MAX_BOOKS];
  int idxs[MAX_BOOKS];
  for (int i = 0; i < G->n_books; i++) {
    Book *b = &G->books[i];
    int sc = 0;
    for (int t = 0; t < ntok; t++) {
      if (ci_str(b->title, tokens[t])) sc += 6;
      if (ci_str(b->category, tokens[t])) sc += 5;
      if (ci_str(b->author, tokens[t])) sc += 4;
      if (ci_str(b->description, tokens[t])) sc += 2;
      if (ci_str(b->building, tokens[t]) || ci_str(b->room, tokens[t])) sc += 2;
    }
    if (intent_pdf && b->pdf[0] && b->pdf_allowed) sc += (ntok == 0 ? 10 : 5);
    if (intent_rec && me && me->interests[0] && ci_str(me->interests, b->category)) sc += 4;
    if (sc > 0 && b->available > 0) sc += 1;
    scores[i] = sc;
    idxs[i] = i;
  }

  /* Sort indices by descending score, then availability */
  for (int i = 0; i < G->n_books - 1; i++) {
    for (int k = i + 1; k < G->n_books; k++) {
      int ia = idxs[i], ib = idxs[k];
      if (scores[ib] > scores[ia] ||
          (scores[ib] == scores[ia] && G->books[ib].available > G->books[ia].available)) {
        idxs[i] = ib; idxs[k] = ia;
      }
    }
  }

  int matched[4], nm = 0;
  for (int i = 0; i < G->n_books && nm < 4; i++) {
    int idx = idxs[i];
    if (scores[idx] > 0) matched[nm++] = idx;
  }

  /* Fallback picks for general recommendations when no keyword tokens matched */
  if (nm == 0 && (intent_rec || intent_pdf)) {
    for (int i = 0; i < G->n_books && nm < 4; i++) {
      Book *b = &G->books[i];
      if (intent_pdf && (!b->pdf[0] || !b->pdf_allowed)) continue;
      matched[nm++] = i;
    }
  }

  int avail_copies = 0, pdf_cnt = 0;
  for (int i = 0; i < G->n_books; i++) {
    avail_copies += G->books[i].available;
    if (G->books[i].pdf[0] && G->books[i].pdf_allowed) pdf_cnt++;
  }

  Buf reply; buf_init(&reply, 1024);
  const char *intent_name = "search";

  if (!lower_msg[0] || (intent_greet && ntok == 0 && !intent_pdf && !intent_rec && !intent_stats)) {
    intent_name = "greeting";
    buf_adds(&reply, "Hello");
    if (me) { buf_adds(&reply, " "); buf_adds(&reply, me->name); }
    buf_adds(&reply, "! I am Knowledge Hub AI, your C-powered library assistant. We currently have ");
    buf_add_int(&reply, G->n_books);
    buf_adds(&reply, " books (");
    buf_add_int(&reply, avail_copies);
    buf_adds(&reply, " copies available) and ");
    buf_add_int(&reply, pdf_cnt);
    buf_adds(&reply, " readable & downloadable PDFs. Ask me to locate a shelf, find PDFs, recommend topics, or check your loans!");
  } else if (intent_stats && ntok == 0) {
    intent_name = "stats";
    if (me) {
      int my_loans = 0, my_rems = 0;
      for (int i = 0; i < G->n_loans; i++)
        if (G->loans[i].user_id == me->id && strcmp(G->loans[i].status, "borrowed") == 0) my_loans++;
      for (int i = 0; i < G->n_rems; i++)
        if (G->rems[i].user_id == me->id && G->rems[i].active) my_rems++;
      buf_adds(&reply, "Hi "); buf_adds(&reply, me->name);
      buf_adds(&reply, ": you have "); buf_add_int(&reply, my_loans);
      buf_adds(&reply, " active loan(s) and "); buf_add_int(&reply, my_rems);
      buf_adds(&reply, " active study reminder(s). Library-wide: ");
    } else {
      buf_adds(&reply, "Library overview: ");
    }
    buf_add_int(&reply, G->n_books); buf_adds(&reply, " titles, ");
    buf_add_int(&reply, avail_copies); buf_adds(&reply, " available copies, and ");
    buf_add_int(&reply, pdf_cnt); buf_adds(&reply, " downloadable PDFs.");
  } else if (nm > 0 && intent_loc) {
    intent_name = "location";
    Book *top = &G->books[matched[0]];
    buf_adds(&reply, "\""); buf_adds(&reply, top->title);
    buf_adds(&reply, "\" is at list position #"); buf_add_int(&reply, matched[0] + 1);
    buf_adds(&reply, " in "); buf_adds(&reply, top->building[0] ? top->building : "Main Library");
    buf_adds(&reply, ", Floor "); buf_adds(&reply, top->floor[0] ? top->floor : "1");
    buf_adds(&reply, ", "); buf_adds(&reply, top->room[0] ? top->room : "Reading Room");
    buf_adds(&reply, ", "); buf_adds(&reply, top->rack[0] ? top->rack : "Rack");
    buf_adds(&reply, ", "); buf_adds(&reply, top->shelf[0] ? top->shelf : "Shelf");
    buf_adds(&reply, " ("); buf_add_int(&reply, top->available);
    buf_adds(&reply, "/"); buf_add_int(&reply, top->total);
    buf_adds(&reply, " copies available).");
  } else if (nm > 0 && intent_pdf) {
    intent_name = "pdf";
    buf_adds(&reply, "Here are "); buf_add_int(&reply, nm);
    buf_adds(&reply, " digital PDF book(s) ready to read online or download right now:");
  } else if (nm > 0 && intent_rec) {
    intent_name = "recommend";
    buf_adds(&reply, "Based on your query");
    if (me && me->interests[0]) { buf_adds(&reply, " and your interests ("); buf_adds(&reply, me->interests); buf_adds(&reply, ")"); }
    buf_adds(&reply, ", I recommend these titles:");
  } else if (nm > 0) {
    intent_name = "search";
    buf_adds(&reply, "I found "); buf_add_int(&reply, nm);
    buf_adds(&reply, " matching book(s) in the library catalog (with shelf locations and availability):");
  } else {
    intent_name = "not_found";
    buf_adds(&reply, "I couldn't find a catalog match for \"");
    buf_adds(&reply, raw_msg ? raw_msg : "");
    buf_adds(&reply, "\". Try searching another keyword, or submit it in \"Request a New Book\" below so the librarian can add it!");
  }

  Buf j; buf_init(&j, 4096);
  buf_adds(&j, "{\"reply\":"); buf_add_json_str(&j, reply.data);
  buf_adds(&j, ",\"intent\":"); buf_add_json_str(&j, intent_name);
  buf_adds(&j, ",\"books\":[");
  for (int i = 0; i < nm; i++) {
    int idx = idxs[i];
    /* Note: matched[i] holds actual index in G->books */
    idx = matched[i];
    if (i) buf_addc(&j, ',');
    append_book_json(&j, &G->books[idx], 0);
  }
  buf_adds(&j, "],\"positions\":[");
  for (int i = 0; i < nm; i++) {
    if (i) buf_addc(&j, ',');
    buf_add_int(&j, matched[i] + 1);
  }
  buf_adds(&j, "]}");
  send_json(s, 200, j.data, NULL);
  buf_free(&j);
  buf_free(&reply);
}

/* ==================== API Route Handlers ==================== */

static int parse_id_after(const char *path, const char *prefix, int *out_id, const char **rest) {
  size_t plen = strlen(prefix);
  if (strncmp(path, prefix, plen) != 0) return 0;
  const char *p = path + plen;
  if (!isdigit((unsigned char)*p)) return 0;
  char *endp = NULL;
  long id = strtol(p, &endp, 10);
  if (id <= 0 || (*endp != '\0' && *endp != '/')) return 0;
  *out_id = (int)id;
  if (rest) *rest = endp;
  return 1;
}

static void csv_cell(Buf *csv, const char *val) {
  buf_addc(csv, '"');
  if (val) {
    for (const char *q = val; *q; q++) {
      if (*q == '"') buf_adds(csv, "\"\"");
      else if (*q == '\r' || *q == '\n') buf_addc(csv, ' ');
      else buf_addc(csv, *q);
    }
  }
  buf_addc(csv, '"');
}

static void handle_api(sock_t s, const HttpReq *req) {
  const char *p = req->path;
  const char *m = req->method;
  User *me = current_user(req);

  /* GET /api/health */
  if (strcmp(m, "GET") == 0 && strcmp(p, "/api/health") == 0) {
    send_json(s, 200, "{\"ok\":true,\"engine\":\"c\"}", NULL);
    return;
  }

  /* GET /api/stats */
  if (strcmp(m, "GET") == 0 && strcmp(p, "/api/stats") == 0) {
    int total_copies = 0, avail_copies = 0, students = 0, n_cats = 0;
    char cats[MAX_BOOKS][64];
    for (int i = 0; i < G->n_books; i++) {
      total_copies += G->books[i].total;
      avail_copies += G->books[i].available;
      int seen = 0;
      for (int c = 0; c < n_cats; c++) if (strcmp(cats[c], G->books[i].category) == 0) { seen = 1; break; }
      if (!seen && G->books[i].category[0]) safe_copy(cats[n_cats++], 64, G->books[i].category);
    }
    for (int i = 0; i < G->n_users; i++) if (strcmp(G->users[i].role, "student") == 0) students++;
    Buf j; buf_init(&j, 256);
    buf_adds(&j, "{\"titles\":"); buf_add_int(&j, G->n_books);
    buf_adds(&j, ",\"total_copies\":"); buf_add_int(&j, total_copies);
    buf_adds(&j, ",\"available_copies\":"); buf_add_int(&j, avail_copies);
    buf_adds(&j, ",\"categories\":"); buf_add_int(&j, n_cats);
    buf_adds(&j, ",\"students\":"); buf_add_int(&j, students);
    buf_adds(&j, ",\"reviews\":"); buf_add_int(&j, G->n_reviews);
    buf_addc(&j, '}');
    send_json(s, 200, j.data, NULL);
    buf_free(&j);
    return;
  }

  /* GET /api/me */
  if (strcmp(m, "GET") == 0 && strcmp(p, "/api/me") == 0) {
    if (!me) { send_json(s, 200, "{\"user\":null}", NULL); return; }
    Buf j; buf_init(&j, 512);
    buf_adds(&j, "{\"user\":"); append_user_json(&j, me); buf_addc(&j, '}');
    send_json(s, 200, j.data, NULL);
    buf_free(&j);
    return;
  }

  /* POST /api/register */
  if (strcmp(m, "POST") == 0 && strcmp(p, "/api/register") == 0) {
    FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
    char name[128], email[128], pass[128], sid[64], ints[256];
    safe_copy(name, sizeof(name), form_get(&ff, "name", "")); trim_ws(name);
    to_lower_str(email, sizeof(email), form_get(&ff, "email", "")); trim_ws(email);
    safe_copy(pass, sizeof(pass), form_get(&ff, "password", ""));
    safe_copy(sid, sizeof(sid), form_get(&ff, "student_id", "")); trim_ws(sid);
    safe_copy(ints, sizeof(ints), form_get(&ff, "interests", "")); trim_ws(ints);

    if (!name[0] || !email[0] || strlen(pass) < 8) {
      send_error(s, 400, "Enter name, valid email, and a password of at least 8 characters");
      return;
    }
    if (find_user_by_email(email)) {
      send_error(s, 409, "Email already registered");
      return;
    }
    if (G->n_users >= MAX_USERS) { send_error(s, 500, "User limit reached"); return; }

    User *u = &G->users[G->n_users++];
    memset(u, 0, sizeof(*u));
    u->id = G->next_user_id++;
    safe_copy(u->name, sizeof(u->name), name);
    safe_copy(u->email, sizeof(u->email), email);
    hash_password(pass, u->password, sizeof(u->password));
    safe_copy(u->role, sizeof(u->role), "student");
    safe_copy(u->student_id, sizeof(u->student_id), sid);
    safe_copy(u->interests, sizeof(u->interests), ints);
    now_iso_offset(u->created, sizeof(u->created), 0);
    save_users();
    add_notif(u->id, "Welcome to Knowledge Hub Library", "Your student account is ready. Explore the catalog and set study reminders anytime.");

    char cookie_hdr[160];
    create_session(u->id, cookie_hdr);
    Buf j; buf_init(&j, 512);
    buf_adds(&j, "{\"user\":"); append_user_json(&j, u); buf_addc(&j, '}');
    send_json(s, 200, j.data, cookie_hdr);
    buf_free(&j);
    return;
  }

  /* POST /api/login */
  if (strcmp(m, "POST") == 0 && strcmp(p, "/api/login") == 0) {
    FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
    char email[128], pass[128];
    to_lower_str(email, sizeof(email), form_get(&ff, "email", "")); trim_ws(email);
    safe_copy(pass, sizeof(pass), form_get(&ff, "password", ""));
    User *u = find_user_by_email(email);
    if (!u || !verify_password(pass, u->password)) {
      send_error(s, 401, "Invalid email or password");
      return;
    }
    char cookie_hdr[160];
    create_session(u->id, cookie_hdr);
    Buf j; buf_init(&j, 512);
    buf_adds(&j, "{\"user\":"); append_user_json(&j, u); buf_addc(&j, '}');
    send_json(s, 200, j.data, cookie_hdr);
    buf_free(&j);
    return;
  }

  /* POST /api/logout */
  if (strcmp(m, "POST") == 0 && strcmp(p, "/api/logout") == 0) {
    clear_session(req);
    send_json(s, 200, "{\"ok\":true}", "Set-Cookie: bg09_sid=; Path=/; HttpOnly; Max-Age=0\r\n");
    return;
  }

  /* POST /api/assistant (C-Backend AI Library Assistant) */
  if (strcmp(m, "POST") == 0 && strcmp(p, "/api/assistant") == 0) {
    FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
    run_ai_assistant(s, me, form_get(&ff, "message", ""));
    return;
  }

  /* GET /api/list-search?title=... */
  if (strcmp(m, "GET") == 0 && strcmp(p, "/api/list-search") == 0) {
    char title_q[192];
    query_param(req->query, "title", title_q, sizeof(title_q));
    trim_ws(title_q);
    if (!title_q[0]) { send_error(s, 400, "Enter a book title to search"); return; }

    int match_idx = -1;
    for (int i = 0; i < G->n_books; i++) {
      if (ci_cmp(G->books[i].title, title_q) == 0) { match_idx = i; break; }
    }
    if (match_idx < 0) {
      for (int i = 0; i < G->n_books; i++) {
        if (ci_str(G->books[i].title, title_q)) { match_idx = i; break; }
      }
    }

    Buf j; buf_init(&j, 1024);
    if (match_idx >= 0) {
      Book *b = &G->books[match_idx];
      buf_adds(&j, "{\"found\":true,\"available\":");
      buf_adds(&j, b->available > 0 ? "true" : "false");
      buf_adds(&j, ",\"position\":"); buf_add_int(&j, match_idx + 1);
      buf_adds(&j, ",\"total_in_list\":"); buf_add_int(&j, G->n_books);
      buf_adds(&j, ",\"book\":"); append_book_json(&j, b, 0);
      buf_addc(&j, '}');
    } else {
      buf_adds(&j, "{\"found\":false,\"available\":false,\"position\":null,\"total_in_list\":");
      buf_add_int(&j, G->n_books);
      buf_adds(&j, ",\"book\":null}");
    }
    send_json(s, 200, j.data, NULL);
    buf_free(&j);
    return;
  }

  /* GET /api/books */
  if (strcmp(m, "GET") == 0 && strcmp(p, "/api/books") == 0) {
    char q[128], cat[64], bldg[64], avail_s[16], pdf_s[16], sort[32];
    query_param(req->query, "q", q, sizeof(q));
    query_param(req->query, "category", cat, sizeof(cat));
    query_param(req->query, "building", bldg, sizeof(bldg));
    query_param(req->query, "available", avail_s, sizeof(avail_s));
    query_param(req->query, "pdf_only", pdf_s, sizeof(pdf_s));
    query_param(req->query, "sort", sort, sizeof(sort));
    int only_avail = strcmp(avail_s, "1") == 0;
    int only_pdf = strcmp(pdf_s, "1") == 0;

    int idxs[MAX_BOOKS], n = 0;
    char cats[MAX_BOOKS][64], bldgs[MAX_BOOKS][64];
    int nc = 0, nb = 0;

    for (int i = 0; i < G->n_books; i++) {
      Book *b = &G->books[i];
      if (b->category[0]) {
        int seen = 0;
        for (int c = 0; c < nc; c++) if (strcmp(cats[c], b->category) == 0) { seen = 1; break; }
        if (!seen) safe_copy(cats[nc++], 64, b->category);
      }
      if (b->building[0]) {
        int seen = 0;
        for (int k = 0; k < nb; k++) if (strcmp(bldgs[k], b->building) == 0) { seen = 1; break; }
        if (!seen) safe_copy(bldgs[nb++], 64, b->building);
      }

      if (q[0]) {
        if (!ci_str(b->title, q) && !ci_str(b->author, q) && !ci_str(b->isbn, q) &&
            !ci_str(b->category, q) && !ci_str(b->building, q) && !ci_str(b->room, q)) {
          continue;
        }
      }
      if (cat[0] && strcmp(b->category, cat) != 0) continue;
      if (bldg[0] && strcmp(b->building, bldg) != 0) continue;
      if (only_avail && b->available <= 0) continue;
      if (only_pdf && (!b->pdf[0] || !b->pdf_allowed)) continue;
      idxs[n++] = i;
    }

    safe_copy(g_sort_mode, sizeof(g_sort_mode), sort[0] ? sort : "title");
    qsort(idxs, (size_t)n, sizeof(int), cmp_book_idx);

    /* Sort categories & buildings alphabetically */
    for (int i = 0; i < nc - 1; i++)
      for (int k = i + 1; k < nc; k++)
        if (ci_cmp(cats[i], cats[k]) > 0) { char t[64]; safe_copy(t, 64, cats[i]); safe_copy(cats[i], 64, cats[k]); safe_copy(cats[k], 64, t); }
    for (int i = 0; i < nb - 1; i++)
      for (int k = i + 1; k < nb; k++)
        if (ci_cmp(bldgs[i], bldgs[k]) > 0) { char t[64]; safe_copy(t, 64, bldgs[i]); safe_copy(bldgs[i], 64, bldgs[k]); safe_copy(bldgs[k], 64, t); }

    Buf j; buf_init(&j, 4096);
    buf_adds(&j, "{\"books\":[");
    for (int i = 0; i < n; i++) {
      if (i) buf_addc(&j, ',');
      append_book_json(&j, &G->books[idxs[i]], 0);
    }
    buf_adds(&j, "],\"categories\":[");
    for (int i = 0; i < nc; i++) {
      if (i) buf_addc(&j, ',');
      buf_add_json_str(&j, cats[i]);
    }
    buf_adds(&j, "],\"buildings\":[");
    for (int i = 0; i < nb; i++) {
      if (i) buf_addc(&j, ',');
      buf_add_json_str(&j, bldgs[i]);
    }
    buf_adds(&j, "]}");
    send_json(s, 200, j.data, NULL);
    buf_free(&j);
    return;
  }

  /* POST /api/books (Add book with physical shelf location + optional PDF) */
  if (strcmp(m, "POST") == 0 && strcmp(p, "/api/books") == 0) {
    FormFields ff;
    if (ci_str(req->content_type, "multipart/form-data")) {
      if (parse_multipart(req->content_type, req->body, req->body_len, &ff) < 0) {
        send_error(s, 400, "Only valid PDF files up to 20 MB are allowed");
        return;
      }
    } else {
      parse_json_flat(req->body, req->body_len, &ff);
    }
    char title[192], author[160];
    safe_copy(title, sizeof(title), form_get(&ff, "title", "")); trim_ws(title);
    safe_copy(author, sizeof(author), form_get(&ff, "author", "")); trim_ws(author);
    if (!title[0] || !author[0]) { send_error(s, 400, "Title and author are required"); return; }
    if (G->n_books >= MAX_BOOKS) { send_error(s, 500, "Catalog limit reached"); return; }

    int total = atoi(form_get(&ff, "total", "1"));
    if (total < 1) total = 1;
    const char *av_s = form_get(&ff, "available", "");
    int avail = av_s[0] ? atoi(av_s) : total;
    if (avail < 0) avail = 0;
    if (avail > total) avail = total;

    Book *b = &G->books[G->n_books++];
    memset(b, 0, sizeof(*b));
    b->id = G->next_book_id++;
    safe_copy(b->title, sizeof(b->title), title);
    safe_copy(b->author, sizeof(b->author), author);
    safe_copy(b->isbn, sizeof(b->isbn), form_get(&ff, "isbn", ""));
    const char *cat = form_get(&ff, "category", "");
    safe_copy(b->category, sizeof(b->category), cat[0] ? cat : "General");
    safe_copy(b->publisher, sizeof(b->publisher), form_get(&ff, "publisher", ""));
    safe_copy(b->year, sizeof(b->year), form_get(&ff, "year", ""));
    const char *lang = form_get(&ff, "language", "");
    safe_copy(b->language, sizeof(b->language), lang[0] ? lang : "English");
    b->pages = atoi(form_get(&ff, "pages", "0"));
    safe_copy(b->description, sizeof(b->description), form_get(&ff, "description", ""));
    safe_copy(b->cover, sizeof(b->cover), form_get(&ff, "cover", ""));
    b->total = total;
    b->available = avail;
    safe_copy(b->building, sizeof(b->building), form_get(&ff, "building", ""));
    safe_copy(b->floor, sizeof(b->floor), form_get(&ff, "floor", ""));
    safe_copy(b->room, sizeof(b->room), form_get(&ff, "room", ""));
    safe_copy(b->rack, sizeof(b->rack), form_get(&ff, "rack", ""));
    safe_copy(b->shelf, sizeof(b->shelf), form_get(&ff, "shelf", ""));
    if (ff.has_pdf) safe_copy(b->pdf, sizeof(b->pdf), ff.pdf_filename);
    b->pdf_allowed = strcmp(form_get(&ff, "pdf_allowed", "0"), "1") == 0 ? 1 : 0;
    now_iso_offset(b->created, sizeof(b->created), 0);
    save_books();
    char det[256];
    snprintf(det, sizeof(det), "%s (%s %s %s)", b->title, b->building, b->room, b->shelf);
    add_activity(me ? me->id : 0, "ADD BOOK", det);
    Buf j; buf_init(&j, 64);
    buf_adds(&j, "{\"id\":"); buf_add_int(&j, b->id); buf_addc(&j, '}');
    send_json(s, 200, j.data, NULL);
    buf_free(&j);
    return;
  }

  /* GET & POST /api/requests (Missing Book Wishlist / Requests) */
  if (strcmp(m, "GET") == 0 && strcmp(p, "/api/requests") == 0) {
    Buf j; buf_init(&j, 1024);
    buf_adds(&j, "{\"requests\":[");
    int first = 1;
    for (int i = G->n_reqs - 1; i >= 0; i--) {
      BookRequest *r = &G->reqs[i];
      if (!first) buf_addc(&j, ',');
      first = 0;
      buf_adds(&j, "{\"id\":"); buf_add_int(&j, r->id);
      buf_adds(&j, ",\"title\":"); buf_add_json_str(&j, r->title);
      buf_adds(&j, ",\"author\":"); buf_add_json_str(&j, r->author);
      buf_adds(&j, ",\"category\":"); buf_add_json_str(&j, r->category);
      buf_adds(&j, ",\"requested_by\":"); buf_add_json_str(&j, r->requested_by);
      buf_adds(&j, ",\"votes\":"); buf_add_int(&j, r->votes);
      buf_adds(&j, ",\"status\":"); buf_add_json_str(&j, r->status);
      buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, r->created);
      buf_addc(&j, '}');
    }
    buf_adds(&j, "]}");
    send_json(s, 200, j.data, NULL);
    buf_free(&j);
    return;
  }

  if (strcmp(m, "POST") == 0 && strcmp(p, "/api/requests") == 0) {
    FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
    char title[192]; safe_copy(title, sizeof(title), form_get(&ff, "title", "")); trim_ws(title);
    if (!title[0]) { send_error(s, 400, "Book title is required"); return; }
    for (int i = 0; i < G->n_reqs; i++) {
      if (ci_cmp(G->reqs[i].title, title) == 0) {
        G->reqs[i].votes++;
        save_requests();
        Buf j; buf_init(&j, 64);
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, G->reqs[i].id);
        buf_adds(&j, ",\"votes\":"); buf_add_int(&j, G->reqs[i].votes); buf_addc(&j, '}');
        send_json(s, 200, j.data, NULL);
        buf_free(&j);
        return;
      }
    }
    if (G->n_reqs >= MAX_USERS) { send_error(s, 500, "Request limit reached"); return; }
    BookRequest *r = &G->reqs[G->n_reqs++];
    memset(r, 0, sizeof(*r));
    r->id = G->next_req_id++;
    safe_copy(r->title, sizeof(r->title), title);
    safe_copy(r->author, sizeof(r->author), form_get(&ff, "author", ""));
    const char *cat = form_get(&ff, "category", "");
    safe_copy(r->category, sizeof(r->category), cat[0] ? cat : "General");
    safe_copy(r->requested_by, sizeof(r->requested_by), me ? me->name : form_get(&ff, "requested_by", "Student"));
    r->votes = 1;
    safe_copy(r->status, sizeof(r->status), "pending");
    now_iso_offset(r->created, sizeof(r->created), 0);
    save_requests();
    Buf j; buf_init(&j, 64);
    buf_adds(&j, "{\"id\":"); buf_add_int(&j, r->id); buf_adds(&j, ",\"votes\":1}");
    send_json(s, 200, j.data, NULL);
    buf_free(&j);
    return;
  }

  int rqid = 0; const char *rqrest = NULL;
  if (strcmp(m, "POST") == 0 && parse_id_after(p, "/api/requests/", &rqid, &rqrest) && strcmp(rqrest, "/upvote") == 0) {
    for (int i = 0; i < G->n_reqs; i++) {
      if (G->reqs[i].id == rqid) {
        G->reqs[i].votes++;
        save_requests();
        Buf j; buf_init(&j, 48);
        buf_adds(&j, "{\"votes\":"); buf_add_int(&j, G->reqs[i].votes); buf_addc(&j, '}');
        send_json(s, 200, j.data, NULL);
        buf_free(&j);
        return;
      }
    }
    send_error(s, 404, "Request not found");
    return;
  }

  /* GET /api/reviews/summary (Library-wide review graph & top reviewed books) */
  if (strcmp(m, "GET") == 0 && strcmp(p, "/api/reviews/summary") == 0) {
    int dist[6] = {0};
    long sum = 0;
    for (int i = 0; i < G->n_reviews; i++) {
      int rt = G->reviews[i].rating;
      if (rt >= 1 && rt <= 5) { dist[rt]++; sum += rt; }
    }
    double overall_avg = G->n_reviews > 0 ? ((double)sum / G->n_reviews) : 0.0;

    int idxs[MAX_BOOKS], n = 0;
    for (int i = 0; i < G->n_books; i++) {
      double avg = 0; int cnt = 0;
      book_rating_stats(G->books[i].id, &avg, &cnt);
      if (cnt > 0) idxs[n++] = i;
    }
    for (int i = 0; i < n - 1; i++) {
      for (int k = i + 1; k < n; k++) {
        double aa = 0, ab = 0; int ca = 0, cb = 0;
        book_rating_stats(G->books[idxs[i]].id, &aa, &ca);
        book_rating_stats(G->books[idxs[k]].id, &ab, &cb);
        if (ab > aa || (ab == aa && cb > ca)) {
          int tmp = idxs[i]; idxs[i] = idxs[k]; idxs[k] = tmp;
        }
      }
    }

    Buf j; buf_init(&j, 2048);
    buf_adds(&j, "{\"total_reviews\":"); buf_add_int(&j, G->n_reviews);
    buf_adds(&j, ",\"overall_avg\":"); buf_add_double1(&j, overall_avg);
    buf_adds(&j, ",\"breakdown\":{\"5\":"); buf_add_int(&j, dist[5]);
    buf_adds(&j, ",\"4\":"); buf_add_int(&j, dist[4]);
    buf_adds(&j, ",\"3\":"); buf_add_int(&j, dist[3]);
    buf_adds(&j, ",\"2\":"); buf_add_int(&j, dist[2]);
    buf_adds(&j, ",\"1\":"); buf_add_int(&j, dist[1]);
    buf_adds(&j, "},\"top_books\":[");
    int limit = n < 8 ? n : 8;
    for (int i = 0; i < limit; i++) {
      Book *b = &G->books[idxs[i]];
      double avg = 0; int cnt = 0;
      book_rating_stats(b->id, &avg, &cnt);
      int bdist[6] = {0};
      for (int r = 0; r < G->n_reviews; r++) {
        if (G->reviews[r].book_id == b->id && G->reviews[r].rating >= 1 && G->reviews[r].rating <= 5) {
          bdist[G->reviews[r].rating]++;
        }
      }
      if (i) buf_addc(&j, ',');
      buf_adds(&j, "{\"id\":"); buf_add_int(&j, b->id);
      buf_adds(&j, ",\"title\":"); buf_add_json_str(&j, b->title);
      buf_adds(&j, ",\"author\":"); buf_add_json_str(&j, b->author);
      buf_adds(&j, ",\"avg_rating\":"); buf_add_double1(&j, avg);
      buf_adds(&j, ",\"review_count\":"); buf_add_int(&j, cnt);
      buf_adds(&j, ",\"breakdown\":{\"5\":"); buf_add_int(&j, bdist[5]);
      buf_adds(&j, ",\"4\":"); buf_add_int(&j, bdist[4]);
      buf_adds(&j, ",\"3\":"); buf_add_int(&j, bdist[3]);
      buf_adds(&j, ",\"2\":"); buf_add_int(&j, bdist[2]);
      buf_adds(&j, ",\"1\":"); buf_add_int(&j, bdist[1]);
      buf_adds(&j, "}}");
    }
    buf_adds(&j, "]}");
    send_json(s, 200, j.data, NULL);
    buf_free(&j);
    return;
  }

  /* Book ID routes: /api/books/:id/... */
  int bid = 0; const char *rest = NULL;
  if (parse_id_after(p, "/api/books/", &bid, &rest)) {
    /* DELETE /api/books/:id */
    if (strcmp(m, "DELETE") == 0 && rest[0] == '\0') {
      Book *b = find_book_by_id(bid);
      if (!b) { send_error(s, 404, "Book not found"); return; }
      char old_title[192];
      safe_copy(old_title, sizeof(old_title), b->title);
      if (b->pdf[0] && strncmp(b->pdf, "open-", 5) != 0) {
        char oldp[512]; snprintf(oldp, sizeof(oldp), "%s/uploads/%s", g_root_dir, b->pdf);
        remove(oldp);
      }
      for (int i = G->n_favs - 1; i >= 0; i--)
        if (G->favs[i].book_id == bid) G->favs[i] = G->favs[--G->n_favs];
      for (int i = G->n_reviews - 1; i >= 0; i--)
        if (G->reviews[i].book_id == bid) G->reviews[i] = G->reviews[--G->n_reviews];
      for (int i = G->n_loans - 1; i >= 0; i--)
        if (G->loans[i].book_id == bid) G->loans[i] = G->loans[--G->n_loans];
      for (int i = G->n_resv - 1; i >= 0; i--)
        if (G->resv[i].book_id == bid) G->resv[i] = G->resv[--G->n_resv];
      for (int i = G->n_notes - 1; i >= 0; i--)
        if (G->notes[i].book_id == bid) G->notes[i] = G->notes[--G->n_notes];

      int idx = (int)(b - G->books);
      memmove(&G->books[idx], &G->books[idx + 1], sizeof(Book) * (size_t)(G->n_books - idx - 1));
      G->n_books--;
      save_favs(); save_reviews(); save_loans(); save_resv(); save_notes(); save_books();
      add_activity(me ? me->id : 0, "DELETE BOOK", old_title);
      send_json(s, 200, "{\"ok\":true}", NULL);
      return;
    }

    /* GET /api/books/:id */
    if (strcmp(m, "GET") == 0 && rest[0] == '\0') {
      Book *b = find_book_by_id(bid);
      if (!b) { send_error(s, 404, "Book not found"); return; }

      Buf j; buf_init(&j, 2048);
      buf_adds(&j, "{\"book\":");
      append_book_json(&j, b, me && strcmp(me->role, "admin") == 0);
      int bdist[6] = {0};
      for (int i = 0; i < G->n_reviews; i++) {
        if (G->reviews[i].book_id == bid && G->reviews[i].rating >= 1 && G->reviews[i].rating <= 5) {
          bdist[G->reviews[i].rating]++;
        }
      }
      buf_adds(&j, ",\"rating_breakdown\":{\"5\":"); buf_add_int(&j, bdist[5]);
      buf_adds(&j, ",\"4\":"); buf_add_int(&j, bdist[4]);
      buf_adds(&j, ",\"3\":"); buf_add_int(&j, bdist[3]);
      buf_adds(&j, ",\"2\":"); buf_add_int(&j, bdist[2]);
      buf_adds(&j, ",\"1\":"); buf_add_int(&j, bdist[1]);
      buf_adds(&j, "},\"reviews\":[");
      int rc = 0;
      for (int i = G->n_reviews - 1; i >= 0; i--) {
        Review *r = &G->reviews[i];
        if (r->book_id != bid) continue;
        User *ru = find_user_by_id(r->user_id);
        if (rc++) buf_addc(&j, ',');
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, r->id);
        buf_adds(&j, ",\"rating\":"); buf_add_int(&j, r->rating);
        buf_adds(&j, ",\"body\":"); buf_add_json_str(&j, r->body);
        buf_adds(&j, ",\"name\":"); buf_add_json_str(&j, ru ? ru->name : "Reader");
        buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, r->created);
        buf_addc(&j, '}');
      }
      buf_adds(&j, "],\"waitlist_count\":"); buf_add_int(&j, book_waitlist_count(bid));

      if (me) {
        Loan *al = NULL;
        for (int i = 0; i < G->n_loans; i++) {
          if (G->loans[i].user_id == me->id && G->loans[i].book_id == bid && strcmp(G->loans[i].status, "borrowed") == 0) {
            al = &G->loans[i]; break;
          }
        }
        int res_pos = 0, cnt = 0;
        for (int i = 0; i < G->n_resv; i++) {
          if (G->resv[i].book_id == bid) {
            cnt++;
            if (G->resv[i].user_id == me->id) { res_pos = cnt; break; }
          }
        }
        Review *mr = NULL;
        for (int i = 0; i < G->n_reviews; i++) {
          if (G->reviews[i].user_id == me->id && G->reviews[i].book_id == bid) { mr = &G->reviews[i]; break; }
        }
        buf_adds(&j, ",\"user_state\":{\"favorite\":"); buf_adds(&j, is_favorite(me->id, bid) ? "true" : "false");
        buf_adds(&j, ",\"active_loan\":");
        if (al) {
          buf_adds(&j, "{\"id\":"); buf_add_int(&j, al->id);
          buf_adds(&j, ",\"due\":"); buf_add_json_str(&j, al->due);
          buf_adds(&j, ",\"renewed\":"); buf_add_int(&j, al->renewed); buf_addc(&j, '}');
        } else {
          buf_adds(&j, "null");
        }
        buf_adds(&j, ",\"reserved\":"); buf_adds(&j, res_pos > 0 ? "true" : "false");
        buf_adds(&j, ",\"waitlist_position\":");
        if (res_pos > 0) buf_add_int(&j, res_pos); else buf_adds(&j, "null");
        buf_adds(&j, ",\"my_review\":");
        if (mr) {
          buf_adds(&j, "{\"rating\":"); buf_add_int(&j, mr->rating);
          buf_adds(&j, ",\"body\":"); buf_add_json_str(&j, mr->body); buf_addc(&j, '}');
        } else {
          buf_adds(&j, "null");
        }
        buf_addc(&j, '}');
      } else {
        buf_adds(&j, ",\"user_state\":null");
      }
      buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* POST /api/books/:id/favorite */
    if (strcmp(m, "POST") == 0 && strcmp(rest, "/favorite") == 0) {
      if (!me) { send_error(s, 401, "Login required"); return; }
      int found = -1;
      for (int i = 0; i < G->n_favs; i++) {
        if (G->favs[i].user_id == me->id && G->favs[i].book_id == bid) { found = i; break; }
      }
      int now_fav = 0;
      if (found >= 0) {
        G->favs[found] = G->favs[--G->n_favs];
      } else if (G->n_favs < MAX_FAVORITES) {
        G->favs[G->n_favs].user_id = me->id;
        G->favs[G->n_favs].book_id = bid;
        G->n_favs++;
        now_fav = 1;
      }
      save_favs();
      send_json(s, 200, now_fav ? "{\"favorite\":true}" : "{\"favorite\":false}", NULL);
      return;
    }

    /* POST /api/books/:id/review */
    if (strcmp(m, "POST") == 0 && strcmp(rest, "/review") == 0) {
      if (!me) { send_error(s, 401, "Login required"); return; }
      Book *b = find_book_by_id(bid);
      if (!b) { send_error(s, 404, "Book not found"); return; }
      FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
      int rating = atoi(form_get(&ff, "rating", "0"));
      if (rating < 1 || rating > 5) { send_error(s, 400, "Rating must be between 1 and 5"); return; }
      char body[1024]; safe_copy(body, sizeof(body), form_get(&ff, "body", "")); trim_ws(body);

      Review *existing = NULL;
      for (int i = 0; i < G->n_reviews; i++) {
        if (G->reviews[i].user_id == me->id && G->reviews[i].book_id == bid) { existing = &G->reviews[i]; break; }
      }
      if (existing) {
        existing->rating = rating;
        safe_copy(existing->body, sizeof(existing->body), body);
        now_iso_offset(existing->created, sizeof(existing->created), 0);
      } else if (G->n_reviews < MAX_REVIEWS) {
        Review *r = &G->reviews[G->n_reviews++];
        r->id = G->next_review_id++;
        r->user_id = me->id;
        r->book_id = bid;
        r->rating = rating;
        safe_copy(r->body, sizeof(r->body), body);
        now_iso_offset(r->created, sizeof(r->created), 0);
      }
      save_reviews();
      send_json(s, 200, "{\"ok\":true}", NULL);
      return;
    }

    /* POST /api/books/:id/borrow */
    if (strcmp(m, "POST") == 0 && strcmp(rest, "/borrow") == 0) {
      if (!me) { send_error(s, 401, "Login required"); return; }
      Book *b = find_book_by_id(bid);
      if (!b) { send_error(s, 404, "Book not found"); return; }
      if (b->available < 1) { send_error(s, 409, "No copies available - join the waitlist instead"); return; }
      for (int i = 0; i < G->n_loans; i++) {
        if (G->loans[i].user_id == me->id && G->loans[i].book_id == bid && strcmp(G->loans[i].status, "borrowed") == 0) {
          send_error(s, 409, "You already have an active loan for this book");
          return;
        }
      }
      if (G->n_loans >= MAX_LOANS) { send_error(s, 500, "Loan limit reached"); return; }

      b->available--;
      Loan *l = &G->loans[G->n_loans++];
      memset(l, 0, sizeof(*l));
      l->id = G->next_loan_id++;
      l->user_id = me->id;
      l->book_id = bid;
      safe_copy(l->status, sizeof(l->status), "borrowed");
      now_iso_offset(l->due, sizeof(l->due), 14 * 86400);
      now_iso_offset(l->created, sizeof(l->created), 0);

      /* Remove from waitlist if present */
      for (int i = 0; i < G->n_resv; i++) {
        if (G->resv[i].user_id == me->id && G->resv[i].book_id == bid) {
          memmove(&G->resv[i], &G->resv[i + 1], sizeof(Reservation) * (size_t)(G->n_resv - i - 1));
          G->n_resv--;
          save_resv();
          break;
        }
      }
      save_books();
      save_loans();

      char msg[320], due10[16];
      memcpy(due10, l->due, 10); due10[10] = '\0';
      snprintf(msg, sizeof(msg), "\"%s\" issued. Return due by %s.", b->title, due10);
      add_notif(me->id, "Book borrowed", msg);

      Buf j; buf_init(&j, 128);
      buf_adds(&j, "{\"ok\":true,\"due\":"); buf_add_json_str(&j, l->due); buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* POST /api/books/:id/reserve */
    if (strcmp(m, "POST") == 0 && strcmp(rest, "/reserve") == 0) {
      if (!me) { send_error(s, 401, "Login required"); return; }
      Book *b = find_book_by_id(bid);
      if (!b) { send_error(s, 404, "Book not found"); return; }
      if (b->available > 0) { send_error(s, 400, "Copies are currently available to borrow directly"); return; }
      for (int i = 0; i < G->n_resv; i++) {
        if (G->resv[i].user_id == me->id && G->resv[i].book_id == bid) {
          send_error(s, 409, "Already on waiting list");
          return;
        }
      }
      if (G->n_resv >= MAX_RESERVATIONS) { send_error(s, 500, "Waitlist full"); return; }
      Reservation *r = &G->resv[G->n_resv++];
      r->id = G->next_resv_id++;
      r->user_id = me->id;
      r->book_id = bid;
      now_iso_offset(r->created, sizeof(r->created), 0);
      save_resv();
      int pos = book_waitlist_count(bid);
      char msg[320];
      snprintf(msg, sizeof(msg), "You are #%d on the waiting list for \"%s\".", pos, b->title);
      add_notif(me->id, "Joined waitlist", msg);

      Buf j; buf_init(&j, 64);
      buf_adds(&j, "{\"ok\":true,\"position\":"); buf_add_int(&j, pos); buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* DELETE /api/books/:id/reserve */
    if (strcmp(m, "DELETE") == 0 && strcmp(rest, "/reserve") == 0) {
      if (!me) { send_error(s, 401, "Login required"); return; }
      for (int i = 0; i < G->n_resv; i++) {
        if (G->resv[i].user_id == me->id && G->resv[i].book_id == bid) {
          memmove(&G->resv[i], &G->resv[i + 1], sizeof(Reservation) * (size_t)(G->n_resv - i - 1));
          G->n_resv--;
          save_resv();
          break;
        }
      }
      send_json(s, 200, "{\"ok\":true}", NULL);
      return;
    }

    /* GET & PUT /api/books/:id/note */
    if (strcmp(rest, "/note") == 0) {
      if (!me) { send_error(s, 401, "Login required"); return; }
      Book *b = find_book_by_id(bid);
      if (!b) { send_error(s, 404, "Book not found"); return; }
      StudyNote *sn = NULL;
      for (int i = 0; i < G->n_notes; i++) {
        if (G->notes[i].user_id == me->id && G->notes[i].book_id == bid) { sn = &G->notes[i]; break; }
      }
      if (strcmp(m, "GET") == 0) {
        Buf j; buf_init(&j, 512);
        if (sn) {
          buf_adds(&j, "{\"note\":{\"page_num\":"); buf_add_int(&j, sn->page_num);
          buf_adds(&j, ",\"note_text\":"); buf_add_json_str(&j, sn->note_text);
          buf_adds(&j, ",\"updated\":"); buf_add_json_str(&j, sn->updated);
          buf_adds(&j, "}}");
        } else {
          buf_adds(&j, "{\"note\":null}");
        }
        send_json(s, 200, j.data, NULL);
        buf_free(&j);
        return;
      }
      if (strcmp(m, "PUT") == 0) {
        FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
        int pg = atoi(form_get(&ff, "page_num", "0"));
        if (pg < 0) pg = 0;
        const char *txt = form_get(&ff, "note_text", "");
        if (!sn) {
          if (G->n_notes >= MAX_REVIEWS) { send_error(s, 500, "Notes limit reached"); return; }
          sn = &G->notes[G->n_notes++];
          sn->id = G->next_note_id++;
          sn->user_id = me->id;
          sn->book_id = bid;
        }
        sn->page_num = pg;
        safe_copy(sn->note_text, sizeof(sn->note_text), txt);
        now_iso_offset(sn->updated, sizeof(sn->updated), 0);
        save_notes();
        send_json(s, 200, "{\"ok\":true}", NULL);
        return;
      }
    }

    /* GET /api/books/:id/pdf */
    if (strcmp(m, "GET") == 0 && strcmp(rest, "/pdf") == 0) {
      Book *b = find_book_by_id(bid);
      if (!b || !b->pdf[0]) { send_error(s, 404, "No PDF uploaded for this book"); return; }
      if (!b->pdf_allowed && (!me || strcmp(me->role, "admin") != 0)) {
        send_error(s, 403, "PDF distribution permission not confirmed by admin");
        return;
      }
      char full[512], inl[16], disp[256], safe_fn[160];
      snprintf(full, sizeof(full), "%s/uploads/%s", g_root_dir, b->pdf);
      size_t fi = 0;
      for (size_t i = 0; b->title[i] && fi + 5 < sizeof(safe_fn); i++) {
        char c = b->title[i];
        safe_fn[fi++] = (isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-') ? c : '_';
      }
      if (fi == 0) safe_copy(safe_fn, sizeof(safe_fn), "book");
      else safe_fn[fi] = '\0';
      strcat(safe_fn, ".pdf");

      query_param(req->query, "inline", inl, sizeof(inl));
      snprintf(disp, sizeof(disp), "Content-Disposition: %s; filename=\"%s\"\r\n",
               strcmp(inl, "1") == 0 ? "inline" : "attachment", safe_fn);
      serve_file(s, full, "application/pdf", disp);
      return;
    }
  }

  /* GET /api/favorites */
  if (strcmp(m, "GET") == 0 && strcmp(p, "/api/favorites") == 0) {
    if (!me) { send_error(s, 401, "Login required"); return; }
    Buf j; buf_init(&j, 1024);
    buf_adds(&j, "{\"books\":[");
    int first = 1;
    for (int i = 0; i < G->n_books; i++) {
      if (is_favorite(me->id, G->books[i].id)) {
        if (!first) buf_addc(&j, ',');
        first = 0;
        append_book_json(&j, &G->books[i], 0);
      }
    }
    buf_adds(&j, "]}");
    send_json(s, 200, j.data, NULL);
    buf_free(&j);
    return;
  }

  /* Student /my/... routes */
  if (strncmp(p, "/api/my/", 8) == 0) {
    if (!me) { send_error(s, 401, "Login required"); return; }

    /* GET /api/my/reservations */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/my/reservations") == 0) {
      Buf j; buf_init(&j, 1024);
      buf_adds(&j, "{\"reservations\":[");
      int first = 1;
      for (int i = G->n_resv - 1; i >= 0; i--) {
        Reservation *r = &G->resv[i];
        if (r->user_id != me->id) continue;
        Book *b = find_book_by_id(r->book_id);
        int pos = 0;
        for (int k = 0; k <= i; k++) if (G->resv[k].book_id == r->book_id) pos++;
        if (!first) buf_addc(&j, ',');
        first = 0;
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, r->id);
        buf_adds(&j, ",\"book_id\":"); buf_add_int(&j, r->book_id);
        buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, r->created);
        buf_adds(&j, ",\"title\":"); buf_add_json_str(&j, b ? b->title : "");
        buf_adds(&j, ",\"author\":"); buf_add_json_str(&j, b ? b->author : "");
        buf_adds(&j, ",\"available\":"); buf_add_int(&j, b ? b->available : 0);
        buf_adds(&j, ",\"position\":"); buf_add_int(&j, pos);
        buf_addc(&j, '}');
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* GET /api/my/loans */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/my/loans") == 0) {
      Buf j; buf_init(&j, 1024);
      buf_adds(&j, "{\"loans\":[");
      int first = 1;
      for (int i = G->n_loans - 1; i >= 0; i--) {
        Loan *l = &G->loans[i];
        if (l->user_id != me->id) continue;
        Book *b = find_book_by_id(l->book_id);
        if (!first) buf_addc(&j, ',');
        first = 0;
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, l->id);
        buf_adds(&j, ",\"user_id\":"); buf_add_int(&j, l->user_id);
        buf_adds(&j, ",\"book_id\":"); buf_add_int(&j, l->book_id);
        buf_adds(&j, ",\"status\":"); buf_add_json_str(&j, l->status);
        buf_adds(&j, ",\"due\":"); buf_add_json_str(&j, l->due);
        buf_adds(&j, ",\"renewed\":"); buf_add_int(&j, l->renewed);
        buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, l->created);
        buf_adds(&j, ",\"title\":"); buf_add_json_str(&j, b ? b->title : "");
        buf_adds(&j, ",\"author\":"); buf_add_json_str(&j, b ? b->author : "");
        buf_adds(&j, ",\"building\":"); buf_add_json_str(&j, b ? b->building : "");
        buf_adds(&j, ",\"floor\":"); buf_add_json_str(&j, b ? b->floor : "");
        buf_adds(&j, ",\"room\":"); buf_add_json_str(&j, b ? b->room : "");
        buf_adds(&j, ",\"rack\":"); buf_add_json_str(&j, b ? b->rack : "");
        buf_adds(&j, ",\"shelf\":"); buf_add_json_str(&j, b ? b->shelf : "");
        buf_addc(&j, '}');
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* POST /api/my/loans/:id/return */
    int lid = 0;
    if (strcmp(m, "POST") == 0 && parse_id_after(p, "/api/my/loans/", &lid, &rest) && strcmp(rest, "/return") == 0) {
      Loan *found = NULL;
      for (int i = 0; i < G->n_loans; i++) {
        if (G->loans[i].id == lid && G->loans[i].user_id == me->id && strcmp(G->loans[i].status, "borrowed") == 0) {
          found = &G->loans[i]; break;
        }
      }
      if (!found) { send_error(s, 404, "Active loan not found"); return; }
      return_loan_and_notify(found);
      send_json(s, 200, "{\"ok\":true}", NULL);
      return;
    }

    /* POST /api/my/loans/:id/renew (+7 days) */
    if (strcmp(m, "POST") == 0 && parse_id_after(p, "/api/my/loans/", &lid, &rest) && strcmp(rest, "/renew") == 0) {
      Loan *found = NULL;
      for (int i = 0; i < G->n_loans; i++) {
        if (G->loans[i].id == lid && G->loans[i].user_id == me->id && strcmp(G->loans[i].status, "borrowed") == 0) {
          found = &G->loans[i]; break;
        }
      }
      if (!found) { send_error(s, 404, "Active loan not found"); return; }
      if (found->renewed) { send_error(s, 409, "This loan has already been renewed once"); return; }
      if (book_waitlist_count(found->book_id) > 0) {
        send_error(s, 409, "Cannot renew because another reader is on the waitlist");
        return;
      }
      int yr=0, mo=0, dy=0, hr=0, mn=0, sc=0;
      time_t base_t = time(NULL);
      if (sscanf(found->due, "%d-%d-%dT%d:%d:%d", &yr, &mo, &dy, &hr, &mn, &sc) >= 3) {
        struct tm tmv;
        memset(&tmv, 0, sizeof(tmv));
        tmv.tm_year = yr - 1900; tmv.tm_mon = mo - 1; tmv.tm_mday = dy;
        tmv.tm_hour = hr; tmv.tm_min = mn; tmv.tm_sec = sc;
        time_t parsed = mktime(&tmv);
        if (parsed > base_t) base_t = parsed;
      }
      time_t next_t = base_t + 7 * 86400;
      struct tm *utc = gmtime(&next_t);
      if (utc) strftime(found->due, sizeof(found->due), "%Y-%m-%dT%H:%M:%SZ", utc);
      else now_iso_offset(found->due, sizeof(found->due), 7 * 86400);
      found->renewed = 1;
      save_loans();
      Book *b = find_book_by_id(found->book_id);
      char msg[320], due10[16];
      memcpy(due10, found->due, 10); due10[10] = '\0';
      snprintf(msg, sizeof(msg), "Renewed \"%s\" for 7 more days. New due date: %s.", b ? b->title : "Book", due10);
      add_notif(me->id, "Loan renewed", msg);
      Buf j; buf_init(&j, 128);
      buf_adds(&j, "{\"ok\":true,\"due\":"); buf_add_json_str(&j, found->due); buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* GET /api/my/notes */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/my/notes") == 0) {
      Buf j; buf_init(&j, 1024);
      buf_adds(&j, "{\"notes\":[");
      int first = 1;
      for (int i = G->n_notes - 1; i >= 0; i--) {
        StudyNote *sn = &G->notes[i];
        if (sn->user_id != me->id) continue;
        Book *b = find_book_by_id(sn->book_id);
        if (!first) buf_addc(&j, ',');
        first = 0;
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, sn->id);
        buf_adds(&j, ",\"book_id\":"); buf_add_int(&j, sn->book_id);
        buf_adds(&j, ",\"title\":"); buf_add_json_str(&j, b ? b->title : "Book");
        buf_adds(&j, ",\"author\":"); buf_add_json_str(&j, b ? b->author : "");
        buf_adds(&j, ",\"total_pages\":"); buf_add_int(&j, b ? b->pages : 0);
        buf_adds(&j, ",\"page_num\":"); buf_add_int(&j, sn->page_num);
        buf_adds(&j, ",\"note_text\":"); buf_add_json_str(&j, sn->note_text);
        buf_adds(&j, ",\"updated\":"); buf_add_json_str(&j, sn->updated);
        buf_addc(&j, '}');
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* GET /api/my/study-stats & POST /api/my/study-sessions */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/my/study-stats") == 0) {
      int total_min = 0, total_sess = 0, books_ret = 0;
      for (int i = 0; i < G->n_st_sess; i++) {
        if (G->st_sess[i].user_id == me->id) {
          total_min += G->st_sess[i].minutes;
          total_sess++;
        }
      }
      for (int i = 0; i < G->n_loans; i++) {
        if (G->loans[i].user_id == me->id && strcmp(G->loans[i].status, "returned") == 0) books_ret++;
      }
      Buf j; buf_init(&j, 1024);
      buf_adds(&j, "{\"total_minutes\":"); buf_add_int(&j, total_min);
      buf_adds(&j, ",\"total_sessions\":"); buf_add_int(&j, total_sess);
      buf_adds(&j, ",\"books_returned\":"); buf_add_int(&j, books_ret);
      buf_adds(&j, ",\"sessions\":[");
      int first = 1, shown = 0;
      for (int i = G->n_st_sess - 1; i >= 0 && shown < 20; i--) {
        StudySession *st = &G->st_sess[i];
        if (st->user_id != me->id) continue;
        if (!first) buf_addc(&j, ',');
        first = 0; shown++;
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, st->id);
        buf_adds(&j, ",\"book_id\":"); buf_add_int(&j, st->book_id);
        buf_adds(&j, ",\"book_title\":"); buf_add_json_str(&j, st->book_title);
        buf_adds(&j, ",\"minutes\":"); buf_add_int(&j, st->minutes);
        buf_adds(&j, ",\"mode\":"); buf_add_json_str(&j, st->mode);
        buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, st->created);
        buf_addc(&j, '}');
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    if (strcmp(m, "POST") == 0 && strcmp(p, "/api/my/study-sessions") == 0) {
      FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
      int mins = atoi(form_get(&ff, "minutes", "25"));
      if (mins < 1) mins = 1;
      if (mins > 480) mins = 480;
      int sbid = atoi(form_get(&ff, "book_id", "0"));
      Book *b = sbid > 0 ? find_book_by_id(sbid) : NULL;
      if (G->n_st_sess >= MAX_LOANS) {
        memmove(&G->st_sess[0], &G->st_sess[1], sizeof(StudySession) * (MAX_LOANS - 1));
        G->n_st_sess--;
      }
      StudySession *st = &G->st_sess[G->n_st_sess++];
      st->id = G->next_st_id++;
      st->user_id = me->id;
      st->book_id = b ? b->id : 0;
      safe_copy(st->book_title, sizeof(st->book_title), b ? b->title : form_get(&ff, "book_title", "General Study"));
      st->minutes = mins;
      safe_copy(st->mode, sizeof(st->mode), form_get(&ff, "mode", "focus"));
      now_iso_offset(st->created, sizeof(st->created), 0);
      save_study_sessions();
      Buf j; buf_init(&j, 64);
      buf_adds(&j, "{\"ok\":true,\"id\":"); buf_add_int(&j, st->id); buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* GET & PUT /api/my/profile */
    if (strcmp(p, "/api/my/profile") == 0) {
      if (strcmp(m, "GET") == 0) {
        Buf j; buf_init(&j, 512);
        buf_adds(&j, "{\"profile\":"); append_user_json(&j, me); buf_addc(&j, '}');
        send_json(s, 200, j.data, NULL);
        buf_free(&j);
        return;
      }
      if (strcmp(m, "PUT") == 0) {
        FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
        char name[128]; safe_copy(name, sizeof(name), form_get(&ff, "name", "")); trim_ws(name);
        if (!name[0]) { send_error(s, 400, "Name is required"); return; }
        safe_copy(me->name, sizeof(me->name), name);
        safe_copy(me->student_id, sizeof(me->student_id), form_get(&ff, "student_id", ""));
        safe_copy(me->interests, sizeof(me->interests), form_get(&ff, "interests", ""));
        save_users();
        Buf j; buf_init(&j, 512);
        buf_adds(&j, "{\"ok\":true,\"user\":"); append_user_json(&j, me); buf_addc(&j, '}');
        send_json(s, 200, j.data, NULL);
        buf_free(&j);
        return;
      }
    }

    /* GET & POST /api/my/reminders */
    if (strcmp(p, "/api/my/reminders") == 0) {
      if (strcmp(m, "GET") == 0) {
        Buf j; buf_init(&j, 512);
        buf_adds(&j, "{\"reminders\":[");
        int first = 1;
        for (int i = 0; i < G->n_rems; i++) {
          if (G->rems[i].user_id != me->id) continue;
          if (!first) buf_addc(&j, ',');
          first = 0;
          buf_adds(&j, "{\"id\":"); buf_add_int(&j, G->rems[i].id);
          buf_adds(&j, ",\"title\":"); buf_add_json_str(&j, G->rems[i].title);
          buf_adds(&j, ",\"at\":"); buf_add_json_str(&j, G->rems[i].at);
          buf_adds(&j, ",\"active\":"); buf_add_int(&j, G->rems[i].active);
          buf_addc(&j, '}');
        }
        buf_adds(&j, "]}");
        send_json(s, 200, j.data, NULL);
        buf_free(&j);
        return;
      }
      if (strcmp(m, "POST") == 0) {
        FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
        char title[192], at[40];
        safe_copy(title, sizeof(title), form_get(&ff, "title", "")); trim_ws(title);
        safe_copy(at, sizeof(at), form_get(&ff, "at", "")); trim_ws(at);
        if (!title[0] || strlen(at) < 10) { send_error(s, 400, "Valid reminder title and date/time required"); return; }
        if (G->n_rems >= MAX_REMINDERS) { send_error(s, 500, "Reminder limit reached"); return; }
        Reminder *r = &G->rems[G->n_rems++];
        r->id = G->next_rem_id++;
        r->user_id = me->id;
        safe_copy(r->title, sizeof(r->title), title);
        safe_copy(r->at, sizeof(r->at), at);
        r->active = 1;
        save_rems();
        Buf j; buf_init(&j, 64);
        buf_adds(&j, "{\"ok\":true,\"id\":"); buf_add_int(&j, r->id); buf_addc(&j, '}');
        send_json(s, 200, j.data, NULL);
        buf_free(&j);
        return;
      }
    }

    /* POST /api/my/reminders/:id/toggle */
    int rid = 0;
    if (strcmp(m, "POST") == 0 && parse_id_after(p, "/api/my/reminders/", &rid, &rest) && strcmp(rest, "/toggle") == 0) {
      Reminder *found = NULL;
      for (int i = 0; i < G->n_rems; i++) {
        if (G->rems[i].id == rid && G->rems[i].user_id == me->id) { found = &G->rems[i]; break; }
      }
      if (!found) { send_error(s, 404, "Reminder not found"); return; }
      found->active = found->active ? 0 : 1;
      save_rems();
      Buf j; buf_init(&j, 48);
      buf_adds(&j, "{\"ok\":true,\"active\":"); buf_add_int(&j, found->active); buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* DELETE /api/my/reminders/:id */
    if (strcmp(m, "DELETE") == 0 && parse_id_after(p, "/api/my/reminders/", &rid, &rest) && rest[0] == '\0') {
      for (int i = 0; i < G->n_rems; i++) {
        if (G->rems[i].id == rid && G->rems[i].user_id == me->id) {
          memmove(&G->rems[i], &G->rems[i + 1], sizeof(Reminder) * (size_t)(G->n_rems - i - 1));
          G->n_rems--;
          save_rems();
          break;
        }
      }
      send_json(s, 200, "{\"ok\":true}", NULL);
      return;
    }

    /* GET /api/my/notifications */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/my/notifications") == 0) {
      Buf j; buf_init(&j, 1024);
      buf_adds(&j, "{\"notifications\":[");
      int first = 1, count = 0;
      for (int i = G->n_notifs - 1; i >= 0 && count < 100; i--) {
        Notification *n = &G->notifs[i];
        if (n->user_id != me->id) continue;
        if (!first) buf_addc(&j, ',');
        first = 0; count++;
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, n->id);
        buf_adds(&j, ",\"title\":"); buf_add_json_str(&j, n->title);
        buf_adds(&j, ",\"message\":"); buf_add_json_str(&j, n->message);
        buf_adds(&j, ",\"read\":"); buf_add_int(&j, n->read);
        buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, n->created);
        buf_addc(&j, '}');
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* POST /api/my/notifications/read-all */
    if (strcmp(m, "POST") == 0 && strcmp(p, "/api/my/notifications/read-all") == 0) {
      for (int i = 0; i < G->n_notifs; i++) {
        if (G->notifs[i].user_id == me->id) G->notifs[i].read = 1;
      }
      save_notifs();
      send_json(s, 200, "{\"ok\":true}", NULL);
      return;
    }

    /* POST /api/my/notifications/:id/read */
    int nid = 0;
    if (strcmp(m, "POST") == 0 && parse_id_after(p, "/api/my/notifications/", &nid, &rest) && strcmp(rest, "/read") == 0) {
      for (int i = 0; i < G->n_notifs; i++) {
        if (G->notifs[i].id == nid && G->notifs[i].user_id == me->id) {
          G->notifs[i].read = 1;
          save_notifs();
          break;
        }
      }
      send_json(s, 200, "{\"ok\":true}", NULL);
      return;
    }

    /* GET /api/my/recommendations */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/my/recommendations") == 0) {
      int matched[MAX_BOOKS], nm = 0;
      char ints_copy[256];
      safe_copy(ints_copy, sizeof(ints_copy), me->interests);
      int has_interests = 0;
      char *tok_list[16]; int nt = 0;
      for (char *q = ints_copy; *q && nt < 16; ) {
        while (*q && (*q == ',' || isspace((unsigned char)*q))) q++;
        if (!*q) break;
        char *start = q;
        while (*q && *q != ',') q++;
        if (*q == ',') *q++ = '\0';
        trim_ws(start);
        if (start[0]) { tok_list[nt++] = start; has_interests = 1; }
      }

      if (has_interests) {
        for (int i = 0; i < G->n_books && nm < 8; i++) {
          for (int t = 0; t < nt; t++) {
            if (ci_str(G->books[i].category, tok_list[t]) || ci_str(tok_list[t], G->books[i].category)) {
              matched[nm++] = i;
              break;
            }
          }
        }
      }
      const char *basis = nm > 0 ? "interest match" : "popular & available";
      if (nm == 0) {
        for (int i = 0; i < G->n_books && nm < 8; i++) matched[nm++] = i;
      }

      Buf j; buf_init(&j, 2048);
      buf_adds(&j, "{\"books\":[");
      for (int i = 0; i < nm; i++) {
        if (i) buf_addc(&j, ',');
        append_book_json(&j, &G->books[matched[i]], 0);
      }
      buf_adds(&j, "],\"basis\":"); buf_add_json_str(&j, basis); buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }
  }

  /* Admin routes: /api/admin/... */
  if (strncmp(p, "/api/admin/", 11) == 0) {
    if (!me || strcmp(me->role, "admin") != 0) {
      send_error(s, 403, "Admin only");
      return;
    }

    /* GET /api/admin/stats */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/admin/stats") == 0) {
      int copies = 0, avail = 0, students = 0, loans = 0;
      for (int i = 0; i < G->n_books; i++) { copies += G->books[i].total; avail += G->books[i].available; }
      for (int i = 0; i < G->n_users; i++) if (strcmp(G->users[i].role, "student") == 0) students++;
      for (int i = 0; i < G->n_loans; i++) if (strcmp(G->loans[i].status, "borrowed") == 0) loans++;

      Buf j; buf_init(&j, 256);
      buf_adds(&j, "{\"books\":"); buf_add_int(&j, G->n_books);
      buf_adds(&j, ",\"copies\":"); buf_add_int(&j, copies);
      buf_adds(&j, ",\"available\":"); buf_add_int(&j, avail);
      buf_adds(&j, ",\"users\":"); buf_add_int(&j, students);
      buf_adds(&j, ",\"loans\":"); buf_add_int(&j, loans);
      buf_adds(&j, ",\"reservations\":"); buf_add_int(&j, G->n_resv);
      buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* GET /api/admin/books */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/admin/books") == 0) {
      Buf j; buf_init(&j, 4096);
      buf_adds(&j, "{\"books\":[");
      int first = 1;
      for (int i = G->n_books - 1; i >= 0; i--) {
        if (!first) buf_addc(&j, ',');
        first = 0;
        append_book_json(&j, &G->books[i], 1);
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* POST /api/admin/books */
    if (strcmp(m, "POST") == 0 && strcmp(p, "/api/admin/books") == 0) {
      FormFields ff;
      if (ci_str(req->content_type, "multipart/form-data")) {
        if (parse_multipart(req->content_type, req->body, req->body_len, &ff) < 0) {
          send_error(s, 400, "Only valid PDF files up to 20 MB are allowed");
          return;
        }
      } else {
        parse_json_flat(req->body, req->body_len, &ff);
      }

      char title[192], author[160];
      safe_copy(title, sizeof(title), form_get(&ff, "title", "")); trim_ws(title);
      safe_copy(author, sizeof(author), form_get(&ff, "author", "")); trim_ws(author);
      if (!title[0] || !author[0]) { send_error(s, 400, "Title and author are required"); return; }
      if (G->n_books >= MAX_BOOKS) { send_error(s, 500, "Catalog limit reached"); return; }

      int total = atoi(form_get(&ff, "total", "1"));
      if (total < 1) total = 1;
      const char *av_s = form_get(&ff, "available", "");
      int avail = av_s[0] ? atoi(av_s) : total;
      if (avail < 0) avail = 0;
      if (avail > total) avail = total;

      Book *b = &G->books[G->n_books++];
      memset(b, 0, sizeof(*b));
      b->id = G->next_book_id++;
      safe_copy(b->title, sizeof(b->title), title);
      safe_copy(b->author, sizeof(b->author), author);
      safe_copy(b->isbn, sizeof(b->isbn), form_get(&ff, "isbn", ""));
      const char *cat = form_get(&ff, "category", "");
      safe_copy(b->category, sizeof(b->category), cat[0] ? cat : "General");
      safe_copy(b->publisher, sizeof(b->publisher), form_get(&ff, "publisher", ""));
      safe_copy(b->year, sizeof(b->year), form_get(&ff, "year", ""));
      const char *lang = form_get(&ff, "language", "");
      safe_copy(b->language, sizeof(b->language), lang[0] ? lang : "English");
      b->pages = atoi(form_get(&ff, "pages", "0"));
      safe_copy(b->description, sizeof(b->description), form_get(&ff, "description", ""));
      safe_copy(b->cover, sizeof(b->cover), form_get(&ff, "cover", ""));
      b->total = total;
      b->available = avail;
      safe_copy(b->building, sizeof(b->building), form_get(&ff, "building", ""));
      safe_copy(b->floor, sizeof(b->floor), form_get(&ff, "floor", ""));
      safe_copy(b->room, sizeof(b->room), form_get(&ff, "room", ""));
      safe_copy(b->rack, sizeof(b->rack), form_get(&ff, "rack", ""));
      safe_copy(b->shelf, sizeof(b->shelf), form_get(&ff, "shelf", ""));
      if (ff.has_pdf) safe_copy(b->pdf, sizeof(b->pdf), ff.pdf_filename);
      b->pdf_allowed = strcmp(form_get(&ff, "pdf_allowed", "0"), "1") == 0 ? 1 : 0;
      now_iso_offset(b->created, sizeof(b->created), 0);
      save_books();

      char det[256];
      snprintf(det, sizeof(det), "%s (%d copies)", b->title, b->total);
      add_activity(me->id, "ADD BOOK", det);

      Buf j; buf_init(&j, 64);
      buf_adds(&j, "{\"id\":"); buf_add_int(&j, b->id); buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* PUT & DELETE /api/admin/books/:id */
    int abid = 0;
    if (parse_id_after(p, "/api/admin/books/", &abid, &rest) && rest[0] == '\0') {
      Book *b = find_book_by_id(abid);
      if (!b) { send_error(s, 404, "Book not found"); return; }

      if (strcmp(m, "PUT") == 0) {
        FormFields ff;
        if (ci_str(req->content_type, "multipart/form-data")) {
          if (parse_multipart(req->content_type, req->body, req->body_len, &ff) < 0) {
            send_error(s, 400, "Only valid PDF files up to 20 MB are allowed");
            return;
          }
        } else {
          parse_json_flat(req->body, req->body_len, &ff);
        }
        char title[192], author[160];
        safe_copy(title, sizeof(title), form_get(&ff, "title", "")); trim_ws(title);
        safe_copy(author, sizeof(author), form_get(&ff, "author", "")); trim_ws(author);
        if (!title[0] || !author[0]) { send_error(s, 400, "Title and author are required"); return; }

        int total = atoi(form_get(&ff, "total", "1"));
        if (total < 1) total = 1;
        const char *av_s = form_get(&ff, "available", "");
        int avail = av_s[0] ? atoi(av_s) : b->available;
        if (avail < 0) avail = 0;
        if (avail > total) avail = total;

        safe_copy(b->title, sizeof(b->title), title);
        safe_copy(b->author, sizeof(b->author), author);
        safe_copy(b->isbn, sizeof(b->isbn), form_get(&ff, "isbn", b->isbn));
        const char *cat = form_get(&ff, "category", b->category);
        safe_copy(b->category, sizeof(b->category), cat[0] ? cat : "General");
        safe_copy(b->publisher, sizeof(b->publisher), form_get(&ff, "publisher", b->publisher));
        safe_copy(b->year, sizeof(b->year), form_get(&ff, "year", b->year));
        const char *lang = form_get(&ff, "language", b->language);
        safe_copy(b->language, sizeof(b->language), lang[0] ? lang : "English");
        b->pages = atoi(form_get(&ff, "pages", "0"));
        safe_copy(b->description, sizeof(b->description), form_get(&ff, "description", b->description));
        safe_copy(b->cover, sizeof(b->cover), form_get(&ff, "cover", b->cover));
        b->total = total;
        b->available = avail;
        safe_copy(b->building, sizeof(b->building), form_get(&ff, "building", b->building));
        safe_copy(b->floor, sizeof(b->floor), form_get(&ff, "floor", b->floor));
        safe_copy(b->room, sizeof(b->room), form_get(&ff, "room", b->room));
        safe_copy(b->rack, sizeof(b->rack), form_get(&ff, "rack", b->rack));
        safe_copy(b->shelf, sizeof(b->shelf), form_get(&ff, "shelf", b->shelf));
        if (ff.has_pdf) {
          if (b->pdf[0]) {
            char oldp[512]; snprintf(oldp, sizeof(oldp), "%s/uploads/%s", g_root_dir, b->pdf);
            remove(oldp);
          }
          safe_copy(b->pdf, sizeof(b->pdf), ff.pdf_filename);
        }
        b->pdf_allowed = strcmp(form_get(&ff, "pdf_allowed", "0"), "1") == 0 ? 1 : 0;
        save_books();

        char det[256];
        snprintf(det, sizeof(det), "%s (#%d)", b->title, b->id);
        add_activity(me->id, "EDIT BOOK", det);
        send_json(s, 200, "{\"ok\":true}", NULL);
        return;
      }

      if (strcmp(m, "DELETE") == 0) {
        char old_title[192];
        safe_copy(old_title, sizeof(old_title), b->title);
        if (b->pdf[0]) {
          char oldp[512]; snprintf(oldp, sizeof(oldp), "%s/uploads/%s", g_root_dir, b->pdf);
          remove(oldp);
        }
        for (int i = G->n_favs - 1; i >= 0; i--)
          if (G->favs[i].book_id == abid) G->favs[i] = G->favs[--G->n_favs];
        for (int i = G->n_reviews - 1; i >= 0; i--)
          if (G->reviews[i].book_id == abid) G->reviews[i] = G->reviews[--G->n_reviews];
        for (int i = G->n_loans - 1; i >= 0; i--)
          if (G->loans[i].book_id == abid) G->loans[i] = G->loans[--G->n_loans];
        for (int i = G->n_resv - 1; i >= 0; i--)
          if (G->resv[i].book_id == abid) G->resv[i] = G->resv[--G->n_resv];

        int idx = (int)(b - G->books);
        memmove(&G->books[idx], &G->books[idx + 1], sizeof(Book) * (size_t)(G->n_books - idx - 1));
        G->n_books--;

        save_favs(); save_reviews(); save_loans(); save_resv(); save_books();
        add_activity(me->id, "DELETE BOOK", old_title);
        send_json(s, 200, "{\"ok\":true}", NULL);
        return;
      }
    }

    /* GET /api/admin/users */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/admin/users") == 0) {
      Buf j; buf_init(&j, 2048);
      buf_adds(&j, "{\"users\":[");
      int first = 1;
      for (int i = G->n_users - 1; i >= 0; i--) {
        User *u = &G->users[i];
        int al = 0;
        for (int k = 0; k < G->n_loans; k++) {
          if (G->loans[k].user_id == u->id && strcmp(G->loans[k].status, "borrowed") == 0) al++;
        }
        if (!first) buf_addc(&j, ',');
        first = 0;
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, u->id);
        buf_adds(&j, ",\"name\":"); buf_add_json_str(&j, u->name);
        buf_adds(&j, ",\"email\":"); buf_add_json_str(&j, u->email);
        buf_adds(&j, ",\"role\":"); buf_add_json_str(&j, u->role);
        buf_adds(&j, ",\"student_id\":"); buf_add_json_str(&j, u->student_id);
        buf_adds(&j, ",\"interests\":"); buf_add_json_str(&j, u->interests);
        buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, u->created);
        buf_adds(&j, ",\"active_loans\":"); buf_add_int(&j, al);
        buf_addc(&j, '}');
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* GET /api/admin/loans */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/admin/loans") == 0) {
      Buf j; buf_init(&j, 2048);
      buf_adds(&j, "{\"loans\":[");
      int first = 1;
      for (int i = G->n_loans - 1; i >= 0; i--) {
        Loan *l = &G->loans[i];
        User *u = find_user_by_id(l->user_id);
        Book *b = find_book_by_id(l->book_id);
        if (!first) buf_addc(&j, ',');
        first = 0;
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, l->id);
        buf_adds(&j, ",\"user_id\":"); buf_add_int(&j, l->user_id);
        buf_adds(&j, ",\"book_id\":"); buf_add_int(&j, l->book_id);
        buf_adds(&j, ",\"status\":"); buf_add_json_str(&j, l->status);
        buf_adds(&j, ",\"due\":"); buf_add_json_str(&j, l->due);
        buf_adds(&j, ",\"renewed\":"); buf_add_int(&j, l->renewed);
        buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, l->created);
        buf_adds(&j, ",\"user_name\":"); buf_add_json_str(&j, u ? u->name : "Unknown");
        buf_adds(&j, ",\"user_email\":"); buf_add_json_str(&j, u ? u->email : "");
        buf_adds(&j, ",\"title\":"); buf_add_json_str(&j, b ? b->title : "Deleted Book");
        buf_addc(&j, '}');
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* POST /api/admin/loans/:id/return */
    int alid = 0;
    if (strcmp(m, "POST") == 0 && parse_id_after(p, "/api/admin/loans/", &alid, &rest) && strcmp(rest, "/return") == 0) {
      Loan *found = NULL;
      for (int i = 0; i < G->n_loans; i++) {
        if (G->loans[i].id == alid && strcmp(G->loans[i].status, "borrowed") == 0) {
          found = &G->loans[i]; break;
        }
      }
      if (!found) { send_error(s, 404, "Active loan not found"); return; }
      return_loan_and_notify(found);
      Book *b = find_book_by_id(found->book_id);
      char det[256];
      snprintf(det, sizeof(det), "Loan #%d (%s)", found->id, b ? b->title : "Book");
      add_activity(me->id, "RETURN LOAN", det);
      send_json(s, 200, "{\"ok\":true}", NULL);
      return;
    }

    /* GET /api/admin/reservations */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/admin/reservations") == 0) {
      Buf j; buf_init(&j, 1024);
      buf_adds(&j, "{\"reservations\":[");
      int first = 1;
      for (int i = 0; i < G->n_resv; i++) {
        Reservation *r = &G->resv[i];
        User *u = find_user_by_id(r->user_id);
        Book *b = find_book_by_id(r->book_id);
        if (!first) buf_addc(&j, ',');
        first = 0;
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, r->id);
        buf_adds(&j, ",\"user_name\":"); buf_add_json_str(&j, u ? u->name : "");
        buf_adds(&j, ",\"user_email\":"); buf_add_json_str(&j, u ? u->email : "");
        buf_adds(&j, ",\"title\":"); buf_add_json_str(&j, b ? b->title : "");
        buf_adds(&j, ",\"available\":"); buf_add_int(&j, b ? b->available : 0);
        buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, r->created);
        buf_addc(&j, '}');
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* POST /api/admin/announce */
    if (strcmp(m, "POST") == 0 && strcmp(p, "/api/admin/announce") == 0) {
      FormFields ff; parse_json_flat(req->body, req->body_len, &ff);
      char title[192], msg[512];
      safe_copy(title, sizeof(title), form_get(&ff, "title", "")); trim_ws(title);
      safe_copy(msg, sizeof(msg), form_get(&ff, "message", "")); trim_ws(msg);
      if (!title[0] || !msg[0]) { send_error(s, 400, "Title and message are required"); return; }
      int sent = 0;
      for (int i = 0; i < G->n_users; i++) {
        if (strcmp(G->users[i].role, "student") == 0) {
          add_notif(G->users[i].id, title, msg);
          sent++;
        }
      }
      char det[256];
      snprintf(det, sizeof(det), "%s (%d students)", title, sent);
      add_activity(me->id, "ANNOUNCEMENT", det);
      Buf j; buf_init(&j, 64);
      buf_adds(&j, "{\"sent\":"); buf_add_int(&j, sent); buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* GET /api/admin/activity */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/admin/activity") == 0) {
      Buf j; buf_init(&j, 2048);
      buf_adds(&j, "{\"activity\":[");
      int first = 1, cnt = 0;
      for (int i = G->n_acts - 1; i >= 0 && cnt < 100; i--) {
        Activity *a = &G->acts[i];
        User *au = find_user_by_id(a->admin_id);
        if (!first) buf_addc(&j, ',');
        first = 0; cnt++;
        buf_adds(&j, "{\"id\":"); buf_add_int(&j, a->id);
        buf_adds(&j, ",\"action\":"); buf_add_json_str(&j, a->action);
        buf_adds(&j, ",\"details\":"); buf_add_json_str(&j, a->details);
        buf_adds(&j, ",\"admin_name\":"); buf_add_json_str(&j, au ? au->name : "Admin");
        buf_adds(&j, ",\"created\":"); buf_add_json_str(&j, a->created);
        buf_addc(&j, '}');
      }
      buf_adds(&j, "]}");
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }

    /* GET /api/admin/export?type=books|loans|activity */
    if (strcmp(m, "GET") == 0 && strcmp(p, "/api/admin/export") == 0) {
      char tp[32]; query_param(req->query, "type", tp, sizeof(tp));
      Buf csv; buf_init(&csv, 4096);
      if (strcmp(tp, "loans") == 0) {
        buf_adds(&csv, "id,book_title,user_name,user_email,status,due,renewed,created\n");
        for (int i = 0; i < G->n_loans; i++) {
          Loan *l = &G->loans[i];
          User *u = find_user_by_id(l->user_id);
          Book *b = find_book_by_id(l->book_id);
          buf_add_int(&csv, l->id); buf_addc(&csv, ',');
          csv_cell(&csv, b ? b->title : ""); buf_addc(&csv, ',');
          csv_cell(&csv, u ? u->name : ""); buf_addc(&csv, ',');
          csv_cell(&csv, u ? u->email : ""); buf_addc(&csv, ',');
          csv_cell(&csv, l->status); buf_addc(&csv, ',');
          csv_cell(&csv, l->due); buf_addc(&csv, ',');
          buf_add_int(&csv, l->renewed); buf_addc(&csv, ',');
          csv_cell(&csv, l->created); buf_addc(&csv, '\n');
        }
        send_response(s, 200, "OK", "text/csv; charset=utf-8", "Content-Disposition: attachment; filename=\"bg09-loans.csv\"\r\n", csv.data, csv.len);
      } else if (strcmp(tp, "activity") == 0) {
        buf_adds(&csv, "id,action,details,admin_name,created\n");
        for (int i = 0; i < G->n_acts; i++) {
          Activity *a = &G->acts[i];
          User *au = find_user_by_id(a->admin_id);
          buf_add_int(&csv, a->id); buf_addc(&csv, ',');
          csv_cell(&csv, a->action); buf_addc(&csv, ',');
          csv_cell(&csv, a->details); buf_addc(&csv, ',');
          csv_cell(&csv, au ? au->name : "Admin"); buf_addc(&csv, ',');
          csv_cell(&csv, a->created); buf_addc(&csv, '\n');
        }
        send_response(s, 200, "OK", "text/csv; charset=utf-8", "Content-Disposition: attachment; filename=\"bg09-activity.csv\"\r\n", csv.data, csv.len);
      } else {
        buf_adds(&csv, "id,title,author,isbn,category,publisher,year,language,pages,total,available,building,floor,room,rack,shelf,description\n");
        for (int i = 0; i < G->n_books; i++) {
          Book *b = &G->books[i];
          buf_add_int(&csv, b->id); buf_addc(&csv, ',');
          csv_cell(&csv, b->title); buf_addc(&csv, ','); csv_cell(&csv, b->author); buf_addc(&csv, ',');
          csv_cell(&csv, b->isbn); buf_addc(&csv, ','); csv_cell(&csv, b->category); buf_addc(&csv, ',');
          csv_cell(&csv, b->publisher); buf_addc(&csv, ','); csv_cell(&csv, b->year); buf_addc(&csv, ',');
          csv_cell(&csv, b->language); buf_addc(&csv, ','); buf_add_int(&csv, b->pages); buf_addc(&csv, ',');
          buf_add_int(&csv, b->total); buf_addc(&csv, ','); buf_add_int(&csv, b->available); buf_addc(&csv, ',');
          csv_cell(&csv, b->building); buf_addc(&csv, ','); csv_cell(&csv, b->floor); buf_addc(&csv, ',');
          csv_cell(&csv, b->room); buf_addc(&csv, ','); csv_cell(&csv, b->rack); buf_addc(&csv, ',');
          csv_cell(&csv, b->shelf); buf_addc(&csv, ','); csv_cell(&csv, b->description); buf_addc(&csv, '\n');
        }
        send_response(s, 200, "OK", "text/csv; charset=utf-8", "Content-Disposition: attachment; filename=\"bg09-catalog.csv\"\r\n", csv.data, csv.len);
      }
      buf_free(&csv);
      return;
    }

    /* POST /api/admin/books/import */
    if (strcmp(m, "POST") == 0 && strcmp(p, "/api/admin/books/import") == 0) {
      /* Extract large "csv" JSON string field */
      const char *csv_key = strstr(req->body ? req->body : "", "\"csv\"");
      if (!csv_key) { send_error(s, 400, "CSV text is required"); return; }
      const char *q = strchr(csv_key + 5, '"');
      if (!q) { send_error(s, 400, "Invalid CSV payload"); return; }
      q++;
      Buf raw_csv; buf_init(&raw_csv, 4096);
      while (*q && *q != '"') {
        if (*q == '\\' && *(q + 1)) {
          q++;
          if (*q == 'n') buf_addc(&raw_csv, '\n');
          else if (*q == 'r') buf_addc(&raw_csv, '\r');
          else if (*q == 't') buf_addc(&raw_csv, '\t');
          else buf_addc(&raw_csv, *q);
        } else {
          buf_addc(&raw_csv, *q);
        }
        q++;
      }

      int imported = 0, skipped = 0, row_num = 0;
      char *line_ptr = raw_csv.data;
      while (line_ptr && *line_ptr) {
        char *nl = strchr(line_ptr, '\n');
        if (nl) *nl = '\0';
        size_t llen = strlen(line_ptr);
        if (llen > 0 && line_ptr[llen - 1] == '\r') line_ptr[--llen] = '\0';
        if (llen > 0) {
          /* Parse up to 16 CSV columns */
          char cols[16][512];
          memset(cols, 0, sizeof(cols));
          int col = 0;
          const char *cp = line_ptr;
          while (*cp && col < 16) {
            size_t ci = 0;
            if (*cp == '"') {
              cp++;
              while (*cp) {
                if (*cp == '"' && *(cp + 1) == '"') { if (ci + 1 < 512) cols[col][ci++] = '"'; cp += 2; }
                else if (*cp == '"') { cp++; break; }
                else { if (ci + 1 < 512) cols[col][ci++] = *cp; cp++; }
              }
              if (*cp == ',') cp++;
            } else {
              while (*cp && *cp != ',') { if (ci + 1 < 512) cols[col][ci++] = *cp; cp++; }
              if (*cp == ',') cp++;
            }
            cols[col][ci] = '\0';
            trim_ws(cols[col]);
            col++;
          }
          if (row_num == 0 && ci_cmp(cols[0], "title") == 0) {
            row_num++;
            line_ptr = nl ? nl + 1 : NULL;
            continue;
          }
          row_num++;
          if (!cols[0][0] || !cols[1][0] || G->n_books >= MAX_BOOKS) {
            skipped++;
          } else {
            Book *b = &G->books[G->n_books++];
            memset(b, 0, sizeof(*b));
            b->id = G->next_book_id++;
            safe_copy(b->title, sizeof(b->title), cols[0]);
            safe_copy(b->author, sizeof(b->author), cols[1]);
            safe_copy(b->isbn, sizeof(b->isbn), cols[2]);
            safe_copy(b->category, sizeof(b->category), cols[3][0] ? cols[3] : "General");
            safe_copy(b->publisher, sizeof(b->publisher), cols[4]);
            safe_copy(b->year, sizeof(b->year), cols[5]);
            safe_copy(b->language, sizeof(b->language), cols[6][0] ? cols[6] : "English");
            b->pages = atoi(cols[7]);
            b->total = atoi(cols[8]) > 0 ? atoi(cols[8]) : 1;
            b->available = cols[9][0] ? atoi(cols[9]) : b->total;
            if (b->available < 0) b->available = 0;
            if (b->available > b->total) b->available = b->total;
            safe_copy(b->building, sizeof(b->building), cols[10]);
            safe_copy(b->floor, sizeof(b->floor), cols[11]);
            safe_copy(b->room, sizeof(b->room), cols[12]);
            safe_copy(b->rack, sizeof(b->rack), cols[13]);
            safe_copy(b->shelf, sizeof(b->shelf), cols[14]);
            safe_copy(b->description, sizeof(b->description), cols[15]);
            now_iso_offset(b->created, sizeof(b->created), 0);
            imported++;
          }
        }
        line_ptr = nl ? nl + 1 : NULL;
      }
      buf_free(&raw_csv);
      if (imported > 0) {
        save_books();
        char det[128]; snprintf(det, sizeof(det), "Imported %d books via CSV", imported);
        add_activity(me->id, "IMPORT BOOKS", det);
      }
      Buf j; buf_init(&j, 64);
      buf_adds(&j, "{\"imported\":"); buf_add_int(&j, imported);
      buf_adds(&j, ",\"skipped\":"); buf_add_int(&j, skipped); buf_addc(&j, '}');
      send_json(s, 200, j.data, NULL);
      buf_free(&j);
      return;
    }
  }

  send_error(s, 404, "API route not found");
}

/* ==================== HTTP Socket Parsing & Main Loop ==================== */

static void handle_client(sock_t c) {
  char *hdr = (char *)malloc(MAX_HDR_BUF);
  if (!hdr) { close_sock(c); return; }
  size_t total = 0;
  char *hdr_end = NULL;

  while (total + 1 < MAX_HDR_BUF) {
    int n = recv(c, hdr + total, (int)(MAX_HDR_BUF - 1 - total), 0);
    if (n <= 0) break;
    total += (size_t)n;
    hdr[total] = '\0';
    hdr_end = strstr(hdr, "\r\n\r\n");
    if (hdr_end) break;
  }

  if (!hdr_end) {
    free(hdr);
    close_sock(c);
    return;
  }

  size_t hdr_bytes = (size_t)(hdr_end - hdr) + 4;
  *hdr_end = '\0';

  HttpReq req;
  memset(&req, 0, sizeof(req));

  char *line_end = strstr(hdr, "\r\n");
  if (line_end) *line_end = '\0';
  char raw_target[1024] = "/";
  if (sscanf(hdr, "%15s %1023s", req.method, raw_target) < 2) {
    free(hdr);
    close_sock(c);
    return;
  }

  char *qm = strchr(raw_target, '?');
  if (qm) {
    *qm = '\0';
    safe_copy(req.query, sizeof(req.query), qm + 1);
  }
  safe_copy(req.path, sizeof(req.path), raw_target);

  size_t content_len = 0;
  if (line_end) {
    char *cur = line_end + 2;
    while (cur && *cur) {
      char *nxt = strstr(cur, "\r\n");
      if (nxt) *nxt = '\0';
      if (ci_str(cur, "Content-Length:") == cur) {
        content_len = (size_t)strtoull(cur + 15, NULL, 10);
      } else if (ci_str(cur, "Content-Type:") == cur) {
        const char *v = cur + 13;
        while (*v && isspace((unsigned char)*v)) v++;
        safe_copy(req.content_type, sizeof(req.content_type), v);
      } else if (ci_str(cur, "Cookie:") == cur) {
        const char *v = cur + 7;
        while (*v && isspace((unsigned char)*v)) v++;
        safe_copy(req.cookie, sizeof(req.cookie), v);
      }
      if (!nxt) break;
      cur = nxt + 2;
    }
  }

  if (content_len > MAX_REQ_BODY) {
    send_error(c, 400, "Payload too large");
    free(hdr);
    close_sock(c);
    return;
  }

  if (content_len > 0) {
    req.body = (char *)malloc(content_len + 1);
    if (!req.body) {
      send_error(c, 500, "Out of memory");
      free(hdr);
      close_sock(c);
      return;
    }
    size_t already = total - hdr_bytes;
    if (already > content_len) already = content_len;
    if (already > 0) memcpy(req.body, hdr + hdr_bytes, already);
    size_t got = already;
    while (got < content_len) {
      int n = recv(c, req.body + got, (int)((content_len - got) > 65536 ? 65536 : (content_len - got)), 0);
      if (n <= 0) break;
      got += (size_t)n;
    }
    req.body[got] = '\0';
    req.body_len = got;
  }
  free(hdr);

  if (strncmp(req.path, "/api/", 5) == 0 || strcmp(req.path, "/api") == 0) {
    handle_api(c, &req);
  } else if (strcmp(req.method, "GET") == 0) {
    if (strstr(req.path, "..")) {
      send_error(c, 403, "Forbidden");
    } else {
      char rel[512], full[512];
      safe_copy(rel, sizeof(rel), strcmp(req.path, "/") == 0 ? "/index.html" : req.path);
      snprintf(full, sizeof(full), "%s/public%s", g_root_dir, rel);
      serve_file(c, full, mime_for(rel), NULL);
    }
  } else {
    send_error(c, 404, "Not found");
  }

  free(req.body);
  close_sock(c);
}

int main(int argc, char **argv) {
  srand((unsigned int)time(NULL));
  int port = DEFAULT_PORT;
  const char *env_port = getenv("PORT");
  if (env_port && atoi(env_port) > 0) port = atoi(env_port);
  if (argc > 1 && atoi(argv[1]) > 0) port = atoi(argv[1]);

  /* Auto-detect project root (supports running from root or c-program/) */
  FILE *probe = fopen("public/index.html", "r");
  if (probe) {
    fclose(probe);
    safe_copy(g_root_dir, sizeof(g_root_dir), ".");
  } else {
    probe = fopen("../public/index.html", "r");
    if (probe) {
      fclose(probe);
      safe_copy(g_root_dir, sizeof(g_root_dir), "..");
    }
  }

  char ddir[512], udir[512];
  snprintf(ddir, sizeof(ddir), "%s/data", g_root_dir);
  snprintf(udir, sizeof(udir), "%s/uploads", g_root_dir);
  make_dir(ddir);
  make_dir(udir);

  G = (Store *)calloc(1, sizeof(Store));
  if (!G) { fprintf(stderr, "Failed to allocate store\n"); return 1; }
  load_store();
  seed_defaults();

#ifdef _WIN32
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    fprintf(stderr, "WSAStartup failed\n");
    return 1;
  }
#endif

  sock_t srv = socket(AF_INET, SOCK_STREAM, 0);
  if (srv == INVALID_SOCK) { fprintf(stderr, "socket() failed\n"); return 1; }

  int yes = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons((uint16_t)port);

  if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    fprintf(stderr, "bind() on port %d failed\n", port);
    close_sock(srv);
    return 1;
  }
  if (listen(srv, 64) != 0) {
    fprintf(stderr, "listen() failed\n");
    close_sock(srv);
    return 1;
  }

  printf("BG09 C Backend running: http://localhost:%d\n", port);
  fflush(stdout);

  for (;;) {
    struct sockaddr_in cli_addr;
    socklen_t cli_len = sizeof(cli_addr);
    sock_t c = accept(srv, (struct sockaddr *)&cli_addr, &cli_len);
    if (c == INVALID_SOCK) continue;

#ifdef _WIN32
    DWORD tv = 5000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
#else
    struct timeval tv = { 5, 0 };
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
    handle_client(c);
  }

  close_sock(srv);
  free(G);
  return 0;
}
