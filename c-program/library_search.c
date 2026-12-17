/* BG09 C implementation: Library Book Search (custom list + physical shelf location).
   Compile: gcc -std=c99 -O2 -Wall c-program/library_search.c -o bg09
   Run: ./bg09 (Windows: bg09.exe)
*/
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#define MAX 200
#define LEN 120

typedef struct {
  char title[LEN], author[LEN], category[LEN];
  char building[40], floor[20], room[40], rack[30], shelf[30];
  int total, available;
} Book;

void trim(char *s) {
  s[strcspn(s, "\r\n")] = 0;
}

void lower(const char *a, char *b) {
  int i;
  for (i = 0; a[i]; i++) b[i] = (char)tolower((unsigned char)a[i]);
  b[i] = 0;
}

void flush_line(void) {
  int c;
  while ((c = getchar()) != '\n' && c != EOF) {}
}

int search(Book b[], int n, const char *t) {
  char x[LEN], y[LEN];
  lower(t, x);
  for (int i = 0; i < n; i++) {
    lower(b[i].title, y);
    if (strcmp(x, y) == 0) return i;
  }
  return -1;
}

int main(void) {
  Book b[MAX] = {
    {"The Alchemist", "Paulo Coelho", "Fiction", "A Block", "1", "Room 101", "Rack 01", "Shelf 02", 3, 3},
    {"Wings of Fire", "A. P. J. Abdul Kalam", "Biography", "A Block", "1", "Room 101", "Rack 02", "Shelf 01", 2, 2},
    {"Atomic Habits", "James Clear", "Self-help", "B Block", "2", "Room 204", "Rack 03", "Shelf 04", 4, 4},
    {"A Brief History of Time", "Stephen Hawking", "Science", "B Block", "2", "Room 205", "Rack 01", "Shelf 03", 2, 2}
  };
  int n = 4, ch, pos;
  char title[LEN];

  puts("=== BG09 SMART DIGITAL LIBRARY (PROBLEM #29: LIBRARY BOOK SEARCH) ===");
  do {
    puts("\n1. Enter a new small library list (accept book names)");
    puts("2. Display library book list");
    puts("3. Search book title (availability & position in list)");
    puts("4. Add a book with shelf location");
    puts("5. Exit");
    printf("Choice: ");
    if (scanf("%d", &ch) != 1) {
      flush_line();
      ch = 0;
      continue;
    }
    flush_line();

    if (ch == 1) {
      int count = 0;
      printf("How many books in your library list (1-%d)? ", MAX);
      if (scanf("%d", &count) != 1 || count < 1 || count > MAX) {
        flush_line();
        puts("Invalid count.");
        continue;
      }
      flush_line();
      n = 0;
      for (int i = 0; i < count; i++) {
        memset(&b[n], 0, sizeof(Book));
        printf("Enter book #%d title: ", i + 1);
        fgets(b[n].title, LEN, stdin);
        trim(b[n].title);
        if (!b[n].title[0]) {
          puts("Title cannot be empty. Try again.");
          i--;
          continue;
        }
        strcpy(b[n].author, "Library Collection");
        strcpy(b[n].category, "General");
        strcpy(b[n].building, "Main Block");
        strcpy(b[n].floor, "1");
        strcpy(b[n].room, "Room 101");
        strcpy(b[n].rack, "Rack 01");
        snprintf(b[n].shelf, sizeof(b[n].shelf), "Shelf %02d", i + 1);
        b[n].total = 1;
        b[n].available = 1;
        n++;
      }
      printf("Accepted %d books into the library list.\n", n);
    } else if (ch == 2) {
      if (n == 0) puts("The library list is empty.");
      for (int i = 0; i < n; i++) {
        printf("%d. %s | %s | %d/%d available\n", i + 1, b[i].title, b[i].author, b[i].available, b[i].total);
      }
    } else if (ch == 3) {
      printf("Enter book title to search: ");
      fgets(title, LEN, stdin);
      trim(title);
      pos = search(b, n, title);
      if (pos < 0) {
        printf("NOT AVAILABLE: \"%s\" was not found in the library list of %d book(s).\n", title, n);
      } else {
        Book *x = &b[pos];
        printf("%s: %s\n", x->available > 0 ? "AVAILABLE" : "CURRENTLY CHECKED OUT (0 copies free)", x->title);
        printf("Position in list: %d of %d\n", pos + 1, n);
        printf("Author: %s | Copies: %d/%d\n", x->author, x->available, x->total);
        printf("Location: %s, Floor %s, %s, %s, %s\n", x->building, x->floor, x->room, x->rack, x->shelf);
      }
    } else if (ch == 4) {
      if (n == MAX) { puts("List full."); continue; }
      memset(&b[n], 0, sizeof(Book));
      printf("Title: "); fgets(b[n].title, LEN, stdin); trim(b[n].title);
      if (!b[n].title[0] || search(b, n, b[n].title) >= 0) {
        puts("Empty or duplicate title.");
        continue;
      }
      printf("Author: "); fgets(b[n].author, LEN, stdin); trim(b[n].author);
      printf("Category: "); fgets(b[n].category, LEN, stdin); trim(b[n].category);
      printf("Building: "); fgets(b[n].building, 40, stdin); trim(b[n].building);
      printf("Floor: "); fgets(b[n].floor, 20, stdin); trim(b[n].floor);
      printf("Room: "); fgets(b[n].room, 40, stdin); trim(b[n].room);
      printf("Rack: "); fgets(b[n].rack, 30, stdin); trim(b[n].rack);
      printf("Shelf: "); fgets(b[n].shelf, 30, stdin); trim(b[n].shelf);
      printf("Copies: ");
      if (scanf("%d", &b[n].total) != 1) b[n].total = 1;
      flush_line();
      if (b[n].total < 1) b[n].total = 1;
      b[n].available = b[n].total;
      n++;
      printf("Added at position %d.\n", n);
    } else if (ch == 5) {
      puts("Goodbye.");
    } else {
      puts("Choose 1-5.");
    }
  } while (ch != 5);

  return 0;
}
