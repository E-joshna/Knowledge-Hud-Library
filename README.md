# BG09 — Knowledge Hub Library (Smart Digital Library)

## Contents
- `c-program/server.c`: Complete pure-C99 HTTP backend server (Winsock2 on Windows, POSIX sockets on Linux/macOS) serving the frontend, REST APIs, SHA-256 salted auth, session cookies, flat-file persistence (`data/*.dat`), and multipart PDF uploads (`uploads/`).
- `c-program/library_search.c`: Standalone C CLI program for book search and physical shelf location.
- `server.js`: Express + `node:sqlite` (or `better-sqlite3`) fallback backend with identical REST APIs.
- `public/`: Responsive green-and-white website (`index.html`, `style.css`, `app.js`) featuring catalog search/filtering, interactive campus shelf map, book detail & PDF reader modals, Student Study Hub, and Admin Control Centre.
- `uploads/`: Uploaded PDF storage (served only via gated `/api/books/:id/pdf`).

## Option A: Run with the C Language Backend
Compile (Windows MinGW/TDM-GCC):
```powershell
gcc -std=c99 -O2 -Wall -Wextra c-program\server.c -o bg09_server.exe -lws2_32
.\bg09_server.exe 3000
```

Compile (Linux / macOS / WSL):
```bash
gcc -std=c99 -O2 -Wall -Wextra c-program/server.c -o bg09_server
./bg09_server 3000
```

Open `http://localhost:3000`.

> Note: On Windows systems with strict Device Guard / Application Control policies, unsigned locally compiled `.exe` binaries may be blocked from executing unless signed or permitted by your administrator (or run inside WSL/Linux).

## Option B: Run with the Node.js Backend
1. Install Node.js 18+ (uses built-in `node:sqlite` on Node 22.5+ / 26+, or optional `better-sqlite3`).
2. Run `npm install --omit=optional`.
3. Run `npm start` (or `node server.js`).
4. Open `http://localhost:3000`.

## Demo Credentials
- **Student**: `student@bg09.local` / `Student123!`
- **Admin**: `admin@bg09.local` / `ChangeMe123!`

## Standalone C CLI Program
```powershell
cd c-program
gcc library_search.c -o bg09.exe
.\bg09.exe
```
