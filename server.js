const express = require('express');
const session = require('express-session');
const helmet = require('helmet');
const bcrypt = require('bcryptjs');
const multer = require('multer');
const path = require('path');
const fs = require('fs');

function openDatabase(dbPath) {
  try {
    const BetterSqlite3 = require('better-sqlite3');
    return new BetterSqlite3(dbPath);
  } catch (_) {
    const { DatabaseSync } = require('node:sqlite');
    const raw = new DatabaseSync(dbPath);
    return {
      exec: (sql) => raw.exec(sql),
      pragma: (str) => raw.exec(`PRAGMA ${str}`),
      prepare: (sql) => raw.prepare(sql),
      transaction: (fn) => (...args) => {
        raw.exec('BEGIN IMMEDIATE');
        try {
          const res = fn(...args);
          raw.exec('COMMIT');
          return res;
        } catch (err) {
          try {
            raw.exec('ROLLBACK');
          } catch (_) {}
          throw err;
        }
      }
    };
  }
}

const ROOT = __dirname;
const DATA = path.join(ROOT, 'data');
const UP = path.join(ROOT, 'uploads');

// Load .env if present (zero-dependency)
const envPath = path.join(ROOT, '.env');
if (fs.existsSync(envPath)) {
  for (const rawLine of fs.readFileSync(envPath, 'utf8').split(/\r?\n/)) {
    const line = rawLine.trim();
    if (!line || line.startsWith('#')) continue;
    const eq = line.indexOf('=');
    if (eq > 0) {
      const key = line.slice(0, eq).trim();
      const val = line.slice(eq + 1).trim().replace(/^['"]|['"]$/g, '');
      if (!(key in process.env)) process.env[key] = val;
    }
  }
}

fs.mkdirSync(DATA, { recursive: true });
fs.mkdirSync(UP, { recursive: true });

const app = express();
app.set('trust proxy', 1);
const PORT = process.env.PORT || 3000;

app.use(helmet({ contentSecurityPolicy: false }));
app.use(express.json({ limit: '1mb' }));
app.use(express.urlencoded({ extended: true }));
app.use(
  session({
    secret: process.env.SESSION_SECRET || 'dev-secret-change-me',
    resave: false,
    saveUninitialized: false,
    cookie: {
      httpOnly: true,
      sameSite: 'lax',
      secure: process.env.NODE_ENV === 'production',
      maxAge: 43200000
    }
  })
);
app.use(
  express.static(path.join(ROOT, 'public'), {
    etag: false,
    lastModified: false,
    setHeaders: (res) => {
      res.setHeader('Cache-Control', 'no-store, no-cache, must-revalidate, proxy-revalidate');
    }
  })
);

const db = openDatabase(path.join(DATA, 'library.db'));
db.pragma('journal_mode = WAL');
db.pragma('foreign_keys = ON');

db.exec(`
CREATE TABLE IF NOT EXISTS users(
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL,
  email TEXT UNIQUE NOT NULL,
  password TEXT NOT NULL,
  role TEXT DEFAULT 'student',
  student_id TEXT DEFAULT '',
  interests TEXT DEFAULT '',
  created TEXT DEFAULT CURRENT_TIMESTAMP
);
CREATE TABLE IF NOT EXISTS books(
  id INTEGER PRIMARY KEY,
  title TEXT NOT NULL,
  author TEXT NOT NULL,
  isbn TEXT DEFAULT '',
  category TEXT DEFAULT 'General',
  publisher TEXT DEFAULT '',
  year TEXT DEFAULT '',
  language TEXT DEFAULT 'English',
  pages INTEGER DEFAULT 0,
  description TEXT DEFAULT '',
  cover TEXT DEFAULT '',
  total INTEGER DEFAULT 1,
  available INTEGER DEFAULT 1,
  building TEXT DEFAULT '',
  floor TEXT DEFAULT '',
  room TEXT DEFAULT '',
  rack TEXT DEFAULT '',
  shelf TEXT DEFAULT '',
  pdf TEXT DEFAULT '',
  pdf_allowed INTEGER DEFAULT 0,
  created TEXT DEFAULT CURRENT_TIMESTAMP
);
CREATE TABLE IF NOT EXISTS favorites(
  user_id INTEGER,
  book_id INTEGER,
  PRIMARY KEY(user_id, book_id)
);
CREATE TABLE IF NOT EXISTS loans(
  id INTEGER PRIMARY KEY,
  user_id INTEGER,
  book_id INTEGER,
  status TEXT DEFAULT 'borrowed',
  due TEXT,
  returned_at TEXT,
  created TEXT DEFAULT CURRENT_TIMESTAMP
);
CREATE TABLE IF NOT EXISTS reminders(
  id INTEGER PRIMARY KEY,
  user_id INTEGER,
  title TEXT NOT NULL,
  at TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS notifications(
  id INTEGER PRIMARY KEY,
  user_id INTEGER,
  title TEXT NOT NULL,
  message TEXT NOT NULL,
  read INTEGER DEFAULT 0,
  created TEXT DEFAULT CURRENT_TIMESTAMP
);
CREATE TABLE IF NOT EXISTS reviews(
  id INTEGER PRIMARY KEY,
  user_id INTEGER,
  book_id INTEGER,
  rating INTEGER,
  body TEXT DEFAULT '',
  created TEXT DEFAULT CURRENT_TIMESTAMP,
  UNIQUE(user_id, book_id)
);
CREATE TABLE IF NOT EXISTS reservations(
  id INTEGER PRIMARY KEY,
  user_id INTEGER,
  book_id INTEGER,
  created TEXT DEFAULT CURRENT_TIMESTAMP,
  UNIQUE(user_id, book_id)
);
CREATE TABLE IF NOT EXISTS activity(
  id INTEGER PRIMARY KEY,
  admin_id INTEGER,
  action TEXT,
  details TEXT,
  created TEXT DEFAULT CURRENT_TIMESTAMP
);
CREATE TABLE IF NOT EXISTS notes(
  id INTEGER PRIMARY KEY,
  user_id INTEGER,
  book_id INTEGER,
  page_num INTEGER DEFAULT 0,
  note_text TEXT DEFAULT '',
  updated TEXT DEFAULT CURRENT_TIMESTAMP,
  UNIQUE(user_id, book_id)
);
CREATE TABLE IF NOT EXISTS study_sessions(
  id INTEGER PRIMARY KEY,
  user_id INTEGER,
  book_id INTEGER DEFAULT 0,
  book_title TEXT DEFAULT '',
  minutes INTEGER DEFAULT 25,
  mode TEXT DEFAULT 'focus',
  created TEXT DEFAULT CURRENT_TIMESTAMP
);
CREATE TABLE IF NOT EXISTS book_requests(
  id INTEGER PRIMARY KEY,
  title TEXT NOT NULL,
  author TEXT DEFAULT '',
  category TEXT DEFAULT 'General',
  requested_by TEXT DEFAULT 'Student',
  votes INTEGER DEFAULT 1,
  status TEXT DEFAULT 'pending',
  created TEXT DEFAULT CURRENT_TIMESTAMP
);
`);

// Safe migrations for pre-existing DBs
for (const sql of [
  'ALTER TABLE users ADD COLUMN created TEXT DEFAULT CURRENT_TIMESTAMP',
  'ALTER TABLE books ADD COLUMN created TEXT DEFAULT CURRENT_TIMESTAMP',
  'ALTER TABLE loans ADD COLUMN returned_at TEXT',
  'ALTER TABLE loans ADD COLUMN renewed INTEGER DEFAULT 0',
  'ALTER TABLE reviews ADD COLUMN created TEXT DEFAULT CURRENT_TIMESTAMP',
  'ALTER TABLE reminders ADD COLUMN active INTEGER DEFAULT 1'
]) {
  try {
    db.exec(sql);
  } catch (_) {}
}

const S = (s) => db.prepare(s);
const bindArgs = (a) => a.map((v) => (v === undefined ? null : v));
const run = (s, ...a) => {
  const res = S(s).run(...bindArgs(a));
  return { ...res, lastInsertRowid: Number(res.lastInsertRowid) };
};
const all = (s, ...a) => S(s).all(...bindArgs(a)).map((row) => ({ ...row }));
const get = (s, ...a) => {
  const row = S(s).get(...bindArgs(a));
  return row ? { ...row } : undefined;
};

try {
  run("UPDATE notifications SET title = 'Welcome to Knowledge Hub Library' WHERE title = 'Welcome to Leaf & Library'");
} catch (_) {}

const adminEmail = (process.env.ADMIN_EMAIL || 'admin@bg09.local').toLowerCase();
const adminPassword = process.env.ADMIN_PASSWORD || 'ChangeMe123!';

if (!get('SELECT id FROM users WHERE email = ?', adminEmail)) {
  run(
    'INSERT INTO users(name, email, password, role) VALUES(?, ?, ?, ?)',
    'Library Admin',
    adminEmail,
    bcrypt.hashSync(adminPassword, 12),
    'admin'
  );
}

if (!get('SELECT id FROM users WHERE email = ?', 'student@bg09.local')) {
  run(
    'INSERT INTO users(name, email, password, role, student_id, interests) VALUES(?, ?, ?, ?, ?, ?)',
    'Aarav Sharma',
    'student@bg09.local',
    bcrypt.hashSync('Student123!', 12),
    'student',
    'BG09-2026-042',
    'Computer Science, Science, Fiction'
  );
}

const seedCatalog = [
  ['The Alchemist', 'Paulo Coelho', '978-0062315007', 'Fiction', 'HarperOne', '1988', 'English', 208, 'A philosophical novel about Santiago, an Andalusian shepherd boy who journeys to Egypt in search of treasure and personal legend.', 4, 3, 'A Block', '1', 'Room 101', 'Rack 01', 'Shelf 02', '', 0],
  ['Wings of Fire', 'A. P. J. Abdul Kalam', '978-8173711466', 'Biography', 'Universities Press', '1999', 'English', 180, 'An inspiring autobiography tracing Dr. Kalam’s journey from Rameswaram to leading India’s space and missile programs.', 3, 3, 'A Block', '1', 'Room 101', 'Rack 02', 'Shelf 01', '', 0],
  ['Atomic Habits', 'James Clear', '978-0735211292', 'Self-help', 'Avery', '2018', 'English', 320, 'A practical framework for building good habits, breaking bad ones, and mastering tiny behaviors that lead to remarkable results.', 5, 4, 'B Block', '2', 'Room 204', 'Rack 03', 'Shelf 04', '', 0],
  ['A Brief History of Time', 'Stephen Hawking', '978-0553380163', 'Science', 'Bantam Books', '1988', 'English', 256, 'A landmark exploration of cosmology, black holes, space-time, and the origins of the universe written for curious minds.', 3, 2, 'B Block', '2', 'Room 205', 'Rack 01', 'Shelf 03', '', 0],
  ['Clean Code', 'Robert C. Martin', '978-0132350884', 'Computer Science', 'Prentice Hall', '2008', 'English', 464, 'A handbook of agile software craftsmanship covering naming, functions, refactoring, testing, and maintainable system architecture.', 4, 4, 'C Block', '1', 'Lab 102', 'Rack 01', 'Shelf 01', '', 0],
  ['Introduction to Algorithms', 'Thomas H. Cormen', '978-0262046305', 'Computer Science', 'MIT Press', '2022', 'English', 1312, 'Comprehensive reference covering data structures, graph algorithms, dynamic programming, and computational complexity.', 3, 1, 'C Block', '1', 'Lab 102', 'Rack 02', 'Shelf 03', '', 0],
  ['The C Programming Language', 'Brian W. Kernighan & Dennis Ritchie', '978-0131103627', 'Computer Science', 'Prentice Hall', '1988', 'English', 272, 'The classic concise guide to C syntax, pointers, memory management, and systems programming fundamentals. Includes BG09 Open Lab Quick Reference PDF.', 4, 4, 'C Block', '1', 'Lab 102', 'Rack 01', 'Shelf 04', 'open-c-reference.pdf', 1],
  ['Sapiens: A Brief History of Humankind', 'Yuval Noah Harari', '978-0062316097', 'History', 'Harper', '2015', 'English', 464, 'An expansive narrative examining how Homo sapiens shaped societies, agriculture, science, and shared human stories.', 3, 2, 'A Block', '2', 'Room 202', 'Rack 04', 'Shelf 02', '', 0],
  ['Cosmos', 'Carl Sagan', '978-0345539434', 'Science', 'Ballantine Books', '1980', 'English', 432, 'A poetic and scientifically rich journey through astronomy, evolution, and humanity’s place in the vast universe.', 2, 2, 'B Block', '2', 'Room 205', 'Rack 02', 'Shelf 02', '', 0],
  ['Deep Work', 'Cal Newport', '978-1455586691', 'Self-help', 'Grand Central Publishing', '2016', 'English', 296, 'Rules for focused success in a distracted world, designed for students, researchers, and knowledge workers.', 3, 3, 'B Block', '2', 'Room 204', 'Rack 03', 'Shelf 02', '', 0],
  ['Linear Algebra Done Right', 'Sheldon Axler', '978-3031410253', 'Mathematics', 'Springer', '2024', 'English', 390, 'A conceptual approach to vector spaces, eigenvalues, inner product spaces, and linear operators.', 2, 0, 'C Block', '2', 'Room 208', 'Rack 01', 'Shelf 02', '', 0],
  ['1984', 'George Orwell', '978-0451524935', 'Fiction', 'Signet Classic', '1949', 'English', 328, 'A dystopian masterpiece exploring surveillance, truth, language, and individual freedom.', 4, 4, 'A Block', '1', 'Room 101', 'Rack 03', 'Shelf 01', '', 0],
  ['Relativity: The Special and General Theory', 'Albert Einstein', '978-0486417141', 'Science', 'Dover Publications', '1916', 'English', 168, 'Einstein’s accessible public-domain exposition of special and general relativity, space-time, and gravitation.', 4, 4, 'B Block', '2', 'Room 205', 'Rack 02', 'Shelf 01', 'open-relativity.pdf', 1],
  ['On the Origin of Species', 'Charles Darwin', '978-0451529060', 'Science', 'John Murray', '1859', 'English', 502, 'The foundational public-domain work of evolutionary biology introducing natural selection and common descent.', 3, 3, 'B Block', '2', 'Room 205', 'Rack 03', 'Shelf 04', 'open-origin-of-species.pdf', 1],
  ['Meditations', 'Marcus Aurelius', '978-0140449334', 'Philosophy', 'Penguin Classics', '180', 'English', 256, 'Private Stoic reflections of Roman Emperor Marcus Aurelius on resilience, focus, duty, and calm.', 4, 4, 'A Block', '2', 'Room 202', 'Rack 01', 'Shelf 01', 'open-meditations.pdf', 1],
  ['The Republic', 'Plato', '978-0140455113', 'Philosophy', 'Oxford University Press', '375 BC', 'English', 416, 'Plato’s classic dialogue exploring justice, the Allegory of the Cave, education, and the ideal society.', 3, 3, 'A Block', '2', 'Room 202', 'Rack 02', 'Shelf 03', 'open-republic.pdf', 1],
  ['Structure and Interpretation of Computer Programs', 'Harold Abelson & Gerald Jay Sussman', '978-0262510875', 'Computer Science', 'MIT Press', '1996', 'English', 657, 'Classic MIT textbook on abstraction, recursion, interpreters, and computational thinking (Open CC BY-SA study edition).', 3, 3, 'C Block', '1', 'Lab 102', 'Rack 02', 'Shelf 02', 'open-sicp-notes.pdf', 1],
  ['The Art of War', 'Sun Tzu', '978-1599869773', 'Philosophy', 'Pax Librorum', '500 BC', 'English', 120, 'Ancient Chinese treatise on strategy, preparation, leadership, and adaptability (Public Domain Open Edition).', 4, 4, 'A Block', '2', 'Room 202', 'Rack 03', 'Shelf 01', 'open-art-of-war.pdf', 1],
  ['Frankenstein', 'Mary Wollstonecraft Shelley', '978-0486282114', 'Fiction', 'Lackington, Hughes', '1818', 'English', 280, 'Mary Shelley’s classic novel of scientific ambition, creation, and ethics (Public Domain Open Edition).', 3, 3, 'A Block', '1', 'Room 101', 'Rack 04', 'Shelf 02', 'open-frankenstein.pdf', 1],
  ['Think Python: How to Think Like a Computer Scientist', 'Allen B. Downey', '978-1491939369', 'Computer Science', "O'Reilly / Green Tea Press", '2015', 'English', 292, 'Hands-on introduction to Python programming, functions, recursion, and data structures (Open Educational Edition).', 4, 4, 'C Block', '1', 'Lab 102', 'Rack 03', 'Shelf 02', 'open-think-python.pdf', 1],
  ['Calculus Made Easy', 'Silvanus P. Thompson', '978-0312185480', 'Mathematics', 'Macmillan', '1914', 'English', 330, 'A crystal-clear, intuitive guide to differential and integral calculus (Public Domain Open Edition).', 3, 3, 'C Block', '2', 'Room 208', 'Rack 02', 'Shelf 01', 'open-calculus-made-easy.pdf', 1]
];
const insertSeed = S(
  'INSERT INTO books(title,author,isbn,category,publisher,year,language,pages,description,total,available,building,floor,room,rack,shelf,pdf,pdf_allowed) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)'
);
for (const b of seedCatalog) {
  const existing = get('SELECT id, pdf FROM books WHERE LOWER(title) = LOWER(?)', b[0]);
  if (!existing) {
    insertSeed.run(...b);
  } else if (!existing.pdf && b[16]) {
    run('UPDATE books SET pdf = ?, pdf_allowed = ? WHERE id = ?', b[16], b[17], existing.id);
  }
}
// Import the 1000-book library catalogue
const importedBooksPath = path.join(ROOT, 'library_1000_books.json');

if (fs.existsSync(importedBooksPath)) {
  const importedBooks = JSON.parse(
    fs.readFileSync(importedBooksPath, 'utf8')
  );

  let importedCount = 0;

  for (const b of importedBooks) {
    const title = String(b.title || '').trim();
    const author = String(b.author || '').trim();

    if (!title || !author) continue;

    const exists = get(
      'SELECT id FROM books WHERE LOWER(title) = LOWER(?) AND LOWER(author) = LOWER(?)',
      title,
      author
    );

    if (exists) continue;

    run(
      `INSERT INTO books
      (title, author, category, cover, total, available, rack, shelf)
      VALUES (?, ?, ?, ?, 1, 1, ?, ?)`,
      title,
      author,
      b.category || 'General',
      b.cover_url || '',
      b.rack_number ? `Rack ${b.rack_number}` : '',
      b.shelf_number ? `Shelf ${b.shelf_number}` : ''
    );

    importedCount++;
  }

  console.log(`Imported ${importedCount} new books.`);
}
for (const [name, email, sid, ints] of [
  ['Priya Nair', 'priya@bg09.local', 'BG09-2026-088', 'Science, Philosophy, Mathematics'],
  ['Rohan Verma', 'rohan@bg09.local', 'BG09-2026-104', 'Computer Science, Self-help, Fiction']
]) {
  if (!get('SELECT id FROM users WHERE email = ?', email)) {
    run(
      'INSERT INTO users(name, email, password, role, student_id, interests) VALUES(?, ?, ?, ?, ?, ?)',
      name, email, bcrypt.hashSync('Student123!', 12), 'student', sid, ints
    );
  }
}

if (!get('SELECT id FROM reviews LIMIT 1')) {
  const u1 = get('SELECT id FROM users WHERE email = ?', 'student@bg09.local')?.id;
  const u2 = get('SELECT id FROM users WHERE email = ?', 'priya@bg09.local')?.id;
  const u3 = get('SELECT id FROM users WHERE email = ?', 'rohan@bg09.local')?.id;
  const seedReviews = [
    ['Clean Code', u1, 5, 'Essential reading for writing maintainable functions and clean architecture.'],
    ['Clean Code', u2, 5, 'Helped our hackathon team refactor messy modules quickly.'],
    ['Clean Code', u3, 4, 'Dense chapters in the middle, but the naming and testing rules are gold.'],
    ['The C Programming Language', u1, 5, 'Concise and timeless. The companion lab PDF is super handy.'],
    ['The C Programming Language', u3, 4, 'Great pointer exercises; take your time with chapter 5.'],
    ['Atomic Habits', u1, 5, 'Practical 1% daily improvement system for study schedules.'],
    ['Atomic Habits', u2, 4, 'Clear habit-stacking examples that actually stick.'],
    ['Atomic Habits', u3, 3, 'Good concepts, though slightly repetitive toward the end.'],
    ['Relativity: The Special and General Theory', u2, 5, 'Surprisingly readable introduction to space-time.'],
    ['Relativity: The Special and General Theory', u1, 4, 'Love having the open PDF edition ready to read in browser.'],
    ['The Alchemist', u1, 5, 'Inspiring story, easy to finish over a weekend.'],
    ['The Alchemist', u2, 4, 'Memorable quotes and smooth pacing.'],
    ['Think Python: How to Think Like a Computer Scientist', u3, 5, 'Best beginner-friendly Python book with clear exercises.'],
    ['Meditations', u2, 5, 'Calm, focused Stoic wisdom for exam stress.']
  ];
  for (const [title, uid, rating, body] of seedReviews) {
    if (!uid) continue;
    const bk = get('SELECT id FROM books WHERE LOWER(title) = LOWER(?)', title);
    if (bk) {
      run('INSERT OR IGNORE INTO reviews(user_id, book_id, rating, body) VALUES(?, ?, ?, ?)', uid, bk.id, rating, body);
    }
  }
}

const up = multer({
  storage: multer.diskStorage({
    destination: UP,
    filename: (r, f, cb) => cb(null, Date.now() + '-' + Math.random().toString(36).slice(2) + '.pdf')
  }),
  limits: { fileSize: 20 * 1024 * 1024 },
  fileFilter: (r, f, cb) => {
    const ok = f.mimetype === 'application/pdf' && path.extname(f.originalname).toLowerCase() === '.pdf';
    if (!ok) return cb(new Error('Only valid PDF files are allowed'));
    cb(null, true);
  }
});

const auth = (r, s, n) => (r.session.user ? n() : s.status(401).json({ error: 'Login required' }));
const admin = (r, s, n) => (r.session.user?.role === 'admin' ? n() : s.status(403).json({ error: 'Admin only' }));
const note = (uid, title, message) => run('INSERT INTO notifications(user_id, title, message) VALUES(?, ?, ?)', uid, title, message);
const logActivity = (adminId, action, details) => run('INSERT INTO activity(admin_id, action, details) VALUES(?, ?, ?)', adminId, action, details);

const safeBook = (b, includePdfAllowed = false) => {
  const out = {
    ...b,
    pdf: undefined,
    pdf_available: !!b.pdf,
    pdf_authorized: !!b.pdf_allowed
  };
  if (!includePdfAllowed) delete out.pdf_allowed;
  return out;
};

// Public stats
app.get('/api/stats', (r, s) => {
  const totals = get('SELECT COUNT(*) AS titles, COALESCE(SUM(total),0) AS total_copies, COALESCE(SUM(available),0) AS available_copies FROM books');
  const categories = get('SELECT COUNT(DISTINCT category) AS count FROM books').count;
  const students = get("SELECT COUNT(*) AS count FROM users WHERE role = 'student'").count;
  const reviews = get('SELECT COUNT(*) AS count FROM reviews').count;
  s.json({ ...totals, categories, students, reviews });
});

// Auth
app.get('/api/me', (r, s) => {
  if (!r.session.user) return s.json({ user: null });
  const fresh = get('SELECT id, name, email, role, student_id, interests FROM users WHERE id = ?', r.session.user.id);
  if (!fresh) {
    r.session.destroy(() => {});
    return s.json({ user: null });
  }
  r.session.user = fresh;
  s.json({ user: fresh });
});

app.post('/api/register', (r, s) => {
  const { name, email, password, student_id, interests } = r.body;
  const cleanEmail = String(email || '').trim().toLowerCase();
  const cleanName = String(name || '').trim();
  if (!cleanName || !cleanEmail || !password || password.length < 8) {
    return s.status(400).json({ error: 'Enter name, valid email, and a password of at least 8 characters' });
  }
  try {
    const x = run(
      'INSERT INTO users(name, email, password, student_id, interests) VALUES(?, ?, ?, ?, ?)',
      cleanName,
      cleanEmail,
      bcrypt.hashSync(password, 12),
      String(student_id || '').trim(),
      String(interests || '').trim()
    );
    const user = {
      id: x.lastInsertRowid,
      name: cleanName,
      email: cleanEmail,
      role: 'student',
      student_id: String(student_id || '').trim(),
      interests: String(interests || '').trim()
    };
    r.session.user = user;
    note(user.id, 'Welcome to Knowledge Hub Library', 'Your student account is ready. Explore the catalog and set study reminders anytime.');
    s.json({ user });
  } catch (e) {
    s.status(409).json({ error: 'Email already registered' });
  }
});

app.post('/api/login', (r, s) => {
  const cleanEmail = String(r.body.email || '').trim().toLowerCase();
  const u = get('SELECT * FROM users WHERE email = ?', cleanEmail);
  if (!u || !bcrypt.compareSync(r.body.password || '', u.password)) {
    return s.status(401).json({ error: 'Invalid email or password' });
  }
  const user = {
    id: u.id,
    name: u.name,
    email: u.email,
    role: u.role,
    student_id: u.student_id || '',
    interests: u.interests || ''
  };
  r.session.user = user;
  s.json({ user });
});

app.post('/api/logout', (r, s) => r.session.destroy(() => s.json({ ok: true })));

// AI Library Assistant
const AI_STOPWORDS = new Set([
  'the','is','are','a','an','in','on','at','to','for','of','with','and','or',
  'me','my','i','we','you','can','could','would','find','show','give','tell',
  'what','where','which','who','how','any','book','books','please','about',
  'want','need','get','list','some','do','have','has','there','this','that',
  'locate','location','shelf','rack','floor','room','block','position',
  'pdf','download','ebook','digital','online','read','recommend','suggest',
  'best','good','similar','should','like','library','stats','count','many'
]);

app.post('/api/assistant', (r, s) => {
  const rawMsg = String(r.body.message || '').trim();
  const lower = rawMsg.toLowerCase();
  const me = r.session.user || null;

  const intentLoc = /where|locate|location|shelf|rack|floor|room|position/.test(lower);
  const intentPdf = /pdf|download|ebook|digital|read online/.test(lower);
  const intentRec = /recommend|suggest|what should|similar/.test(lower);
  const intentStats = /my loan|borrowed|due|reminder|how many|stats/.test(lower);
  const intentGreet = lower === 'hi' || lower === 'hello' || lower === 'hey' || lower.includes('help');

  const tokens = lower
    .replace(/[^a-z0-9]+/g, ' ')
    .split(/\s+/)
    .filter((w) => w.length >= 2 && !AI_STOPWORDS.has(w))
    .slice(0, 16);

  const books = all('SELECT * FROM books ORDER BY id ASC');
  const scored = books.map((b, idx) => {
    let sc = 0;
    const t = b.title.toLowerCase();
    const c = b.category.toLowerCase();
    const a = b.author.toLowerCase();
    const d = (b.description || '').toLowerCase();
    const loc = `${b.building || ''} ${b.room || ''}`.toLowerCase();
    for (const tok of tokens) {
      if (t.includes(tok)) sc += 6;
      if (c.includes(tok)) sc += 5;
      if (a.includes(tok)) sc += 4;
      if (d.includes(tok)) sc += 2;
      if (loc.includes(tok)) sc += 2;
    }
    if (intentPdf && b.pdf && b.pdf_allowed) sc += tokens.length === 0 ? 10 : 5;
    if (intentRec && me?.interests && me.interests.toLowerCase().includes(c)) sc += 4;
    if (sc > 0 && b.available > 0) sc += 1;
    return { b, idx, sc };
  });

  scored.sort((x, y) => y.sc - x.sc || y.b.available - x.b.available);
  let matches = scored.filter((x) => x.sc > 0).slice(0, 4);
  if (matches.length === 0 && (intentRec || intentPdf)) {
    matches = scored.filter((x) => !intentPdf || (x.b.pdf && x.b.pdf_allowed)).slice(0, 4);
  }

  const availCopies = books.reduce((n, b) => n + b.available, 0);
  const pdfCount = books.filter((b) => b.pdf && b.pdf_allowed).length;

  let reply = '';
  let intent = 'search';
  if (!lower || (intentGreet && tokens.length === 0 && !intentPdf && !intentRec && !intentStats)) {
    intent = 'greeting';
    reply = `Hello${me ? ' ' + me.name : ''}! I am Knowledge Hub AI, your library assistant. We currently have ${books.length} books (${availCopies} copies available) and ${pdfCount} readable & downloadable PDFs. Ask me to locate a shelf, find PDFs, recommend topics, or check your loans!`;
  } else if (intentStats && tokens.length === 0) {
    intent = 'stats';
    if (me) {
      const myLoans = get("SELECT COUNT(*) c FROM loans WHERE user_id=? AND status='borrowed'", me.id).c;
      const myRems = get('SELECT COUNT(*) c FROM reminders WHERE user_id=? AND active=1', me.id).c;
      reply = `Hi ${me.name}: you have ${myLoans} active loan(s) and ${myRems} active study reminder(s). Library-wide: ${books.length} titles, ${availCopies} available copies, and ${pdfCount} downloadable PDFs.`;
    } else {
      reply = `Library overview: ${books.length} titles, ${availCopies} available copies, and ${pdfCount} downloadable PDFs.`;
    }
  } else if (matches.length > 0 && intentLoc) {
    intent = 'location';
    const { b, idx } = matches[0];
    reply = `"${b.title}" is at list position #${idx + 1} in ${b.building || 'Main Library'}, Floor ${b.floor || '1'}, ${b.room || 'Reading Room'}, ${b.rack || 'Rack'}, ${b.shelf || 'Shelf'} (${b.available}/${b.total} copies available).`;
  } else if (matches.length > 0 && intentPdf) {
    intent = 'pdf';
    reply = `Here are ${matches.length} digital PDF book(s) ready to read online or download right now:`;
  } else if (matches.length > 0 && intentRec) {
    intent = 'recommend';
    reply = `Based on your query${me?.interests ? ` and your interests (${me.interests})` : ''}, I recommend these titles:`;
  } else if (matches.length > 0) {
    intent = 'search';
    reply = `I found ${matches.length} matching book(s) in the library catalog (with shelf locations and availability):`;
  } else {
    intent = 'not_found';
    reply = `I couldn't find a catalog match for "${rawMsg}". Try searching another keyword, or submit it in "Request a New Book" below so the librarian can add it!`;
  }

  s.json({
    reply,
    intent,
    books: matches.map((m) => safeBook(m.b)),
    positions: matches.map((m) => m.idx + 1)
  });
});

// Quick library list search (Problem #29: availability + 1-based position in list)
app.get('/api/list-search', (r, s) => {
  const titleQ = String(r.query.title || '').trim();
  if (!titleQ) return s.status(400).json({ error: 'Enter a book title to search' });
  const list = all(
    `SELECT b.*,
      COALESCE((SELECT ROUND(AVG(rating), 1) FROM reviews WHERE book_id = b.id), 0) AS avg_rating,
      (SELECT COUNT(*) FROM reviews WHERE book_id = b.id) AS review_count
     FROM books b ORDER BY b.id ASC`
  );
  const lowerQ = titleQ.toLowerCase();
  let idx = list.findIndex((b) => b.title.toLowerCase() === lowerQ);
  if (idx < 0) idx = list.findIndex((b) => b.title.toLowerCase().includes(lowerQ));
  if (idx >= 0) {
    const b = list[idx];
    return s.json({
      found: true,
      available: b.available > 0,
      position: idx + 1,
      total_in_list: list.length,
      book: safeBook(b)
    });
  }
  s.json({
    found: false,
    available: false,
    position: null,
    total_in_list: list.length,
    book: null
  });
});

// Catalog
app.get('/api/books', (r, s) => {
  const q = '%' + String(r.query.q || '').trim() + '%';
  const category = String(r.query.category || '').trim();
  const building = String(r.query.building || '').trim();
  const onlyAvail = r.query.available === '1' ? 1 : 0;
  const onlyPdf = r.query.pdf_only === '1' ? 1 : 0;
  const sortMap = {
    title: 'b.title ASC',
    author: 'b.author ASC',
    available: 'b.available DESC, b.title ASC',
    rating: 'avg_rating DESC, review_count DESC, b.title ASC',
    newest: 'b.id DESC'
  };
  const orderBy = sortMap[r.query.sort] || 'b.title ASC';

  const rows = all(
    `SELECT b.*,
      COALESCE((SELECT ROUND(AVG(rating), 1) FROM reviews WHERE book_id = b.id), 0) AS avg_rating,
      (SELECT COUNT(*) FROM reviews WHERE book_id = b.id) AS review_count
     FROM books b
     WHERE (b.title LIKE ? OR b.author LIKE ? OR b.isbn LIKE ? OR b.category LIKE ? OR b.building LIKE ? OR b.room LIKE ?)
       AND (? = '' OR b.category = ?)
       AND (? = '' OR b.building = ?)
       AND (? = 0 OR b.available > 0)
       AND (? = 0 OR (b.pdf != '' AND b.pdf_allowed = 1))
     ORDER BY ${orderBy}`,
    q, q, q, q, q, q,
    category, category,
    building, building,
    onlyAvail,
    onlyPdf
  );

  const categories = all("SELECT DISTINCT category FROM books WHERE category != '' ORDER BY category").map((x) => x.category);
  const buildings = all("SELECT DISTINCT building FROM books WHERE building != '' ORDER BY building").map((x) => x.building);
  s.json({ books: rows.map((b) => safeBook(b)), categories, buildings });
});

function insertBookRecord(d, file, actorId) {
  const total = Math.max(1, Number(d.total) || 1);
  const available = Math.min(total, Math.max(0, d.available === undefined || d.available === '' ? total : Number(d.available)));
  const x = run(
    `INSERT INTO books(title,author,isbn,category,publisher,year,language,pages,description,cover,total,available,building,floor,room,rack,shelf,pdf,pdf_allowed)
     VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)`,
    String(d.title).trim(),
    String(d.author).trim(),
    String(d.isbn || '').trim(),
    String(d.category || 'General').trim() || 'General',
    String(d.publisher || '').trim(),
    String(d.year || '').trim(),
    String(d.language || 'English').trim() || 'English',
    Number(d.pages) || 0,
    String(d.description || '').trim(),
    String(d.cover || '').trim(),
    total,
    available,
    String(d.building || '').trim(),
    String(d.floor || '').trim(),
    String(d.room || '').trim(),
    String(d.rack || '').trim(),
    String(d.shelf || '').trim(),
    file?.filename || '',
    d.pdf_allowed === '1' ? 1 : 0
  );
  logActivity(actorId || 0, 'ADD BOOK', `${String(d.title).trim()} (${d.building || ''} ${d.room || ''} ${d.shelf || ''})`.trim());
  return x.lastInsertRowid;
}

app.post('/api/books', up.single('pdf'), (r, s) => {
  const d = r.body;
  if (!d.title || !d.author) return s.status(400).json({ error: 'Title and author are required' });
  const id = insertBookRecord(d, r.file, r.session.user?.id || 0);
  s.json({ id });
});

function deleteBookRecord(id, actorId) {
  const b = get('SELECT * FROM books WHERE id = ?', id);
  if (!b) return false;
  if (b.pdf && !b.pdf.startsWith('open-')) fs.unlink(path.join(UP, path.basename(b.pdf)), () => {});
  db.transaction(() => {
    for (const t of ['favorites', 'reviews', 'loans', 'reservations', 'notes']) {
      run(`DELETE FROM ${t} WHERE book_id = ?`, b.id);
    }
    run('DELETE FROM books WHERE id = ?', b.id);
  })();
  logActivity(actorId || 0, 'DELETE BOOK', b.title);
  return true;
}

app.delete('/api/books/:id', (r, s) => {
  if (!deleteBookRecord(r.params.id, r.session.user?.id || 0)) {
    return s.status(404).json({ error: 'Book not found' });
  }
  s.json({ ok: true });
});

app.get('/api/requests', (r, s) => {
  s.json({ requests: all('SELECT * FROM book_requests ORDER BY id DESC') });
});

app.post('/api/requests', (r, s) => {
  const title = String(r.body.title || '').trim();
  if (!title) return s.status(400).json({ error: 'Book title is required' });
  const existing = get('SELECT * FROM book_requests WHERE LOWER(title) = LOWER(?)', title);
  if (existing) {
    run('UPDATE book_requests SET votes = votes + 1 WHERE id = ?', existing.id);
    return s.json({ id: existing.id, votes: existing.votes + 1 });
  }
  const x = run(
    'INSERT INTO book_requests(title, author, category, requested_by) VALUES(?, ?, ?, ?)',
    title,
    String(r.body.author || '').trim(),
    String(r.body.category || 'General').trim() || 'General',
    r.session.user?.name || String(r.body.requested_by || 'Student').trim()
  );
  s.json({ id: x.lastInsertRowid, votes: 1 });
});

app.post('/api/requests/:id/upvote', (r, s) => {
  const row = get('SELECT * FROM book_requests WHERE id = ?', r.params.id);
  if (!row) return s.status(404).json({ error: 'Request not found' });
  run('UPDATE book_requests SET votes = votes + 1 WHERE id = ?', row.id);
  s.json({ votes: row.votes + 1 });
});

app.get('/api/reviews/summary', (r, s) => {
  const allReviews = all('SELECT book_id, rating FROM reviews');
  const breakdown = { 5: 0, 4: 0, 3: 0, 2: 0, 1: 0 };
  let sum = 0;
  for (const rv of allReviews) {
    if (rv.rating >= 1 && rv.rating <= 5) {
      breakdown[rv.rating]++;
      sum += rv.rating;
    }
  }
  const overallAvg = allReviews.length ? Number((sum / allReviews.length).toFixed(1)) : 0;

  const reviewedBooks = all(
    `SELECT b.id, b.title, b.author,
      ROUND(AVG(r.rating), 1) AS avg_rating,
      COUNT(r.id) AS review_count
     FROM books b
     JOIN reviews r ON r.book_id = b.id
     GROUP BY b.id
     ORDER BY avg_rating DESC, review_count DESC, b.title ASC
     LIMIT 8`
  ).map((b) => {
    const bd = { 5: 0, 4: 0, 3: 0, 2: 0, 1: 0 };
    for (const rv of allReviews) {
      if (rv.book_id === b.id && rv.rating >= 1 && rv.rating <= 5) bd[rv.rating]++;
    }
    return { ...b, breakdown: bd };
  });

  s.json({
    total_reviews: allReviews.length,
    overall_avg: overallAvg,
    breakdown,
    top_books: reviewedBooks
  });
});

app.get('/api/books/:id', (r, s) => {
  const b = get(
    `SELECT b.*,
      COALESCE((SELECT ROUND(AVG(rating), 1) FROM reviews WHERE book_id = b.id), 0) AS avg_rating,
      (SELECT COUNT(*) FROM reviews WHERE book_id = b.id) AS review_count
     FROM books b WHERE b.id = ?`,
    r.params.id
  );
  if (!b) return s.status(404).json({ error: 'Book not found' });

  const reviews = all(
    'SELECT reviews.*, users.name FROM reviews JOIN users ON users.id = reviews.user_id WHERE book_id = ? ORDER BY reviews.id DESC',
    b.id
  );
  const ratingBreakdown = { 5: 0, 4: 0, 3: 0, 2: 0, 1: 0 };
  for (const rv of reviews) {
    if (rv.rating >= 1 && rv.rating <= 5) ratingBreakdown[rv.rating]++;
  }
  const waitlistCount = get('SELECT COUNT(*) AS count FROM reservations WHERE book_id = ?', b.id).count;

  let userState = null;
  if (r.session.user) {
    const uid = r.session.user.id;
    const isFav = !!get('SELECT 1 FROM favorites WHERE user_id = ? AND book_id = ?', uid, b.id);
    const activeLoan = get("SELECT id, due, renewed FROM loans WHERE user_id = ? AND book_id = ? AND status = 'borrowed'", uid, b.id);
    const reservation = get('SELECT id, created FROM reservations WHERE user_id = ? AND book_id = ?', uid, b.id);
    const myReview = get('SELECT rating, body FROM reviews WHERE user_id = ? AND book_id = ?', uid, b.id);
    let waitlistPos = null;
    if (reservation) {
      waitlistPos = get('SELECT COUNT(*) AS pos FROM reservations WHERE book_id = ? AND id <= ?', b.id, reservation.id).pos;
    }
    userState = {
      favorite: isFav,
      active_loan: activeLoan || null,
      reserved: !!reservation,
      waitlist_position: waitlistPos,
      my_review: myReview || null
    };
  }

  s.json({
    book: safeBook(b, r.session.user?.role === 'admin'),
    rating_breakdown: ratingBreakdown,
    reviews,
    waitlist_count: waitlistCount,
    user_state: userState
  });
});

// Student actions
app.post('/api/books/:id/favorite', auth, (r, s) => {
  const id = r.session.user.id;
  const b = r.params.id;
  const exists = get('SELECT 1 FROM favorites WHERE user_id = ? AND book_id = ?', id, b);
  if (exists) {
    run('DELETE FROM favorites WHERE user_id = ? AND book_id = ?', id, b);
  } else {
    run('INSERT OR IGNORE INTO favorites(user_id, book_id) VALUES(?, ?)', id, b);
  }
  s.json({ favorite: !exists });
});

app.get('/api/favorites', auth, (r, s) => {
  const rows = all(
    `SELECT b.*,
      COALESCE((SELECT ROUND(AVG(rating), 1) FROM reviews WHERE book_id = b.id), 0) AS avg_rating
     FROM favorites f JOIN books b ON b.id = f.book_id
     WHERE f.user_id = ? ORDER BY b.title`,
    r.session.user.id
  );
  s.json({ books: rows.map((b) => safeBook(b)) });
});

app.post('/api/books/:id/review', auth, (r, s) => {
  const rating = Number(r.body.rating);
  if (!Number.isInteger(rating) || rating < 1 || rating > 5) {
    return s.status(400).json({ error: 'Rating must be between 1 and 5' });
  }
  const book = get('SELECT id FROM books WHERE id = ?', r.params.id);
  if (!book) return s.status(404).json({ error: 'Book not found' });
  run(
    'INSERT INTO reviews(user_id, book_id, rating, body) VALUES(?, ?, ?, ?) ON CONFLICT(user_id, book_id) DO UPDATE SET rating = excluded.rating, body = excluded.body, created = CURRENT_TIMESTAMP',
    r.session.user.id,
    book.id,
    rating,
    String(r.body.body || '').trim()
  );
  s.json({ ok: true });
});

app.post('/api/books/:id/borrow', auth, (r, s) => {
  const uid = r.session.user.id;
  const b = get('SELECT * FROM books WHERE id = ?', r.params.id);
  if (!b) return s.status(404).json({ error: 'Book not found' });
  if (b.available < 1) return s.status(409).json({ error: 'No copies available — join the waitlist instead' });

  const existingLoan = get("SELECT id FROM loans WHERE user_id = ? AND book_id = ? AND status = 'borrowed'", uid, b.id);
  if (existingLoan) return s.status(409).json({ error: 'You already have an active loan for this book' });

  const due = new Date(Date.now() + 14 * 864e5).toISOString();
  db.transaction(() => {
    run('UPDATE books SET available = available - 1 WHERE id = ?', b.id);
    run('INSERT INTO loans(user_id, book_id, due) VALUES(?, ?, ?)', uid, b.id, due);
    run('DELETE FROM reservations WHERE user_id = ? AND book_id = ?', uid, b.id);
  })();
  note(uid, 'Book borrowed', `"${b.title}" issued. Return due by ${due.slice(0, 10)}.`);
  s.json({ ok: true, due });
});

app.post('/api/books/:id/reserve', auth, (r, s) => {
  const b = get('SELECT * FROM books WHERE id = ?', r.params.id);
  if (!b) return s.status(404).json({ error: 'Book not found' });
  if (b.available > 0) return s.status(400).json({ error: 'Copies are currently available to borrow directly' });
  try {
    run('INSERT INTO reservations(user_id, book_id) VALUES(?, ?)', r.session.user.id, b.id);
    const pos = get('SELECT COUNT(*) AS count FROM reservations WHERE book_id = ?', b.id).count;
    note(r.session.user.id, 'Joined waitlist', `You are #${pos} on the waiting list for "${b.title}".`);
    s.json({ ok: true, position: pos });
  } catch (e) {
    s.status(409).json({ error: 'Already on waiting list' });
  }
});

app.delete('/api/books/:id/reserve', auth, (r, s) => {
  run('DELETE FROM reservations WHERE user_id = ? AND book_id = ?', r.session.user.id, r.params.id);
  s.json({ ok: true });
});

app.get('/api/my/reservations', auth, (r, s) => {
  const rows = all(
    `SELECT r.id, r.book_id, r.created, b.title, b.author, b.available,
      (SELECT COUNT(*) FROM reservations r2 WHERE r2.book_id = r.book_id AND r2.id <= r.id) AS position
     FROM reservations r
     JOIN books b ON b.id = r.book_id
     WHERE r.user_id = ?
     ORDER BY r.id DESC`,
    r.session.user.id
  );
  s.json({ reservations: rows });
});

app.get('/api/my/loans', auth, (r, s) => {
  s.json({
    loans: all(
      `SELECT loans.*, books.title, books.author, books.building, books.floor, books.room, books.rack, books.shelf
       FROM loans JOIN books ON books.id = loans.book_id
       WHERE user_id = ? ORDER BY loans.id DESC`,
      r.session.user.id
    )
  });
});

function returnLoanAndNotify(loan) {
  const book = get('SELECT title FROM books WHERE id = ?', loan.book_id);
  db.transaction(() => {
    run("UPDATE loans SET status = 'returned', returned_at = CURRENT_TIMESTAMP WHERE id = ?", loan.id);
    run('UPDATE books SET available = MIN(total, available + 1) WHERE id = ?', loan.book_id);
  })();
  note(loan.user_id, 'Book returned', `"${book?.title || 'Book'}" has been checked back in.`);
  const nextInQueue = get('SELECT user_id FROM reservations WHERE book_id = ? ORDER BY id ASC LIMIT 1', loan.book_id);
  if (nextInQueue) {
    note(
      nextInQueue.user_id,
      'Waitlist copy available',
      `A copy of "${book?.title || 'your reserved book'}" is now available to borrow!`
    );
  }
}

app.post('/api/my/loans/:id/return', auth, (r, s) => {
  const loan = get("SELECT * FROM loans WHERE id = ? AND user_id = ? AND status = 'borrowed'", r.params.id, r.session.user.id);
  if (!loan) return s.status(404).json({ error: 'Active loan not found' });
  returnLoanAndNotify(loan);
  s.json({ ok: true });
});

app.post('/api/my/loans/:id/renew', auth, (r, s) => {
  const loan = get("SELECT * FROM loans WHERE id = ? AND user_id = ? AND status = 'borrowed'", r.params.id, r.session.user.id);
  if (!loan) return s.status(404).json({ error: 'Active loan not found' });
  if (loan.renewed) return s.status(409).json({ error: 'This loan has already been renewed once' });
  const waiting = get('SELECT COUNT(*) AS count FROM reservations WHERE book_id = ?', loan.book_id).count;
  if (waiting > 0) return s.status(409).json({ error: 'Cannot renew because another reader is on the waitlist' });
  const baseMs = Math.max(Date.now(), Date.parse(loan.due) || Date.now());
  const nextDue = new Date(baseMs + 7 * 864e5).toISOString();
  run('UPDATE loans SET due = ?, renewed = 1 WHERE id = ?', nextDue, loan.id);
  const b = get('SELECT title FROM books WHERE id = ?', loan.book_id);
  note(r.session.user.id, 'Loan renewed', `Renewed "${b?.title || 'Book'}" for 7 more days. New due date: ${nextDue.slice(0, 10)}.`);
  s.json({ ok: true, due: nextDue });
});

app.get('/api/books/:id/note', auth, (r, s) => {
  const row = get('SELECT page_num, note_text, updated FROM notes WHERE user_id = ? AND book_id = ?', r.session.user.id, r.params.id);
  s.json({ note: row || null });
});

app.put('/api/books/:id/note', auth, (r, s) => {
  const book = get('SELECT id FROM books WHERE id = ?', r.params.id);
  if (!book) return s.status(404).json({ error: 'Book not found' });
  const pageNum = Math.max(0, Number(r.body.page_num) || 0);
  const noteText = String(r.body.note_text || '');
  run(
    'INSERT INTO notes(user_id, book_id, page_num, note_text) VALUES(?, ?, ?, ?) ON CONFLICT(user_id, book_id) DO UPDATE SET page_num = excluded.page_num, note_text = excluded.note_text, updated = CURRENT_TIMESTAMP',
    r.session.user.id,
    book.id,
    pageNum,
    noteText
  );
  s.json({ ok: true });
});

app.get('/api/my/notes', auth, (r, s) => {
  s.json({
    notes: all(
      `SELECT n.id, n.book_id, n.page_num, n.note_text, n.updated, b.title, b.author, b.pages AS total_pages
       FROM notes n JOIN books b ON b.id = n.book_id
       WHERE n.user_id = ? ORDER BY n.updated DESC`,
      r.session.user.id
    )
  });
});

app.get('/api/my/study-stats', auth, (r, s) => {
  const agg = get('SELECT COALESCE(SUM(minutes), 0) AS total_minutes, COUNT(*) AS total_sessions FROM study_sessions WHERE user_id = ?', r.session.user.id);
  const ret = get("SELECT COUNT(*) AS count FROM loans WHERE user_id = ? AND status = 'returned'", r.session.user.id).count;
  const sessions = all('SELECT * FROM study_sessions WHERE user_id = ? ORDER BY id DESC LIMIT 20', r.session.user.id);
  s.json({ total_minutes: agg.total_minutes, total_sessions: agg.total_sessions, books_returned: ret, sessions });
});

app.post('/api/my/study-sessions', auth, (r, s) => {
  const minutes = Math.min(480, Math.max(1, Number(r.body.minutes) || 25));
  const bookId = Number(r.body.book_id) || 0;
  const b = bookId > 0 ? get('SELECT id, title FROM books WHERE id = ?', bookId) : null;
  const bookTitle = b ? b.title : String(r.body.book_title || 'General Study').trim();
  const mode = String(r.body.mode || 'focus').trim();
  const x = run(
    'INSERT INTO study_sessions(user_id, book_id, book_title, minutes, mode) VALUES(?, ?, ?, ?, ?)',
    r.session.user.id,
    b ? b.id : 0,
    bookTitle,
    minutes,
    mode
  );
  s.json({ ok: true, id: x.lastInsertRowid });
});

app.get('/api/my/profile', auth, (r, s) => {
  s.json({ profile: get('SELECT id, name, email, role, student_id, interests, created FROM users WHERE id = ?', r.session.user.id) });
});

app.put('/api/my/profile', auth, (r, s) => {
  const name = String(r.body.name || '').trim();
  if (!name) return s.status(400).json({ error: 'Name is required' });
  const studentId = String(r.body.student_id || '').trim();
  const interests = String(r.body.interests || '').trim();
  run('UPDATE users SET name = ?, student_id = ?, interests = ? WHERE id = ?', name, studentId, interests, r.session.user.id);
  r.session.user = { ...r.session.user, name, student_id: studentId, interests };
  s.json({ ok: true, user: r.session.user });
});

app.get('/api/my/reminders', auth, (r, s) => {
  s.json({ reminders: all('SELECT * FROM reminders WHERE user_id = ? ORDER BY at ASC', r.session.user.id) });
});

app.post('/api/my/reminders', auth, (r, s) => {
  const title = String(r.body.title || '').trim();
  if (!title || !Date.parse(r.body.at)) {
    return s.status(400).json({ error: 'Valid reminder title and date/time required' });
  }
  const x = run('INSERT INTO reminders(user_id, title, at, active) VALUES(?, ?, ?, 1)', r.session.user.id, title, r.body.at);
  s.json({ ok: true, id: x.lastInsertRowid });
});

app.post('/api/my/reminders/:id/toggle', auth, (r, s) => {
  const row = get('SELECT id, active FROM reminders WHERE id = ? AND user_id = ?', r.params.id, r.session.user.id);
  if (!row) return s.status(404).json({ error: 'Reminder not found' });
  const next = row.active === 0 ? 1 : 0;
  run('UPDATE reminders SET active = ? WHERE id = ? AND user_id = ?', next, row.id, r.session.user.id);
  s.json({ ok: true, active: next });
});

app.delete('/api/my/reminders/:id', auth, (r, s) => {
  run('DELETE FROM reminders WHERE id = ? AND user_id = ?', r.params.id, r.session.user.id);
  s.json({ ok: true });
});

app.get('/api/my/notifications', auth, (r, s) => {
  s.json({ notifications: all('SELECT * FROM notifications WHERE user_id = ? ORDER BY id DESC LIMIT 100', r.session.user.id) });
});

app.post('/api/my/notifications/:id/read', auth, (r, s) => {
  run('UPDATE notifications SET read = 1 WHERE id = ? AND user_id = ?', r.params.id, r.session.user.id);
  s.json({ ok: true });
});

app.post('/api/my/notifications/read-all', auth, (r, s) => {
  run('UPDATE notifications SET read = 1 WHERE user_id = ?', r.session.user.id);
  s.json({ ok: true });
});

app.get('/api/my/recommendations', auth, (r, s) => {
  const u = get('SELECT interests FROM users WHERE id = ?', r.session.user.id);
  const cats = (u?.interests || '')
    .split(',')
    .map((x) => x.trim().toLowerCase())
    .filter(Boolean);

  let rows = [];
  if (cats.length) {
    const allBooks = all(
      `SELECT b.*, COALESCE((SELECT ROUND(AVG(rating), 1) FROM reviews WHERE book_id = b.id), 0) AS avg_rating
       FROM books b ORDER BY b.available DESC, b.title ASC`
    );
    rows = allBooks.filter((b) => cats.some((c) => b.category.toLowerCase().includes(c) || c.includes(b.category.toLowerCase()))).slice(0, 8);
  }
  if (!rows.length) {
    rows = all(
      `SELECT b.*, COALESCE((SELECT ROUND(AVG(rating), 1) FROM reviews WHERE book_id = b.id), 0) AS avg_rating
       FROM books b ORDER BY b.available DESC, avg_rating DESC LIMIT 8`
    );
  }
  s.json({ books: rows.map((b) => safeBook(b)), basis: cats.length ? 'interest match' : 'popular & available' });
});

// PDF delivery (open-authorized PDFs downloadable directly; unconfirmed PDFs restricted to admin)
app.get('/api/books/:id/pdf', (r, s) => {
  const b = get('SELECT * FROM books WHERE id = ?', r.params.id);
  if (!b?.pdf) return s.status(404).json({ error: 'No PDF uploaded for this book' });
  if (!b.pdf_allowed && r.session.user?.role !== 'admin') {
    return s.status(403).json({ error: 'PDF distribution permission not confirmed by admin' });
  }
  const filePath = path.join(UP, path.basename(b.pdf));
  if (!fs.existsSync(filePath)) return s.status(404).json({ error: 'PDF file missing from storage' });

  const safeFilename = (b.title || 'book').replace(/[^a-z0-9._-]+/gi, '_') + '.pdf';
  if (r.query.inline === '1') {
    resHeadersInline(s, safeFilename, filePath);
  } else {
    s.download(filePath, safeFilename);
  }
});

function resHeadersInline(s, filename, filePath) {
  s.setHeader('Content-Type', 'application/pdf');
  s.setHeader('Content-Disposition', `inline; filename="${filename}"`);
  fs.createReadStream(filePath).pipe(s);
}

// Admin APIs
app.get('/api/admin/stats', admin, (r, s) => {
  s.json({
    books: get('SELECT COUNT(*) n FROM books').n,
    copies: get('SELECT COALESCE(SUM(total), 0) n FROM books').n,
    available: get('SELECT COALESCE(SUM(available), 0) n FROM books').n,
    users: get("SELECT COUNT(*) n FROM users WHERE role = 'student'").n,
    loans: get("SELECT COUNT(*) n FROM loans WHERE status = 'borrowed'").n,
    reservations: get('SELECT COUNT(*) n FROM reservations').n
  });
});

app.get('/api/admin/books', admin, (r, s) => {
  const rows = all(
    `SELECT b.*,
      (SELECT COUNT(*) FROM reservations WHERE book_id = b.id) AS waitlist_count
     FROM books b ORDER BY b.id DESC`
  );
  s.json({ books: rows.map((b) => safeBook(b, true)) });
});

app.get('/api/admin/users', admin, (r, s) => {
  s.json({
    users: all(
      `SELECT u.id, u.name, u.email, u.role, u.student_id, u.interests, u.created,
        (SELECT COUNT(*) FROM loans l WHERE l.user_id = u.id AND l.status = 'borrowed') AS active_loans
       FROM users u ORDER BY u.id DESC`
    )
  });
});

app.get('/api/admin/loans', admin, (r, s) => {
  s.json({
    loans: all(
      `SELECT loans.*, users.name AS user_name, users.email AS user_email, books.title
       FROM loans
       JOIN users ON users.id = loans.user_id
       JOIN books ON books.id = loans.book_id
       ORDER BY loans.id DESC`
    )
  });
});

app.get('/api/admin/reservations', admin, (r, s) => {
  s.json({
    reservations: all(
      `SELECT r.*, users.name AS user_name, users.email AS user_email, books.title, books.available
       FROM reservations r
       JOIN users ON users.id = r.user_id
       JOIN books ON books.id = r.book_id
       ORDER BY r.id ASC`
    )
  });
});

app.post('/api/admin/books', admin, up.single('pdf'), (r, s) => {
  const d = r.body;
  if (!d.title || !d.author) return s.status(400).json({ error: 'Title and author are required' });
  const id = insertBookRecord(d, r.file, r.session.user.id);
  s.json({ id });
});

app.put('/api/admin/books/:id', admin, up.single('pdf'), (r, s) => {
  const existing = get('SELECT * FROM books WHERE id = ?', r.params.id);
  if (!existing) return s.status(404).json({ error: 'Book not found' });

  const d = r.body;
  if (!d.title || !d.author) return s.status(400).json({ error: 'Title and author are required' });
  const total = Math.max(1, Number(d.total) || existing.total);
  const available = Math.min(total, Math.max(0, d.available === undefined || d.available === '' ? existing.available : Number(d.available)));

  let pdfFile = existing.pdf;
  if (r.file?.filename) {
    if (existing.pdf) fs.unlink(path.join(UP, path.basename(existing.pdf)), () => {});
    pdfFile = r.file.filename;
  }

  run(
    `UPDATE books SET title=?, author=?, isbn=?, category=?, publisher=?, year=?, language=?, pages=?, description=?, cover=?, total=?, available=?, building=?, floor=?, room=?, rack=?, shelf=?, pdf=?, pdf_allowed=? WHERE id=?`,
    d.title.trim(),
    d.author.trim(),
    (d.isbn || '').trim(),
    (d.category || 'General').trim(),
    (d.publisher || '').trim(),
    (d.year || '').trim(),
    (d.language || 'English').trim(),
    Number(d.pages) || 0,
    (d.description || '').trim(),
    (d.cover || '').trim(),
    total,
    available,
    (d.building || '').trim(),
    (d.floor || '').trim(),
    (d.room || '').trim(),
    (d.rack || '').trim(),
    (d.shelf || '').trim(),
    pdfFile,
    d.pdf_allowed === '1' ? 1 : 0,
    existing.id
  );
  logActivity(r.session.user.id, 'EDIT BOOK', `${d.title.trim()} (#${existing.id})`);
  s.json({ ok: true });
});

app.delete('/api/admin/books/:id', admin, (r, s) => {
  if (!deleteBookRecord(r.params.id, r.session.user.id)) {
    return s.status(404).json({ error: 'Book not found' });
  }
  s.json({ ok: true });
});

app.post('/api/admin/announce', admin, (r, s) => {
  const title = String(r.body.title || '').trim();
  const message = String(r.body.message || '').trim();
  if (!title || !message) return s.status(400).json({ error: 'Title and message are required' });
  const us = all("SELECT id FROM users WHERE role = 'student'");
  db.transaction(() => us.forEach((u) => note(u.id, title, message)))();
  logActivity(r.session.user.id, 'ANNOUNCEMENT', `${title} (${us.length} students)`);
  s.json({ sent: us.length });
});

app.post('/api/admin/loans/:id/return', admin, (r, s) => {
  const l = get("SELECT * FROM loans WHERE id = ? AND status = 'borrowed'", r.params.id);
  if (!l) return s.status(404).json({ error: 'Active loan not found' });
  returnLoanAndNotify(l);
  const b = get('SELECT title FROM books WHERE id = ?', l.book_id);
  logActivity(r.session.user.id, 'RETURN LOAN', `Loan #${l.id} (${b?.title || 'Book'})`);
  s.json({ ok: true });
});

app.get('/api/admin/activity', admin, (r, s) => {
  s.json({
    activity: all(
      `SELECT activity.*, users.name AS admin_name
       FROM activity LEFT JOIN users ON users.id = activity.admin_id
       ORDER BY activity.id DESC LIMIT 100`
    )
  });
});

function csvCell(v) {
  return '"' + String(v ?? '').replace(/\r?\n/g, ' ').replace(/"/g, '""') + '"';
}

app.get('/api/admin/export', admin, (r, s) => {
  const tp = String(r.query.type || 'books');
  if (tp === 'loans') {
    const rows = all('SELECT loans.*, users.name AS user_name, users.email AS user_email, books.title FROM loans JOIN users ON users.id = loans.user_id JOIN books ON books.id = loans.book_id ORDER BY loans.id ASC');
    const lines = ['id,book_title,user_name,user_email,status,due,renewed,created'];
    for (const l of rows) lines.push([l.id, csvCell(l.title), csvCell(l.user_name), csvCell(l.user_email), csvCell(l.status), csvCell(l.due), l.renewed || 0, csvCell(l.created)].join(','));
    s.setHeader('Content-Type', 'text/csv; charset=utf-8');
    s.setHeader('Content-Disposition', 'attachment; filename="bg09-loans.csv"');
    return s.send(lines.join('\n'));
  }
  if (tp === 'activity') {
    const rows = all('SELECT activity.*, users.name AS admin_name FROM activity LEFT JOIN users ON users.id = activity.admin_id ORDER BY activity.id ASC');
    const lines = ['id,action,details,admin_name,created'];
    for (const a of rows) lines.push([a.id, csvCell(a.action), csvCell(a.details), csvCell(a.admin_name || 'Admin'), csvCell(a.created)].join(','));
    s.setHeader('Content-Type', 'text/csv; charset=utf-8');
    s.setHeader('Content-Disposition', 'attachment; filename="bg09-activity.csv"');
    return s.send(lines.join('\n'));
  }
  const rows = all('SELECT * FROM books ORDER BY id ASC');
  const lines = ['id,title,author,isbn,category,publisher,year,language,pages,total,available,building,floor,room,rack,shelf,description'];
  for (const b of rows) {
    lines.push([b.id, csvCell(b.title), csvCell(b.author), csvCell(b.isbn), csvCell(b.category), csvCell(b.publisher), csvCell(b.year), csvCell(b.language), b.pages || 0, b.total, b.available, csvCell(b.building), csvCell(b.floor), csvCell(b.room), csvCell(b.rack), csvCell(b.shelf), csvCell(b.description)].join(','));
  }
  s.setHeader('Content-Type', 'text/csv; charset=utf-8');
  s.setHeader('Content-Disposition', 'attachment; filename="bg09-catalog.csv"');
  s.send(lines.join('\n'));
});

function parseCsvRow(line) {
  const cols = [];
  let cur = '', inQ = false;
  for (let i = 0; i < line.length; i++) {
    const ch = line[i];
    if (inQ) {
      if (ch === '"' && line[i + 1] === '"') { cur += '"'; i++; }
      else if (ch === '"') inQ = false;
      else cur += ch;
    } else if (ch === '"') inQ = true;
    else if (ch === ',') { cols.push(cur.trim()); cur = ''; }
    else cur += ch;
  }
  cols.push(cur.trim());
  return cols;
}

app.post('/api/admin/books/import', admin, (r, s) => {
  const csv = String(r.body.csv || '');
  if (!csv.trim()) return s.status(400).json({ error: 'CSV text is required' });
  const lines = csv.split(/\r?\n/).filter((l) => l.trim().length > 0);
  let imported = 0, skipped = 0;
  const ins = S('INSERT INTO books(title,author,isbn,category,publisher,year,language,pages,total,available,building,floor,room,rack,shelf,description) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)');
  db.transaction(() => {
    lines.forEach((line, idx) => {
      const c = parseCsvRow(line);
      if (idx === 0 && (c[0] || '').toLowerCase() === 'title') return;
      if (!c[0] || !c[1]) { skipped++; return; }
      const total = Math.max(1, Number(c[8]) || 1);
      const avail = c[9] !== undefined && c[9] !== '' ? Math.min(total, Math.max(0, Number(c[9]) || 0)) : total;
      ins.run(c[0], c[1], c[2] || '', c[3] || 'General', c[4] || '', c[5] || '', c[6] || 'English', Number(c[7]) || 0, total, avail, c[10] || '', c[11] || '', c[12] || '', c[13] || '', c[14] || '', c[15] || '');
      imported++;
    });
  })();
  if (imported > 0) logActivity(r.session.user.id, 'IMPORT BOOKS', `Imported ${imported} books via CSV`);
  s.json({ imported, skipped });
});

app.get('/api/health', (r, s) => s.json({ ok: true }));
app.use('/api', (r, s) => s.status(404).json({ error: 'API route not found' }));

app.use((e, r, s, n) => {
  console.error(e);
  s.status(400).json({ error: e.message || 'Request error' });
});

app.listen(PORT, () => console.log(`BG09 running: http://localhost:${PORT}`));
