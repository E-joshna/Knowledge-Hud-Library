const $ = (id) => document.getElementById(id);

let me = null;
let toastTimer = null;
let searchTimer = null;
let allBooksCache = [];
let activeShelfBuilding = '';
let currentWorkspaceTab = 'overview';

async function api(url, opts = {}) {
  const headers = opts.body instanceof FormData ? {} : { 'Content-Type': 'application/json' };
  const res = await fetch('/api' + url, {
    ...opts,
    headers: { ...headers, ...(opts.headers || {}) }
  });
  const data = await res.json().catch(() => ({}));
  if (!res.ok) throw new Error(data.error || 'Request failed');
  return data;
}

function toast(msg) {
  const el = $('toast');
  el.textContent = msg;
  el.style.display = 'block';
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => {
    el.style.display = 'none';
  }, 3000);
}

function openModal(html, { wide = false } = {}) {
  $('dialogBox').classList.toggle('wide', wide);
  $('content').innerHTML = html;
  $('modal').classList.remove('hide');
}

function closeModal() {
  $('modal').classList.add('hide');
  $('dialogBox').classList.remove('wide');
  $('content').innerHTML = '';
}

$('close').onclick = closeModal;
$('modal').onclick = (e) => {
  if (e.target === $('modal')) closeModal();
};
document.addEventListener('keydown', (e) => {
  if (e.key === 'Escape' && !$('modal').classList.contains('hide')) closeModal();
});

const esc = (s) =>
  String(s ?? '').replace(/[&<>"']/g, (c) => ({
    '&': '&amp;',
    '<': '&lt;',
    '>': '&gt;',
    '"': '&quot;',
    "'": '&#39;'
  }[c]));

const initials = (title) =>
  String(title || 'BK')
    .trim()
    .split(/\s+/)
    .slice(0, 2)
    .map((w) => w[0] || '')
    .join('')
    .toUpperCase() || 'BK';

const safeUrl = (u) => {
  const s = String(u || '').trim();
  return /^https?:\/\//i.test(s) ? s : '';
};

function renderCover(book, className = 'cover') {
  const tone = `cover-tone-${Math.abs(Number(book.id) || 0) % 6}`;
  const imgUrl = safeUrl(book.cover);
  const fallback = esc(initials(book.title));
  if (imgUrl) {
    return `<div class="${className} ${tone}"><img src="${esc(imgUrl)}" alt="${esc(book.title)} cover" onerror="this.remove()"><span>${fallback}</span></div>`;
  }
  return `<div class="${className} ${tone}">${fallback}</div>`;
}

function availabilityBadge(book) {
  if (book.available <= 0) return '<span class="status-pill status-out">Waitlist only (0/' + book.total + ')</span>';
  if (book.available === 1) return '<span class="status-pill status-low">1 of ' + book.total + ' left</span>';
  return '<span class="status-pill status-ok">' + book.available + ' / ' + book.total + ' available</span>';
}

function formatDate(iso) {
  if (!iso) return '—';
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return String(iso).slice(0, 10);
  return d.toLocaleDateString(undefined, { year: 'numeric', month: 'short', day: 'numeric' });
}

function formatDateTime(iso) {
  if (!iso) return '—';
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return String(iso);
  return d.toLocaleString(undefined, { dateStyle: 'medium', timeStyle: 'short' });
}

// Navigation & Workspace switching
function showPublicLanding() {
  $('workspaceSection').classList.add('hide');
  $('publicLanding').classList.remove('hide');
}

async function openWorkspace(tab = 'overview') {
  if (!me) {
    authForm('login');
    return;
  }
  currentWorkspaceTab = tab;
  $('publicLanding').classList.add('hide');
  $('workspaceSection').classList.remove('hide');
  window.scrollTo({ top: 0, behavior: 'smooth' });

  const isAdmin = me.role === 'admin';
  $('workspaceEyebrow').textContent = isAdmin ? 'ADMIN CONTROL CENTRE' : 'PERSONAL STUDY HUB';
  $('workspaceTitle').textContent = `${me.name} · ${isAdmin ? 'Administrator' : 'Student'}`;

  const tabs = isAdmin
    ? [
        ['overview', 'Overview'],
        ['add-book', '+ Add Book'],
        ['books', 'Manage Catalog'],
        ['loans', 'Loans & Returns'],
        ['waitlists', 'Waitlists'],
        ['users', 'Users'],
        ['announcement', 'Announce'],
        ['activity', 'Activity Log']
      ]
    : [
        ['overview', 'Overview'],
        ['loans', 'My Loans'],
        ['waitlists', 'Waitlists'],
        ['favourites', 'Favourites'],
        ['notes', 'Study Notes'],
        ['reminders', 'Study Reminders'],
        ['notifications', 'Notifications'],
        ['recommendations', 'For You'],
        ['profile', 'Profile & Interests']
      ];

  $('workspaceTabs').innerHTML = tabs
    .map(
      ([key, label]) =>
        `<button type="button" data-tab="${key}" class="${key === tab ? 'active' : ''}">${label}</button>`
    )
    .join('');

  $('workspaceTabs').querySelectorAll('[data-tab]').forEach((btn) => {
    btn.onclick = () => openWorkspace(btn.dataset.tab);
  });

  await renderWorkspaceTab(tab);
}

$('closeWorkspace').onclick = showPublicLanding;
$('brandLink').onclick = () => showPublicLanding();
$('logoutBtn').onclick = async () => {
  await api('/logout', { method: 'POST' });
  me = null;
  showPublicLanding();
  updateNav();
  await Promise.all([loadReminders(), loadStudyStats()]);
  toast('Signed out');
};

document.querySelectorAll('.main-nav a[data-nav], #mobileNavDrawer a[data-nav]').forEach((link) => {
  link.onclick = () => {
    showPublicLanding();
    $('mobileNavDrawer').classList.add('hide');
    $('mobileMenuBtn').setAttribute('aria-expanded', 'false');
  };
});

// Mobile Navigation Drawer
$('mobileMenuBtn').onclick = () => {
  const hidden = $('mobileNavDrawer').classList.toggle('hide');
  $('mobileMenuBtn').setAttribute('aria-expanded', String(!hidden));
};

// Reading Themes (light -> dark -> sepia)
const THEMES = [
  { id: 'light', icon: '☀️', label: 'Light' },
  { id: 'dark', icon: '🌙', label: 'Dark' },
  { id: 'sepia', icon: '📜', label: 'Sepia' }
];
function applyTheme(themeId) {
  const found = THEMES.find((t) => t.id === themeId) || THEMES[0];
  document.documentElement.setAttribute('data-theme', found.id);
  localStorage.setItem('bg09_theme', found.id);
  $('themeIcon').textContent = found.icon;
  $('themeToggleBtn').title = `Theme: ${found.label} (click to switch)`;
}
$('themeToggleBtn').onclick = () => {
  const cur = document.documentElement.getAttribute('data-theme') || 'light';
  const next = THEMES[(THEMES.findIndex((t) => t.id === cur) + 1) % THEMES.length];
  applyTheme(next.id);
  toast(`Theme switched to ${next.label}`);
};
applyTheme(localStorage.getItem('bg09_theme') || 'light');

function updateNav() {
  const accBtn = $('account');
  const wsBtn = $('workspaceBtn');
  const mWsBtn = $('mobileWorkspaceBtn');
  const joinBtn = $('join');
  const bell = $('notifBell');

  if (me) {
    const label = me.role === 'admin' ? 'Admin Console' : 'My Library';
    accBtn.textContent = me.name.split(' ')[0] + ' · ' + (me.role === 'admin' ? 'Admin' : 'Hub');
    accBtn.onclick = () => openWorkspace('overview');
    wsBtn.textContent = label;
    wsBtn.classList.remove('hide');
    wsBtn.onclick = () => openWorkspace('overview');
    mWsBtn.textContent = label;
    mWsBtn.classList.remove('hide');
    mWsBtn.onclick = () => {
      $('mobileNavDrawer').classList.add('hide');
      openWorkspace('overview');
    };
    joinBtn.textContent = 'Open ' + label;
    joinBtn.onclick = () => openWorkspace('overview');
    if (me.role === 'student') {
      bell.classList.remove('hide');
      bell.onclick = () => openWorkspace('notifications');
      refreshUnreadBadge();
    } else {
      bell.classList.add('hide');
    }
  } else {
    accBtn.textContent = 'Login / Register';
    accBtn.onclick = () => authForm('login');
    wsBtn.classList.add('hide');
    mWsBtn.classList.add('hide');
    bell.classList.add('hide');
    joinBtn.textContent = 'Join the library';
    joinBtn.onclick = () => authForm('register');
  }
}

async function refreshUnreadBadge() {
  if (!me || me.role !== 'student') return;
  try {
    const res = await api('/my/notifications');
    const unread = res.notifications.filter((n) => !n.read).length;
    const badge = $('notifBadge');
    if (unread > 0) {
      badge.textContent = unread > 99 ? '99+' : String(unread);
      badge.classList.remove('hide');
    } else {
      badge.classList.add('hide');
    }
  } catch (_) {}
}

// Auth modal
function authForm(mode = 'login') {
  openModal(`
    <h2 id="modalTitle">${mode === 'login' ? 'Welcome back' : 'Create student account'}</h2>
    <p class="section-sub" style="margin-bottom:14px">${
      mode === 'login'
        ? 'Sign in to borrow books, manage study reminders, and access authorized PDFs.'
        : 'Register to get personalized recommendations, loans, and reminders.'
    }</p>
    <div class="tabs">
      <button type="button" id="tl" class="${mode === 'login' ? 'active' : ''}">Login</button>
      <button type="button" id="tr" class="${mode === 'register' ? 'active' : ''}">Register</button>
    </div>
    <form class="form" id="af">
      ${
        mode === 'register'
          ? `
        <div class="form-grid-2">
          <label>Full Name<input name="name" required placeholder="e.g. Priya Nair"></label>
          <label>Student ID<input name="student_id" placeholder="e.g. BG09-2026-108"></label>
        </div>
        <label>Reading Interests (comma-separated)
          <input name="interests" placeholder="Computer Science, Science, Fiction">
        </label>
      `
          : ''
      }
      <label>Email<input type="email" name="email" required placeholder="you@bg09.local"></label>
      <label>Password<input type="password" name="password" minlength="8" required placeholder="At least 8 characters"></label>
      <button class="btn primary" type="submit">${mode === 'login' ? 'Sign in' : 'Create account'}</button>
    </form>
    ${
      mode === 'login'
        ? `
      <div class="demo-box" style="margin-top:14px">
        <div>
          <strong>Demo accounts:</strong> Student (<code>student@bg09.local</code>) or Admin (<code>admin@bg09.local</code>)
        </div>
        <div class="row-actions">
          <button type="button" class="btn sm soft" id="fillStudent">Fill Student</button>
          <button type="button" class="btn sm outline" id="fillAdmin">Fill Admin</button>
        </div>
      </div>
    `
        : ''
    }
  `);

  $('tl').onclick = () => authForm('login');
  $('tr').onclick = () => authForm('register');

  if ($('fillStudent')) {
    $('fillStudent').onclick = () => {
      $('af').email.value = 'student@bg09.local';
      $('af').password.value = 'Student123!';
    };
  }
  if ($('fillAdmin')) {
    $('fillAdmin').onclick = () => {
      $('af').email.value = 'admin@bg09.local';
      $('af').password.value = 'ChangeMe123!';
    };
  }

  $('af').onsubmit = async (e) => {
    e.preventDefault();
    try {
      const data = Object.fromEntries(new FormData(e.target));
      const res = await api(mode === 'login' ? '/login' : '/register', {
        method: 'POST',
        body: JSON.stringify(data)
      });
      me = res.user;
      closeModal();
      updateNav();
      await Promise.all([loadReminders(), loadStudyStats()]);
      toast('Welcome, ' + me.name);
    } catch (err) {
      toast(err.message);
    }
  };
}

// Public stats + Catalog
async function loadStats() {
  try {
    const s = await api('/stats');
    $('countBooks').textContent = s.titles;
    $('countCopies').textContent = s.available_copies;
    $('countCategories').textContent = s.categories;
  } catch (_) {}
}

function updateClearButton() {
  const hasFilters =
    $('query').value.trim() !== '' ||
    $('category').value !== '' ||
    $('building').value !== '' ||
    $('only').checked ||
    $('pdfOnly').checked ||
    $('sortBy').value !== 'title';
  $('clearFilters').classList.toggle('hide', !hasFilters);
}

function recordRecentBook(book) {
  if (!book || !book.id) return;
  try {
    const arr = JSON.parse(localStorage.getItem('bg09_recent_books') || '[]').filter((x) => x.id !== book.id);
    arr.unshift({ id: book.id, title: book.title, pdf_authorized: !!book.pdf_authorized });
    localStorage.setItem('bg09_recent_books', JSON.stringify(arr.slice(0, 4)));
    renderRecentBar();
  } catch (_) {}
}

function renderRecentBar() {
  const bar = $('recentBar');
  if (!bar) return;
  let arr = [];
  try {
    arr = JSON.parse(localStorage.getItem('bg09_recent_books') || '[]');
  } catch (_) {}
  if (!arr.length) {
    bar.classList.add('hide');
    return;
  }
  bar.classList.remove('hide');
  bar.innerHTML =
    '<strong>Recently Viewed:</strong>' +
    arr.map((x) => `<button type="button" class="chip" data-recent-id="${x.id}">${x.pdf_authorized ? '📖 ' : ''}${esc(x.title)}</button>`).join('');
  bar.querySelectorAll('[data-recent-id]').forEach((btn) => {
    btn.onclick = () => openBookDetail(btn.dataset.recentId);
  });
}

async function loadCatalog() {
  try {
    const selectedCategory = $('category').value;
    const selectedBuilding = $('building').value;
    const params = new URLSearchParams({
      q: $('query').value.trim(),
      category: selectedCategory,
      building: selectedBuilding,
      available: $('only').checked ? '1' : '0',
      pdf_only: $('pdfOnly').checked ? '1' : '0',
      sort: $('sortBy').value
    });

    const res = await api('/books?' + params);
    const books = res.books;

    $('resultCount').textContent = `${books.length} ${books.length === 1 ? 'title' : 'titles'} shown`;
    updateClearButton();

    // Populate dropdowns without losing current selection
    $('category').innerHTML =
      '<option value="">All categories</option>' +
      res.categories.map((c) => `<option value="${esc(c)}" ${c === selectedCategory ? 'selected' : ''}>${esc(c)}</option>`).join('');

    $('building').innerHTML =
      '<option value="">All buildings</option>' +
      res.buildings.map((b) => `<option value="${esc(b)}" ${b === selectedBuilding ? 'selected' : ''}>${esc(b)}</option>`).join('');

    // Category chips
    $('categoryChips').innerHTML =
      `<button type="button" class="chip ${selectedCategory === '' ? 'active' : ''}" data-cat="">All</button>` +
      res.categories
        .map(
          (c) =>
            `<button type="button" class="chip ${c === selectedCategory ? 'active' : ''}" data-cat="${esc(c)}">${esc(c)}</button>`
        )
        .join('');

    $('categoryChips').querySelectorAll('[data-cat]').forEach((chip) => {
      chip.onclick = () => {
        $('category').value = chip.dataset.cat;
        loadCatalog();
      };
    });

    $('books').innerHTML =
      books
        .map(
          (b, idx) => `
      <article class="book-card" data-id="${b.id}" tabindex="0">
        ${renderCover(b, 'cover')}
        <div class="book-meta">
          <div class="book-top">
            <span class="cat-tag">#${idx + 1} · ${esc(b.category)}</span>
            ${
              b.avg_rating > 0
                ? `<span class="rating-pill">★ ${b.avg_rating}</span>`
                : ''
            }
          </div>
          <h3>${esc(b.title)}</h3>
          <p class="book-author">by ${esc(b.author)}</p>
          <div class="book-loc">⌖ ${esc(b.building || 'Main Library')} · Fl ${esc(b.floor || '1')} · ${esc(b.room || 'General')} · ${esc(b.rack || 'Rack')} · ${esc(b.shelf || 'Shelf')}</div>
          <div class="book-foot">
            ${availabilityBadge(b)}
            ${b.pdf_available && b.pdf_authorized ? '<span class="pdf-pill">PDF Ready</span>' : ''}
          </div>
          <div class="card-actions">
            ${
              b.pdf_available && b.pdf_authorized
                ? `<button type="button" class="btn sm soft" data-card-read="${b.id}">📖 Read</button>
                   <a class="btn sm primary" href="/api/books/${b.id}/pdf" data-card-dl="${b.id}">⬇ PDF</a>`
                : `<button type="button" class="btn sm outline" data-card-loc="${b.id}">⌖ Locate</button>`
            }
            <button type="button" class="btn sm danger-soft" data-card-del="${b.id}" title="Delete book">🗑 Delete</button>
          </div>
        </div>
      </article>
    `
        )
        .join('') ||
      `<div class="empty-state">
        <strong>No matching books found.</strong>
        <p>Try clearing your search or request this book for the library below.</p>
        <a class="btn sm soft" href="#book-requests">Request a Missing Book</a>
      </div>`;

    $('books').querySelectorAll('[data-card-read]').forEach((btn) => {
      btn.onclick = (e) => {
        e.stopPropagation();
        const book = books.find((x) => String(x.id) === btn.dataset.cardRead);
        if (book) {
          recordRecentBook(book);
          openPdfReader(book);
        }
      };
    });
    $('books').querySelectorAll('[data-card-dl]').forEach((a) => {
      a.onclick = (e) => e.stopPropagation();
    });
    $('books').querySelectorAll('[data-card-loc]').forEach((btn) => {
      btn.onclick = (e) => {
        e.stopPropagation();
        openBookDetail(btn.dataset.cardLoc);
      };
    });

    $('books').querySelectorAll('[data-card-del]').forEach((btn) => {
      btn.onclick = (e) => {
        e.stopPropagation();
        const title = btn.closest('.book-card')?.querySelector('h3')?.textContent || '';
        deleteBookFromSite(btn.dataset.cardDel, title);
      };
    });

    $('books').querySelectorAll('[data-id]').forEach((card) => {
      card.onclick = () => openBookDetail(card.dataset.id);
      card.onkeydown = (e) => {
        if (e.key === 'Enter' || e.key === ' ') {
          e.preventDefault();
          openBookDetail(card.dataset.id);
        }
      };
    });
  } catch (err) {
    toast(err.message);
  }
}

async function loadShelfMap() {
  try {
    const res = await api('/books');
    allBooksCache = res.books;
    renderDigitalLibrary();
    const revSel = $('reviewBookSelect');
    if (revSel) {
      const prevRev = revSel.value;
      revSel.innerHTML =
        '<option value="">All Library Reviews (Overview)</option>' +
        allBooksCache.map((b) => `<option value="${b.id}">${esc(b.title)} (${b.review_count || 0} reviews)</option>`).join('');
      if (prevRev) revSel.value = prevRev;
    }
    const pomoSel = $('pomoBookSelect');
    if (pomoSel) {
      const prevVal = pomoSel.value;
      pomoSel.innerHTML =
        '<option value="0">General Study Session</option>' +
        allBooksCache.map((b) => `<option value="${b.id}">${esc(b.title)} — ${esc(b.author)}</option>`).join('');
      if (prevVal) pomoSel.value = prevVal;
    }
    const buildings = [...new Set(allBooksCache.map((b) => b.building).filter(Boolean))].sort();

    $('shelfBuildingTabs').innerHTML =
      `<button type="button" class="chip ${activeShelfBuilding === '' ? 'active' : ''}" data-sb="">All Buildings</button>` +
      buildings
        .map(
          (b) =>
            `<button type="button" class="chip ${activeShelfBuilding === b ? 'active' : ''}" data-sb="${esc(b)}">${esc(b)}</button>`
        )
        .join('');

    $('shelfBuildingTabs').querySelectorAll('[data-sb]').forEach((btn) => {
      btn.onclick = () => {
        activeShelfBuilding = btn.dataset.sb;
        loadShelfMap();
      };
    });

    const filtered = activeShelfBuilding
      ? allBooksCache.filter((b) => b.building === activeShelfBuilding)
      : allBooksCache;

    const groups = new Map();
    for (const b of filtered) {
      const key = `${b.building || 'Main Library'} · Floor ${b.floor || '1'} · ${b.room || 'General Room'}`;
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key).push(b);
    }

    $('shelfMapGrid').innerHTML =
      [...groups.entries()]
        .map(
          ([loc, items]) => `
        <div class="room-card">
          <div class="room-head">
            <strong>${esc(loc)}</strong>
            <span>${items.length} ${items.length === 1 ? 'title' : 'titles'}</span>
          </div>
          ${items
            .map(
              (b) => `
            <div class="shelf-item" data-shelf-book="${b.id}">
              <div>
                <div class="shelf-item-title">${esc(b.title)}</div>
                <div class="shelf-item-pos">${esc(b.rack || 'Rack —')} · ${esc(b.shelf || 'Shelf —')}</div>
              </div>
              <span class="status-pill ${b.available > 0 ? 'status-ok' : 'status-out'}">${b.available}/${b.total}</span>
            </div>
          `
            )
            .join('')}
        </div>
      `
        )
        .join('') || '<div class="empty-state">No shelf locations configured yet.</div>';

    $('shelfMapGrid').querySelectorAll('[data-shelf-book]').forEach((el) => {
      el.onclick = () => openBookDetail(el.dataset.shelfBook);
    });
  } catch (_) {}
}

$('query').oninput = () => {
  clearTimeout(searchTimer);
  searchTimer = setTimeout(loadCatalog, 220);
};
$('category').onchange = loadCatalog;
$('building').onchange = loadCatalog;
$('sortBy').onchange = loadCatalog;
$('only').onchange = loadCatalog;
$('pdfOnly').onchange = loadCatalog;
$('clearFilters').onclick = () => {
  $('query').value = '';
  $('category').value = '';
  $('building').value = '';
  $('sortBy').value = 'title';
  $('only').checked = false;
  $('pdfOnly').checked = false;
  loadCatalog();
};

// ==================== Citations, QR Shelf Pass, & Loan Due Helpers ====================
function formatCitation(b, style) {
  const author = b.author || 'Unknown Author';
  const title = b.title || 'Untitled';
  const year = b.year || 'n.d.';
  const pub = b.publisher || 'Library Press';
  const isbn = b.isbn ? ` ISBN: ${b.isbn}.` : '';
  if (style === 'MLA') return `${author}. ${title}. ${pub}, ${year}.`;
  if (style === 'IEEE') return `${author}, "${title}," ${pub}, ${year}.${isbn}`;
  if (style === 'BibTeX') {
    const key = (author.split(/\s+/)[0] || 'book').replace(/[^a-z0-9]/gi, '').toLowerCase() + String(year).replace(/\D/g, '');
    return `@book{${key || 'ref'}, title={${title}}, author={${author}}, publisher={${pub}}, year={${year}}${b.isbn ? `, isbn={${b.isbn}}` : ''}}`;
  }
  return `${author} (${year}). ${title}. ${pub}.${isbn}`;
}

function loanStatusPill(loan) {
  if (loan.status !== 'borrowed') return '<span class="status-pill status-ok">returned</span>';
  const diffDays = Math.ceil((new Date(loan.due).getTime() - Date.now()) / 864e5);
  if (diffDays < 0) return `<span class="status-pill status-out">Overdue (${Math.abs(diffDays)}d)</span>`;
  if (diffDays <= 3) return `<span class="status-pill status-low">Due in ${diffDays}d</span>`;
  return `<span class="status-pill status-ok">Borrowed${loan.renewed ? ' · Renewed' : ''}</span>`;
}

// Compact QR Code Version 3-L (29x29) Byte-mode SVG generator (zero external dependencies)
function buildQrSvg(text) {
  const size = 29;
  const bytes = new TextEncoder().encode(String(text).slice(0, 52));
  const totalDataCw = 55;
  const ecCw = 15;
  const bits = [];
  const pushBits = (val, n) => { for (let i = n - 1; i >= 0; i--) bits.push((val >> i) & 1); };
  pushBits(4, 4); // Byte mode
  pushBits(bytes.length, 8);
  for (const b of bytes) pushBits(b, 8);
  pushBits(0, Math.min(4, totalDataCw * 8 - bits.length));
  while (bits.length % 8) bits.push(0);
  const data = [];
  for (let i = 0; i < bits.length; i += 8) {
    let v = 0; for (let k = 0; k < 8; k++) v = (v << 1) | bits[i + k];
    data.push(v);
  }
  for (let pad = 0; data.length < totalDataCw; pad++) data.push(pad % 2 === 0 ? 0xec : 0x11);

  const gfExp = new Uint8Array(512), gfLog = new Uint8Array(256);
  let x = 1;
  for (let i = 0; i < 255; i++) { gfExp[i] = x; gfLog[x] = i; x <<= 1; if (x & 0x100) x ^= 0x11d; }
  for (let i = 255; i < 512; i++) gfExp[i] = gfExp[i - 255];
  const gfMul = (a, b) => (a === 0 || b === 0 ? 0 : gfExp[gfLog[a] + gfLog[b]]);

  let gen = [1];
  for (let i = 0; i < ecCw; i++) {
    const next = new Array(gen.length + 1).fill(0);
    for (let j = 0; j < gen.length; j++) {
      next[j] ^= gen[j];
      next[j + 1] ^= gfMul(gen[j], gfExp[i]);
    }
    gen = next;
  }
  const msg = data.concat(new Array(ecCw).fill(0));
  for (let i = 0; i < data.length; i++) {
    const coef = msg[i];
    if (coef !== 0) for (let j = 0; j < gen.length; j++) msg[i + j] ^= gfMul(gen[j], coef);
  }
  const allBits = [];
  for (const b of data.concat(msg.slice(data.length))) {
    for (let i = 7; i >= 0; i--) allBits.push((b >> i) & 1);
  }
  for (let i = 0; i < 7; i++) allBits.push(0);

  const m = Array.from({ length: size }, () => new Array(size).fill(-1));
  const res = Array.from({ length: size }, () => new Array(size).fill(false));
  const setMod = (r, c, v) => { m[r][c] = v ? 1 : 0; res[r][c] = true; };
  const finder = (r0, c0) => {
    for (let dr = -1; dr <= 7; dr++) for (let dc = -1; dc <= 7; dc++) {
      const r = r0 + dr, c = c0 + dc;
      if (r < 0 || r >= size || c < 0 || c >= size) continue;
      const inB = dr >= 0 && dr <= 6 && dc >= 0 && dc <= 6;
      const on = inB && (dr === 0 || dr === 6 || dc === 0 || dc === 6 || (dr >= 2 && dr <= 4 && dc >= 2 && dc <= 4));
      setMod(r, c, on);
    }
  };
  finder(0, 0); finder(0, size - 7); finder(size - 7, 0);
  for (let dr = -2; dr <= 2; dr++) for (let dc = -2; dc <= 2; dc++) {
    setMod(22 + dr, 22 + dc, Math.abs(dr) === 2 || Math.abs(dc) === 2 || (dr === 0 && dc === 0));
  }
  for (let i = 8; i < size - 8; i++) { setMod(6, i, i % 2 === 0); setMod(i, 6, i % 2 === 0); }
  setMod(size - 8, 8, 1);
  for (let i = 0; i < 9; i++) {
    if (i !== 6) { res[8][i] = true; res[i][8] = true; }
    if (i < 8) { res[8][size - 1 - i] = true; if (i !== 7) res[size - 1 - i][8] = true; }
  }

  let bi = 0, dir = -1;
  for (let col = size - 1; col > 0; col -= 2) {
    if (col === 6) col--;
    for (let step = 0; step < size; step++) {
      const r = dir === -1 ? size - 1 - step : step;
      for (let dc = 0; dc < 2; dc++) {
        const c = col - dc;
        if (!res[r][c]) {
          const bit = bi < allBits.length ? allBits[bi++] : 0;
          m[r][c] = bit ^ ((r + c) % 2 === 0 ? 1 : 0); // Mask 0
        }
      }
    }
    dir *= -1;
  }

  // Format bits for EC Level L (01) + Mask 0 (000) -> 0x77c4 (15 bits)
  const fmt = 0x77c4;
  for (let i = 0; i < 15; i++) {
    const bit = (fmt >> i) & 1;
    if (i < 6) m[8][i] = bit; else if (i < 8) m[8][i + 1] = bit; else m[8][size - 15 + i] = bit;
    if (i < 8) m[size - 1 - i][8] = bit; else if (i < 9) m[7][8] = bit; else m[14 - i][8] = bit;
  }

  const rects = [];
  for (let r = 0; r < size; r++) for (let c = 0; c < size; c++) {
    if (m[r][c] === 1) rects.push(`<rect x="${c + 2}" y="${r + 2}" width="1" height="1"/>`);
  }
  return `<svg viewBox="0 0 ${size + 4} ${size + 4}" xmlns="http://www.w3.org/2000/svg" shape-rendering="crispEdges"><rect width="${size + 4}" height="${size + 4}" fill="#ffffff"/><g fill="#123e30">${rects.join('')}</g></svg>`;
}

function openShelfPassModal(book) {
  const link = `${location.origin}/?book=${book.id}`;
  openModal(`
    <span class="eyebrow">PRINTABLE SHELF LOCATOR PASS</span>
    <h2 id="modalTitle">${esc(book.title)}</h2>
    <div class="qr-slip">
      <div>
        <p style="margin:0 0 6px;font-size:13px"><strong>Author:</strong> ${esc(book.author)}</p>
        <p style="margin:0 0 6px;font-size:13px"><strong>ISBN:</strong> ${esc(book.isbn || '—')} · <strong>Category:</strong> ${esc(book.category)}</p>
        <div class="location-steps" style="margin-top:10px">
          <span class="loc-chip">Building: ${esc(book.building || '—')}</span>
          <span class="loc-chip">Floor: ${esc(book.floor || '—')}</span>
          <span class="loc-chip">Room: ${esc(book.room || '—')}</span>
          <span class="loc-chip">Rack: ${esc(book.rack || '—')}</span>
          <span class="loc-chip">Shelf: ${esc(book.shelf || '—')}</span>
        </div>
        <p class="row-sub" style="margin-top:10px">Scan QR code to open this book's live availability &amp; shelf record.</p>
      </div>
      <div class="qr-box">${buildQrSvg(link)}</div>
    </div>
    <div class="detail-actions no-print" style="margin-top:16px">
      <button type="button" class="btn primary" id="printSlipBtn">🖨 Print Shelf Pass</button>
      <button type="button" class="btn outline" id="backFromSlipBtn">← Back to Book</button>
    </div>
  `);
  $('printSlipBtn').onclick = () => window.print();
  $('backFromSlipBtn').onclick = () => openBookDetail(book.id);
}

// Delete Book confirmation modal
function deleteBookFromSite(bookId, title) {
  const safeTitle = esc(title || 'this book');
  openModal(`
    <span class="eyebrow">CATALOG MANAGEMENT</span>
    <h2 id="modalTitle" style="margin:4px 0 8px">Delete Book</h2>
    <p class="section-sub" style="margin:0 0 18px">
      Are you sure you want to remove <strong>${safeTitle}</strong> from Knowledge Hub Library? This also deletes its loans, reservations, bookmarks, and reviews.
    </p>
    <div style="display:flex;gap:10px;justify-content:flex-end;flex-wrap:wrap">
      <button type="button" class="btn outline" id="cancelDeleteBookBtn">Cancel</button>
      <button type="button" class="btn danger-soft" id="confirmDeleteBookBtn">🗑 Yes, Delete Book</button>
    </div>
  `);
  $('cancelDeleteBookBtn').onclick = closeModal;
  $('confirmDeleteBookBtn').onclick = async () => {
    const btn = $('confirmDeleteBookBtn');
    btn.disabled = true;
    btn.textContent = 'Deleting...';
    try {
      await api('/books/' + bookId, { method: 'DELETE' });
      closeModal();
      toast('Book deleted');
      await Promise.all([loadCatalog(), loadStats(), loadShelfMap(), loadReviewsSummary()]);
      if (typeof loadDigitalLibrary === 'function') await loadDigitalLibrary();
      else if (typeof renderDigitalLibrary === 'function') renderDigitalLibrary();
    } catch (err) {
      btn.disabled = false;
      btn.textContent = '🗑 Yes, Delete Book';
      toast(err.message);
    }
  };
}

// Book Detail Modal
async function openBookDetail(id) {
  try {
    const res = await api('/books/' + id);
    const b = res.book;
    const st = res.user_state;
    recordRecentBook(b);

    let actionButtons = '';
    if (st?.active_loan) {
      actionButtons += `<button class="btn primary" id="returnMineBtn" data-loan="${st.active_loan.id}">Return my copy (Due ${formatDate(st.active_loan.due)})</button>`;
      if (!st.active_loan.renewed) {
        actionButtons += `<button class="btn outline" id="renewMineBtn" data-loan="${st.active_loan.id}">↻ Renew +7 days</button>`;
      }
    } else if (b.available > 0) {
      actionButtons += `<button class="btn primary" id="borrowBtn">Borrow book (14 days)</button>`;
    } else if (st?.reserved) {
      actionButtons += `<button class="btn outline" id="unreserveBtn">Leave waitlist (#${st.waitlist_position})</button>`;
    } else {
      actionButtons += `<button class="btn primary" id="reserveBtn">Join waitlist (${res.waitlist_count} waiting)</button>`;
    }

    actionButtons += `<button class="btn soft" id="favBtn">${st?.favorite ? '♥ Favourited' : '♡ Favourite'}</button>`;
    actionButtons += `<button class="btn outline" id="shelfPassBtn">⌖ Shelf Pass &amp; QR</button>`;

    if (b.pdf_available) {
      if (b.pdf_authorized || me?.role === 'admin') {
        actionButtons += `<button class="btn outline" id="readPdfBtn">Read PDF</button>`;
        actionButtons += `<button class="btn primary" id="dlPdfBtn">⬇ Download PDF</button>`;
      } else {
        actionButtons += `<span class="pill-muted">PDF pending admin rights confirmation</span>`;
      }
    }

    if (me?.role === 'admin') {
      actionButtons += `<button class="btn soft" id="editThisBookBtn">Edit Book</button>`;
    }
    actionButtons += `<button class="btn danger-soft" id="deleteThisBookBtn">🗑 Delete Book</button>`;

    const myRating = st?.my_review?.rating || 5;
    const myBody = st?.my_review?.body || '';
    let noteData = { page_num: '', note_text: '' };
    if (me) {
      try {
        const nr = await api(`/books/${id}/note`);
        if (nr.note) noteData = nr.note;
      } catch (_) {}
    }

    openModal(`
      <div class="detail-header">
        ${renderCover(b, 'detail-cover')}
        <div>
          <div style="display:flex;gap:8px;align-items:center;flex-wrap:wrap">
            <span class="cat-tag">${esc(b.category)}</span>
            ${b.avg_rating > 0 ? `<span class="rating-pill">★ ${b.avg_rating} (${b.review_count})</span>` : '<span class="pill-muted">No reviews yet</span>'}
            ${availabilityBadge(b)}
          </div>
          <h2 id="modalTitle" style="margin-top:8px">${esc(b.title)}</h2>
          <p class="section-sub">By <strong>${esc(b.author)}</strong> · ${esc(b.language || 'English')}${b.year ? ' · ' + esc(b.year) : ''}</p>
          <p style="font-size:13px;color:var(--ink);margin:10px 0 6px">${esc(b.description || 'No description provided.')}</p>
          <p style="font-size:12px;color:var(--muted);margin:0">
            ISBN: ${esc(b.isbn || '—')} · Publisher: ${esc(b.publisher || '—')} · ${b.pages ? b.pages + ' pages' : 'Pages N/A'}
          </p>
        </div>
      </div>

      <div class="location-box">
        <strong style="font-size:12px;color:var(--g);letter-spacing:0.6px">⌖ EXACT PHYSICAL SHELF LOCATION</strong>
        <div class="location-steps">
          <span class="loc-chip">Building: ${esc(b.building || 'Not assigned')}</span>
          <span class="loc-chip">Floor: ${esc(b.floor || '—')}</span>
          <span class="loc-chip">Room: ${esc(b.room || '—')}</span>
          <span class="loc-chip">Rack: ${esc(b.rack || '—')}</span>
          <span class="loc-chip">Shelf: ${esc(b.shelf || '—')}</span>
        </div>
        <div class="walking-note">
          <strong>Walking Route:</strong> Enter <strong>${esc(b.building || 'Main Library')}</strong> → Take stairs/lift to <strong>Floor ${esc(b.floor || '1')}</strong> → Walk into <strong>${esc(b.room || 'Reading Room')}</strong> → Find <strong>${esc(b.rack || 'Rack')}</strong> → Pick from <strong>${esc(b.shelf || 'Shelf')}</strong>.
        </div>
      </div>

      <div class="detail-actions">${actionButtons}</div>

      <div style="margin:16px 0">
        <div style="display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap;margin-bottom:8px">
          <strong style="font-size:12px;color:var(--g)">CITATIONS</strong>
          <div class="chips" id="citeStyleChips">
            <button type="button" class="chip active" data-cite="APA">APA</button>
            <button type="button" class="chip" data-cite="MLA">MLA</button>
            <button type="button" class="chip" data-cite="IEEE">IEEE</button>
            <button type="button" class="chip" data-cite="BibTeX">BibTeX</button>
          </div>
        </div>
        <div class="cite-box" id="citeOutput">${esc(formatCitation(b, 'APA'))}</div>
        <div style="margin-top:8px"><button type="button" class="btn sm soft" id="copyCiteBtn">📋 Copy Citation</button></div>
      </div>

      <hr style="border:0;border-top:1px solid var(--line);margin:18px 0">

      <form class="form" id="noteForm" style="margin-bottom:18px">
        <strong style="font-size:13px">Personal Study Notes &amp; Page Bookmark</strong>
        ${
          b.pages > 0 && noteData.page_num > 0
            ? `<div>
                 <div class="row-sub">Reading Progress: Page ${noteData.page_num} of ${b.pages} (${Math.min(100, Math.round((noteData.page_num / b.pages) * 100))}%)</div>
                 <div class="progress-track"><div class="progress-fill" style="width:${Math.min(100, Math.round((noteData.page_num / b.pages) * 100))}%"></div></div>
               </div>`
            : ''
        }
        <div class="form-grid-2">
          <label>Bookmark Page #
            <input type="number" name="page_num" min="0" value="${esc(noteData.page_num || '')}" placeholder="e.g. 42">
          </label>
          <label>Study Notes
            <input name="note_text" value="${esc(noteData.note_text || '')}" placeholder="${me ? 'Key takeaways or exam notes...' : 'Sign in to save personal notes'}">
          </label>
        </div>
        <div><button class="btn soft sm" type="submit">Save Bookmark &amp; Note</button></div>
      </form>

      <form class="form" id="reviewForm">
        <div class="form-grid-2">
          <label>Your Rating
            <select name="rating">
              ${[5, 4, 3, 2, 1].map((n) => `<option value="${n}" ${n === myRating ? 'selected' : ''}>${'★'.repeat(n)} (${n}/5)</option>`).join('')}
            </select>
          </label>
          <label>Review Comment
            <input name="body" value="${esc(myBody)}" placeholder="Share helpful notes for other students...">
          </label>
        </div>
        <div><button class="btn soft sm" type="submit">${st?.my_review ? 'Update Review' : 'Post Review'}</button></div>
      </form>

      <h3 style="margin:20px 0 8px;font-family:Manrope,sans-serif">Reader Reviews &amp; Rating Graph (${res.reviews.length})</h3>
      ${renderRatingGraphHtml(b.avg_rating, res.reviews.length, res.rating_breakdown)}
      ${
        res.reviews.length
          ? res.reviews
              .map(
                (r) => `
          <div class="review-card">
            <div style="display:flex;justify-content:space-between;align-items:center">
              <strong style="font-size:13px">${esc(r.name)}</strong>
              <span class="rating-pill">${'★'.repeat(r.rating)}${'☆'.repeat(5 - r.rating)}</span>
            </div>
            ${r.body ? `<p style="font-size:13px;color:var(--muted);margin:5px 0 0">${esc(r.body)}</p>` : ''}
          </div>
        `
              )
              .join('')
          : '<p class="section-sub">Be the first reader to leave a review.</p>'
      }
    `);

    $('shelfPassBtn').onclick = () => openShelfPassModal(b);
    $('citeStyleChips').querySelectorAll('[data-cite]').forEach((chip) => {
      chip.onclick = () => {
        $('citeStyleChips').querySelectorAll('[data-cite]').forEach((c) => c.classList.remove('active'));
        chip.classList.add('active');
        $('citeOutput').textContent = formatCitation(b, chip.dataset.cite);
      };
    });
    $('copyCiteBtn').onclick = async () => {
      try {
        await navigator.clipboard.writeText($('citeOutput').textContent);
        toast('Citation copied');
      } catch (_) {
        toast('Select and copy the citation text');
      }
    };

    const requireAuth = async (fn) => {
      if (!me) {
        authForm('login');
        return;
      }
      try {
        await fn();
      } catch (err) {
        toast(err.message);
      }
    };

    $('noteForm').onsubmit = (e) => {
      e.preventDefault();
      requireAuth(async () => {
        const d = Object.fromEntries(new FormData(e.target));
        await api(`/books/${id}/note`, { method: 'PUT', body: JSON.stringify(d) });
        toast('Study note & bookmark saved');
      });
    };

    if ($('borrowBtn')) {
      $('borrowBtn').onclick = () =>
        requireAuth(async () => {
          const x = await api(`/books/${id}/borrow`, { method: 'POST', body: '{}' });
          toast('Book issued! Due ' + formatDate(x.due));
          await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
          openBookDetail(id);
        });
    }

    if ($('returnMineBtn')) {
      $('returnMineBtn').onclick = () =>
        requireAuth(async () => {
          const loanId = $('returnMineBtn').dataset.loan;
          await api(`/my/loans/${loanId}/return`, { method: 'POST', body: '{}' });
          toast('Book returned! Thank you.');
          await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
          openBookDetail(id);
        });
    }

    if ($('renewMineBtn')) {
      $('renewMineBtn').onclick = () =>
        requireAuth(async () => {
          const loanId = $('renewMineBtn').dataset.loan;
          const out = await api(`/my/loans/${loanId}/renew`, { method: 'POST', body: '{}' });
          toast('Renewed! New due date: ' + formatDate(out.due));
          openBookDetail(id);
        });
    }

    if ($('reserveBtn')) {
      $('reserveBtn').onclick = () =>
        requireAuth(async () => {
          const x = await api(`/books/${id}/reserve`, { method: 'POST', body: '{}' });
          toast(`Added to waitlist (#${x.position})`);
          openBookDetail(id);
        });
    }

    if ($('unreserveBtn')) {
      $('unreserveBtn').onclick = () =>
        requireAuth(async () => {
          await api(`/books/${id}/reserve`, { method: 'DELETE' });
          toast('Removed from waitlist');
          openBookDetail(id);
        });
    }

    $('favBtn').onclick = () =>
      requireAuth(async () => {
        const x = await api(`/books/${id}/favorite`, { method: 'POST', body: '{}' });
        toast(x.favorite ? 'Saved to favourites' : 'Removed from favourites');
        openBookDetail(id);
      });

    if ($('readPdfBtn')) {
      $('readPdfBtn').onclick = () => openPdfReader(b);
    }

    if ($('dlPdfBtn')) {
      $('dlPdfBtn').onclick = () => {
        location.href = `/api/books/${id}/pdf`;
      };
    }

    if ($('editThisBookBtn')) {
      $('editThisBookBtn').onclick = () => openEditBookModal(b);
    }

    if ($('deleteThisBookBtn')) {
      $('deleteThisBookBtn').onclick = () => deleteBookFromSite(b.id, b.title);
    }

    $('reviewForm').onsubmit = (e) => {
      e.preventDefault();
      requireAuth(async () => {
        const d = Object.fromEntries(new FormData(e.target));
        await api(`/books/${id}/review`, { method: 'POST', body: JSON.stringify(d) });
        toast('Review saved');
        await Promise.all([loadCatalog(), loadShelfMap(), loadReviewsSummary()]);
        openBookDetail(id);
      });
    };
  } catch (err) {
    toast(err.message);
  }
}

function openPdfReader(book) {
  openModal(
    `
    <div style="display:flex;justify-content:space-between;align-items:center;gap:12px;flex-wrap:wrap;padding-right:36px">
      <div>
        <span class="eyebrow">DIGITAL EDITION</span>
        <h2 id="modalTitle" style="margin:2px 0 0">${esc(book.title)}</h2>
      </div>
      <a class="btn sm primary" href="/api/books/${book.id}/pdf">Download PDF</a>
    </div>
    <iframe class="pdf-frame" src="/api/books/${book.id}/pdf?inline=1" title="${esc(book.title)} PDF reader"></iframe>
  `,
    { wide: true }
  );
}

// Book Form (used for Add & Edit)
function bookFormHtml(book = null) {
  const b = book || {};
  return `
    <form id="bookForm" class="form">
      <div class="form-grid-2">
        <label>Title *<input name="title" value="${esc(b.title || '')}" required></label>
        <label>Author *<input name="author" value="${esc(b.author || '')}" required></label>
      </div>
      <div class="form-grid-3">
        <label>Category<input name="category" value="${esc(b.category || '')}" placeholder="Computer Science"></label>
        <label>ISBN<input name="isbn" value="${esc(b.isbn || '')}" placeholder="978-..."></label>
        <label>Year<input name="year" value="${esc(b.year || '')}" placeholder="2024"></label>
      </div>
      <div class="form-grid-3">
        <label>Publisher<input name="publisher" value="${esc(b.publisher || '')}"></label>
        <label>Language<input name="language" value="${esc(b.language || 'English')}"></label>
        <label>Pages<input name="pages" type="number" min="0" value="${b.pages || ''}"></label>
      </div>
      <div class="form-grid-3">
        <label>Total Copies *<input name="total" type="number" min="1" value="${b.total || 1}" required></label>
        <label>Available Copies *<input name="available" type="number" min="0" value="${b.available ?? b.total ?? 1}" required></label>
        <label>Cover Image URL<input name="cover" value="${esc(b.cover || '')}" placeholder="https://..."></label>
      </div>
      <label>Description<textarea name="description">${esc(b.description || '')}</textarea></label>
      <div class="location-box" style="margin:4px 0">
        <strong style="font-size:12px;color:var(--g)">PHYSICAL SHELF LOCATION (WHERE THIS BOOK IS STORED)</strong>
        <div class="form-grid-3" style="margin-top:8px">
          <label>Building *<input name="building" value="${esc(b.building || '')}" placeholder="A Block" required></label>
          <label>Floor *<input name="floor" value="${esc(b.floor || '')}" placeholder="1" required></label>
          <label>Room *<input name="room" value="${esc(b.room || '')}" placeholder="Room 101" required></label>
        </div>
        <div class="form-grid-2" style="margin-top:8px">
          <label>Rack *<input name="rack" value="${esc(b.rack || '')}" placeholder="Rack 01" required></label>
          <label>Shelf *<input name="shelf" value="${esc(b.shelf || '')}" placeholder="Shelf 02" required></label>
        </div>
        <div id="locLivePreview" class="walking-note" style="margin-top:10px"></div>
      </div>
      <div class="form-grid-2">
        <label>${book ? 'Replace PDF (optional)' : 'Upload Book PDF (optional, max 20 MB)'}
          <input type="file" name="pdf" accept="application/pdf">
        </label>
        <div style="display:flex;align-items:flex-end;padding-bottom:6px">
          <label class="checkbox-row">
            <input type="checkbox" name="pdf_allowed" value="1" ${!book || b.pdf_allowed ? 'checked' : ''}>
            <span>Allow students to read &amp; download this PDF</span>
          </label>
        </div>
      </div>
      <div>
        <button class="btn primary" type="submit">${book ? 'Save Changes' : 'Add Book & Save Location'}</button>
      </div>
    </form>
  `;
}

function wireBookLocationPreview() {
  const form = $('bookForm');
  const prev = $('locLivePreview');
  if (!form || !prev) return;
  const update = () => {
    const bldg = form.building.value.trim() || 'Building';
    const flr = form.floor.value.trim() || '1';
    const rm = form.room.value.trim() || 'Room';
    const rk = form.rack.value.trim() || 'Rack';
    const sh = form.shelf.value.trim() || 'Shelf';
    prev.innerHTML = `<strong>Shelf Preview:</strong> ⌖ ${esc(bldg)} → Floor ${esc(flr)} → ${esc(rm)} → ${esc(rk)} → ${esc(sh)}`;
  };
  ['building', 'floor', 'room', 'rack', 'shelf'].forEach((k) => {
    if (form[k]) form[k].oninput = update;
  });
  update();
}

function openAddBookModal() {
  openModal(`
    <span class="eyebrow">LIBRARY CATALOG</span>
    <h2 id="modalTitle">Add Book &amp; Shelf Location</h2>
    <p class="section-sub" style="margin-bottom:12px">Add a book to the catalog, specify its exact physical shelf location, and optionally attach a readable/downloadable PDF.</p>
    ${bookFormHtml()}
  `);
  wireBookLocationPreview();
  $('bookForm').onsubmit = async (e) => {
    e.preventDefault();
    try {
      const f = new FormData(e.target);
      f.set('pdf_allowed', e.target.pdf_allowed.checked ? '1' : '0');
      const endpoint = me?.role === 'admin' ? '/admin/books' : '/books';
      await api(endpoint, { method: 'POST', body: f });
      toast('Book & shelf location added!');
      closeModal();
      await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
      if (!$('workspaceSection').classList.contains('hide')) {
        renderWorkspaceTab('books');
      }
    } catch (err) {
      toast(err.message);
    }
  };
}

$('catalogAddBookBtn').onclick = openAddBookModal;

function openBulkImportModal() {
  const sample =
    'title,author,isbn,category,publisher,year,language,pages,total,available,building,floor,room,rack,shelf,description\n' +
    'Design Patterns,Erich Gamma,978-0201633610,Computer Science,Addison-Wesley,1994,English,395,3,3,C Block,1,Lab 102,Rack 03,Shelf 01,Elements of Reusable Object-Oriented Software.';
  openModal(`
    <span class="eyebrow">BULK CATALOG IMPORT</span>
    <h2 id="modalTitle">Import Books via CSV</h2>
    <p class="section-sub" style="margin-bottom:12px">Upload a <code>.csv</code> file or paste CSV rows below. First row can be headers.</p>
    <form id="bulkImportForm" class="form">
      <label>Choose CSV File (optional)<input type="file" id="csvFileInput" accept=".csv,text/csv"></label>
      <label>CSV Data<textarea name="csv" id="csvTextArea" rows="6" required>${esc(sample)}</textarea></label>
      <div class="row-actions">
        <button class="btn primary" type="submit">Import Books</button>
      </div>
    </form>
  `);
  $('csvFileInput').onchange = async (e) => {
    const file = e.target.files?.[0];
    if (file) $('csvTextArea').value = await file.text();
  };
  $('bulkImportForm').onsubmit = async (e) => {
    e.preventDefault();
    try {
      const res = await api('/admin/books/import', {
        method: 'POST',
        body: JSON.stringify({ csv: $('csvTextArea').value })
      });
      toast(`Imported ${res.imported} books (${res.skipped} skipped)`);
      closeModal();
      await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
      renderWorkspaceTab('books');
    } catch (err) {
      toast(err.message);
    }
  };
}

function openEditBookModal(book) {
  openModal(`
    <span class="eyebrow">CATALOG MANAGEMENT</span>
    <h2 id="modalTitle">Edit: ${esc(book.title)}</h2>
    ${bookFormHtml(book)}
  `);
  wireBookLocationPreview();
  $('bookForm').onsubmit = async (e) => {
    e.preventDefault();
    try {
      const f = new FormData(e.target);
      f.set('pdf_allowed', e.target.pdf_allowed.checked ? '1' : '0');
      await api(`/admin/books/${book.id}`, { method: 'PUT', body: f });
      toast('Book updated');
      closeModal();
      await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
      if (!$('workspaceSection').classList.contains('hide')) {
        renderWorkspaceTab(currentWorkspaceTab);
      }
    } catch (err) {
      toast(err.message);
    }
  };
}

// Workspace renderer (Student & Admin)
async function renderWorkspaceTab(tab) {
  const el = $('workspaceBody');
  el.innerHTML = '<p class="section-sub">Loading...</p>';

  try {
    if (me.role === 'admin') {
      if (tab === 'overview') {
        const s = await api('/admin/stats');
        const [loansRes, actRes] = await Promise.all([api('/admin/loans'), api('/admin/activity')]);
        const activeLoans = loansRes.loans.filter((l) => l.status === 'borrowed').slice(0, 5);

        el.innerHTML = `
          <div class="kpi-grid">
            <div class="kpi-card"><b>${s.books}</b><span>Book Titles</span></div>
            <div class="kpi-card"><b>${s.available} / ${s.copies}</b><span>Available Copies</span></div>
            <div class="kpi-card"><b>${s.loans}</b><span>Active Loans</span></div>
            <div class="kpi-card"><b>${s.reservations}</b><span>Waitlist Entries</span></div>
            <div class="kpi-card"><b>${s.users}</b><span>Students</span></div>
          </div>
          <div class="form-grid-2">
            <div>
              <h3>Recent Active Loans</h3>
              ${
                activeLoans.length
                  ? activeLoans
                      .map(
                        (l) => `
                  <div class="row">
                    <div class="row-main">
                      <strong>${esc(l.title)}</strong>
                      <span class="row-sub">${esc(l.user_name)} · Due ${formatDate(l.due)}</span>
                    </div>
                    <button class="btn sm soft" data-ret="${l.id}">Mark Returned</button>
                  </div>`
                      )
                      .join('')
                  : '<p class="section-sub">No active loans right now.</p>'
              }
            </div>
            <div>
              <h3>Recent Admin Activity</h3>
              ${
                actRes.activity.slice(0, 5).length
                  ? actRes.activity
                      .slice(0, 5)
                      .map(
                        (a) => `
                  <div class="row">
                    <div class="row-main">
                      <strong>${esc(a.action)}</strong>
                      <span class="row-sub">${esc(a.details)}</span>
                    </div>
                    <span class="row-sub">${formatDateTime(a.created)}</span>
                  </div>`
                      )
                      .join('')
                  : '<p class="section-sub">No recorded actions yet.</p>'
              }
            </div>
          </div>
        `;
        el.querySelectorAll('[data-ret]').forEach((btn) => {
          btn.onclick = async () => {
            await api(`/admin/loans/${btn.dataset.ret}/return`, { method: 'POST', body: '{}' });
            toast('Loan marked returned');
            await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
            renderWorkspaceTab('overview');
          };
        });
      }

      if (tab === 'add-book') {
        el.innerHTML = `<h3>Add New Book</h3>${bookFormHtml()}`;
        wireBookLocationPreview();
        $('bookForm').onsubmit = async (e) => {
          e.preventDefault();
          const f = new FormData(e.target);
          f.set('pdf_allowed', e.target.pdf_allowed.checked ? '1' : '0');
          await api('/admin/books', { method: 'POST', body: f });
          toast('Book added to catalog');
          await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
          openWorkspace('books');
        };
      }

      if (tab === 'books') {
        const res = await api('/admin/books');
        el.innerHTML = `
          <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:12px;flex-wrap:wrap;gap:10px">
            <h3 style="margin:0">Catalog Management (${res.books.length})</h3>
            <div class="row-actions">
              <a class="btn sm outline" href="/api/admin/export?type=books">⬇ Export CSV</a>
              <button class="btn sm soft" id="bulkImportBtn" type="button">⬆ Import CSV</button>
              <button class="btn sm primary" id="quickAddBook" type="button">+ Add Book</button>
            </div>
          </div>
          ${res.books
            .map(
              (b) => `
            <div class="row">
              <div class="row-main">
                <strong>${esc(b.title)} <span class="row-sub">by ${esc(b.author)}</span></strong>
                <span class="row-sub">
                  ${esc(b.category)} · ${b.available}/${b.total} available · ${esc(b.building || '—')} ${esc(b.room || '')} ${esc(b.shelf || '')}
                  ${b.pdf_available ? (b.pdf_allowed ? ' · PDF Authorized' : ' · PDF Pending Approval') : ''}
                  ${b.waitlist_count ? ` · ${b.waitlist_count} waiting` : ''}
                </span>
              </div>
              <div class="row-actions">
                <button class="btn sm outline" data-view="${b.id}">View</button>
                <button class="btn sm soft" data-edit="${b.id}">Edit</button>
                <button class="btn sm danger-soft" data-del="${b.id}">Delete</button>
              </div>
            </div>
          `
            )
            .join('')}
        `;
        $('quickAddBook').onclick = () => openWorkspace('add-book');
        $('bulkImportBtn').onclick = openBulkImportModal;
        el.querySelectorAll('[data-view]').forEach((btn) => {
          btn.onclick = () => openBookDetail(btn.dataset.view);
        });
        el.querySelectorAll('[data-edit]').forEach((btn) => {
          const book = res.books.find((x) => String(x.id) === btn.dataset.edit);
          btn.onclick = () => openEditBookModal(book);
        });
        el.querySelectorAll('[data-del]').forEach((btn) => {
          btn.onclick = async () => {
            if (!confirm('Delete this book and all its loans/reviews?')) return;
            await api(`/admin/books/${btn.dataset.del}`, { method: 'DELETE' });
            toast('Book deleted');
            await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
            renderWorkspaceTab('books');
          };
        });
      }

      if (tab === 'loans') {
        const res = await api('/admin/loans');
        el.innerHTML =
          `<div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:12px;flex-wrap:wrap;gap:10px">
            <h3 style="margin:0">All Loans (${res.loans.length})</h3>
            <a class="btn sm outline" href="/api/admin/export?type=loans">⬇ Export Loans CSV</a>
          </div>` +
          (res.loans
            .map(
              (l) => `
            <div class="row">
              <div class="row-main">
                <strong>${esc(l.title)}</strong>
                <span class="row-sub">Borrower: ${esc(l.user_name)} (${esc(l.user_email)}) · Due ${formatDate(l.due)}</span>
              </div>
              <div class="row-actions">
                ${loanStatusPill(l)}
                ${l.status === 'borrowed' ? `<button class="btn sm soft" data-ret="${l.id}">Mark Returned</button>` : ''}
              </div>
            </div>`
            )
            .join('') || '<p class="section-sub">No loan history yet.</p>');

        el.querySelectorAll('[data-ret]').forEach((btn) => {
          btn.onclick = async () => {
            await api(`/admin/loans/${btn.dataset.ret}/return`, { method: 'POST', body: '{}' });
            toast('Book checked back in');
            await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
            renderWorkspaceTab('loans');
          };
        });
      }

      if (tab === 'waitlists') {
        const res = await api('/admin/reservations');
        el.innerHTML =
          `<h3>Waitlist Reservations (${res.reservations.length})</h3>` +
          (res.reservations
            .map(
              (r) => `
            <div class="row">
              <div class="row-main">
                <strong>${esc(r.title)}</strong>
                <span class="row-sub">${esc(r.user_name)} (${esc(r.user_email)}) · Requested ${formatDateTime(r.created)}</span>
              </div>
              <span class="status-pill ${r.available > 0 ? 'status-ok' : 'status-out'}">${r.available} copies free</span>
            </div>`
            )
            .join('') || '<p class="section-sub">No readers are currently on a waitlist.</p>');
      }

      if (tab === 'users') {
        const res = await api('/admin/users');
        el.innerHTML =
          `<h3>Registered Users (${res.users.length})</h3>` +
          res.users
            .map(
              (u) => `
            <div class="row">
              <div class="row-main">
                <strong>${esc(u.name)} <span class="pill-muted">${esc(u.role)}</span></strong>
                <span class="row-sub">${esc(u.email)}${u.student_id ? ' · ID: ' + esc(u.student_id) : ''}${u.interests ? ' · Interests: ' + esc(u.interests) : ''}</span>
              </div>
              <span class="row-sub">${u.active_loans} active loans</span>
            </div>`
            )
            .join('');
      }

      if (tab === 'announcement') {
        el.innerHTML = `
          <h3>Broadcast Student Announcement</h3>
          <p class="section-sub" style="margin-bottom:14px">Sends an in-app notification to every registered student account.</p>
          <form id="announceForm" class="form">
            <label>Headline<input name="title" required placeholder="e.g. Extended Exam Week Library Hours"></label>
            <label>Message<textarea name="message" required placeholder="Write the announcement details..."></textarea></label>
            <div><button class="btn primary" type="submit">Send Announcement</button></div>
          </form>
        `;
        $('announceForm').onsubmit = async (e) => {
          e.preventDefault();
          const res = await api('/admin/announce', {
            method: 'POST',
            body: JSON.stringify(Object.fromEntries(new FormData(e.target)))
          });
          toast(`Announcement sent to ${res.sent} students`);
          e.target.reset();
        };
      }

      if (tab === 'activity') {
        const res = await api('/admin/activity');
        el.innerHTML =
          `<div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:12px;flex-wrap:wrap;gap:10px">
            <h3 style="margin:0">Audit Activity Log</h3>
            <a class="btn sm outline" href="/api/admin/export?type=activity">⬇ Export Activity CSV</a>
          </div>` +
          (res.activity
            .map(
              (a) => `
            <div class="row">
              <div class="row-main">
                <strong>${esc(a.action)}</strong>
                <span class="row-sub">${esc(a.details)} · by ${esc(a.admin_name || 'Admin')}</span>
              </div>
              <span class="row-sub">${formatDateTime(a.created)}</span>
            </div>`
            )
            .join('') || '<p class="section-sub">No activity recorded yet.</p>');
      }
    } else {
      // Student Study Hub
      if (tab === 'overview') {
        const [loans, notifs, recs, favs, rems] = await Promise.all([
          api('/my/loans'),
          api('/my/notifications'),
          api('/my/recommendations'),
          api('/favorites'),
          api('/my/reminders')
        ]);
        const activeLoans = loans.loans.filter((l) => l.status === 'borrowed');
        const unread = notifs.notifications.filter((n) => !n.read);

        el.innerHTML = `
          <div class="kpi-grid">
            <div class="kpi-card"><b>${activeLoans.length}</b><span>Active Loans</span></div>
            <div class="kpi-card"><b>${favs.books.length}</b><span>Favourites</span></div>
            <div class="kpi-card"><b>${rems.reminders.length}</b><span>Study Reminders</span></div>
            <div class="kpi-card"><b>${unread.length}</b><span>Unread Alerts</span></div>
          </div>

          <div class="form-grid-2">
            <div>
              <h3>Currently Borrowed</h3>
              ${
                activeLoans.length
                  ? activeLoans
                      .map(
                        (l) => `
                  <div class="row">
                    <div class="row-main">
                      <strong>${esc(l.title)}</strong>
                      <span class="row-sub">Due ${formatDate(l.due)} · ${esc(l.building)} ${esc(l.shelf)}</span>
                    </div>
                    <button class="btn sm soft" data-return="${l.id}">Return</button>
                  </div>`
                      )
                      .join('')
                  : '<p class="section-sub">No active loans. Explore the catalog to borrow a book!</p>'
              }
            </div>
            <div>
              <h3>Recommended For You <span class="pill-muted">${esc(recs.basis)}</span></h3>
              ${recs.books
                .slice(0, 5)
                .map(
                  (b) => `
                <div class="row">
                  <div class="row-main">
                    <strong>${esc(b.title)}</strong>
                    <span class="row-sub">${esc(b.author)} · ${esc(b.category)}</span>
                  </div>
                  <button class="btn sm outline" data-open="${b.id}">Open</button>
                </div>`
                )
                .join('')}
            </div>
          </div>
        `;
        el.querySelectorAll('[data-open]').forEach((b) => (b.onclick = () => openBookDetail(b.dataset.open)));
        el.querySelectorAll('[data-return]').forEach((b) => {
          b.onclick = async () => {
            await api(`/my/loans/${b.dataset.return}/return`, { method: 'POST', body: '{}' });
            toast('Book returned');
            await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
            renderWorkspaceTab('overview');
          };
        });
      }

      if (tab === 'loans') {
        const res = await api('/my/loans');
        el.innerHTML =
          `<h3>My Borrowed Books (${res.loans.length})</h3>` +
          (res.loans
            .map(
              (l) => `
            <div class="row">
              <div class="row-main">
                <strong>${esc(l.title)} <span class="row-sub">by ${esc(l.author)}</span></strong>
                <span class="row-sub">Due ${formatDate(l.due)} · Shelf: ${esc(l.building)} · ${esc(l.room)} · ${esc(l.rack)} · ${esc(l.shelf)}</span>
              </div>
              <div class="row-actions">
                ${loanStatusPill(l)}
                ${l.status === 'borrowed' && !l.renewed ? `<button class="btn sm outline" data-renew="${l.id}">↻ Renew +7d</button>` : ''}
                ${l.status === 'borrowed' ? `<button class="btn sm soft" data-return="${l.id}">Return Book</button>` : ''}
                <button class="btn sm outline" data-open="${l.book_id}">Details</button>
              </div>
            </div>`
            )
            .join('') || '<p class="section-sub">You have not borrowed any books yet.</p>');

        el.querySelectorAll('[data-open]').forEach((b) => (b.onclick = () => openBookDetail(b.dataset.open)));
        el.querySelectorAll('[data-renew]').forEach((b) => {
          b.onclick = async () => {
            const out = await api(`/my/loans/${b.dataset.renew}/renew`, { method: 'POST', body: '{}' });
            toast('Loan renewed! New due date: ' + formatDate(out.due));
            renderWorkspaceTab('loans');
          };
        });
        el.querySelectorAll('[data-return]').forEach((b) => {
          b.onclick = async () => {
            await api(`/my/loans/${b.dataset.return}/return`, { method: 'POST', body: '{}' });
            toast('Book returned');
            await Promise.all([loadCatalog(), loadStats(), loadShelfMap()]);
            renderWorkspaceTab('loans');
          };
        });
      }

      if (tab === 'notes') {
        const res = await api('/my/notes');
        el.innerHTML =
          `<h3>My Study Notes &amp; Reading Progress (${res.notes.length})</h3>` +
          (res.notes
            .map((n) => {
              const pct = n.total_pages > 0 && n.page_num > 0 ? Math.min(100, Math.round((n.page_num / n.total_pages) * 100)) : 0;
              return `
            <div class="row">
              <div class="row-main" style="flex:1">
                <strong>${esc(n.title)} ${n.page_num ? `<span class="pill-muted">Page ${n.page_num}${n.total_pages ? ' / ' + n.total_pages + ' (' + pct + '%)' : ''}</span>` : ''}</strong>
                <span class="row-sub">${esc(n.note_text || 'Bookmark saved (no note text)')}</span>
                ${pct > 0 ? `<div class="progress-track" style="max-width:260px"><div class="progress-fill" style="width:${pct}%"></div></div>` : ''}
              </div>
              <button class="btn sm outline" data-open="${n.book_id}">Open Book</button>
            </div>`;
            })
            .join('') || '<p class="section-sub">Open any book and save a page bookmark or study note to see it here.</p>');
        el.querySelectorAll('[data-open]').forEach((b) => (b.onclick = () => openBookDetail(b.dataset.open)));
      }

      if (tab === 'waitlists') {
        const res = await api('/my/reservations');
        el.innerHTML =
          `<h3>My Waitlist Reservations</h3>` +
          (res.reservations
            .map(
              (r) => `
            <div class="row">
              <div class="row-main">
                <strong>${esc(r.title)} <span class="row-sub">by ${esc(r.author)}</span></strong>
                <span class="row-sub">Queue position #${r.position} · ${r.available > 0 ? 'Copy available now!' : 'Waiting for return'}</span>
              </div>
              <div class="row-actions">
                <button class="btn sm outline" data-open="${r.book_id}">Open</button>
                <button class="btn sm danger-soft" data-leave="${r.book_id}">Leave Waitlist</button>
              </div>
            </div>`
            )
            .join('') || '<p class="section-sub">You are not on any book waitlists.</p>');

        el.querySelectorAll('[data-open]').forEach((b) => (b.onclick = () => openBookDetail(b.dataset.open)));
        el.querySelectorAll('[data-leave]').forEach((b) => {
          b.onclick = async () => {
            await api(`/books/${b.dataset.leave}/reserve`, { method: 'DELETE' });
            toast('Removed from waitlist');
            renderWorkspaceTab('waitlists');
          };
        });
      }

      if (tab === 'favourites') {
        const res = await api('/favorites');
        el.innerHTML =
          `<h3>Saved Favourites (${res.books.length})</h3>` +
          (res.books
            .map(
              (b) => `
            <div class="row">
              <div class="row-main">
                <strong>${esc(b.title)}</strong>
                <span class="row-sub">by ${esc(b.author)} · ${esc(b.category)} · ${b.available}/${b.total} available</span>
              </div>
              <div class="row-actions">
                <button class="btn sm outline" data-open="${b.id}">Open</button>
                <button class="btn sm danger-soft" data-unfav="${b.id}">Remove</button>
              </div>
            </div>`
            )
            .join('') || '<p class="section-sub">Tap "♡ Favourite" on any book to save it here.</p>');

        el.querySelectorAll('[data-open]').forEach((b) => (b.onclick = () => openBookDetail(b.dataset.open)));
        el.querySelectorAll('[data-unfav]').forEach((b) => {
          b.onclick = async () => {
            await api(`/books/${b.dataset.unfav}/favorite`, { method: 'POST', body: '{}' });
            toast('Removed from favourites');
            renderWorkspaceTab('favourites');
          };
        });
      }

      if (tab === 'reminders') {
        await loadReminders();
        const perm = 'Notification' in window ? Notification.permission : 'unsupported';
        el.innerHTML = `
          <div style="display:flex;justify-content:space-between;align-items:center;gap:10px;flex-wrap:wrap;margin-bottom:14px">
            <div>
              <h3 style="margin:0">Study Reminders</h3>
              <p class="section-sub">Alerts fire in-app and via browser notifications while this tab is open.</p>
            </div>
            ${
              perm === 'default'
                ? '<button class="btn sm soft" id="enableNotifBtn">Enable Browser Notifications</button>'
                : `<span class="pill-muted">Notifications: ${esc(perm)}</span>`
            }
          </div>
          <form id="remForm" class="form" style="margin-bottom:18px">
            <div class="form-grid-2">
              <label>Study Topic / Reminder<input name="title" required placeholder="e.g. Review Chapter 3 of Clean Code"></label>
              <label>Date &amp; Time<input type="datetime-local" name="at" value="${defaultLocalDateTime(900)}" required></label>
            </div>
            <div><button class="btn primary" type="submit">Schedule Reminder</button></div>
          </form>
          <div id="dashRemindersList"></div>
        `;
        renderReminderRows($('dashRemindersList'), () => renderWorkspaceTab('reminders'));
        if ($('enableNotifBtn')) {
          $('enableNotifBtn').onclick = async () => {
            await Notification.requestPermission();
            renderWorkspaceTab('reminders');
          };
        }
        $('remForm').onsubmit = async (e) => {
          e.preventDefault();
          const d = Object.fromEntries(new FormData(e.target));
          await createReminder(d.title, new Date(d.at).toISOString());
          toast('Active reminder scheduled');
          renderWorkspaceTab('reminders');
        };
      }

      if (tab === 'notifications') {
        const res = await api('/my/notifications');
        el.innerHTML = `
          <div style="display:flex;justify-content:space-between;align-items:center;gap:10px;margin-bottom:12px">
            <h3 style="margin:0">Notifications</h3>
            ${res.notifications.some((n) => !n.read) ? '<button class="btn sm soft" id="markAllRead">Mark all read</button>' : ''}
          </div>
          ${
            res.notifications
              .map(
                (n) => `
            <div class="row">
              <div class="row-main">
                <strong>${n.read ? '' : '● '}${esc(n.title)}</strong>
                <span class="row-sub">${esc(n.message)} · ${formatDateTime(n.created)}</span>
              </div>
              ${n.read ? '<span class="pill-muted">Read</span>' : `<button class="btn sm soft" data-read="${n.id}">Mark read</button>`}
            </div>`
              )
              .join('') || '<p class="section-sub">No notifications yet.</p>'
          }
        `;
        if ($('markAllRead')) {
          $('markAllRead').onclick = async () => {
            await api('/my/notifications/read-all', { method: 'POST', body: '{}' });
            refreshUnreadBadge();
            renderWorkspaceTab('notifications');
          };
        }
        el.querySelectorAll('[data-read]').forEach((b) => {
          b.onclick = async () => {
            await api(`/my/notifications/${b.dataset.read}/read`, { method: 'POST', body: '{}' });
            refreshUnreadBadge();
            renderWorkspaceTab('notifications');
          };
        });
      }

      if (tab === 'recommendations') {
        const res = await api('/my/recommendations');
        el.innerHTML = `
          <h3>Recommended For You <span class="pill-muted">${esc(res.basis)}</span></h3>
          <p class="section-sub" style="margin-bottom:12px">Update your reading interests in Profile to refine these suggestions.</p>
          ${res.books
            .map(
              (b) => `
            <div class="row">
              <div class="row-main">
                <strong>${esc(b.title)} <span class="row-sub">by ${esc(b.author)}</span></strong>
                <span class="row-sub">${esc(b.category)} · ${b.available}/${b.total} available</span>
              </div>
              <button class="btn sm outline" data-open="${b.id}">View Book</button>
            </div>`
            )
            .join('')}
        `;
        el.querySelectorAll('[data-open]').forEach((b) => (b.onclick = () => openBookDetail(b.dataset.open)));
      }

      if (tab === 'profile') {
        const res = await api('/my/profile');
        const p = res.profile;
        el.innerHTML = `
          <h3>Profile &amp; Reading Interests</h3>
          <form id="profileForm" class="form" style="max-width:560px">
            <label>Full Name<input name="name" value="${esc(p.name)}" required></label>
            <label>Email<input value="${esc(p.email)}" disabled></label>
            <label>Student ID<input name="student_id" value="${esc(p.student_id || '')}"></label>
            <label>Interests (comma-separated categories)
              <input name="interests" value="${esc(p.interests || '')}" placeholder="Computer Science, Science, Fiction">
            </label>
            <div><button class="btn primary" type="submit">Save Profile</button></div>
          </form>
        `;
        $('profileForm').onsubmit = async (e) => {
          e.preventDefault();
          const out = await api('/my/profile', {
            method: 'PUT',
            body: JSON.stringify(Object.fromEntries(new FormData(e.target)))
          });
          me = out.user;
          updateNav();
          toast('Profile updated');
        };
      }
    }
  } catch (err) {
    el.innerHTML = `<p class="section-sub">${esc(err.message)}</p>`;
  }
}

// ==================== Active Study Reminders Engine ====================
let remindersCache = [];
let activeAlertTitle = '';

function defaultLocalDateTime(offsetSeconds = 900) {
  const d = new Date(Date.now() + offsetSeconds * 1000);
  const pad = (n) => String(n).padStart(2, '0');
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}T${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

function getGuestReminders() {
  try {
    const raw = localStorage.getItem('bg09_guest_reminders');
    const arr = raw ? JSON.parse(raw) : [];
    return Array.isArray(arr) ? arr : [];
  } catch (_) {
    return [];
  }
}

function saveGuestReminders(list) {
  localStorage.setItem('bg09_guest_reminders', JSON.stringify(list));
}

function formatCountdown(iso, active) {
  if (active === 0) return { text: 'Paused', due: false };
  const diff = new Date(iso).getTime() - Date.now();
  if (Number.isNaN(diff)) return { text: 'Scheduled', due: false };
  if (diff <= 0) return { text: 'Due now', due: true };
  const sec = Math.ceil(diff / 1000);
  if (sec < 60) return { text: `in ${sec}s`, due: false };
  const min = Math.floor(sec / 60);
  if (min < 60) return { text: `in ${min}m ${sec % 60}s`, due: false };
  const hrs = Math.floor(min / 60);
  if (hrs < 24) return { text: `in ${hrs}h ${min % 60}m`, due: false };
  const days = Math.floor(hrs / 24);
  return { text: `in ${days}d`, due: false };
}

function playReminderChime() {
  try {
    const Ctx = window.AudioContext || window.webkitAudioContext;
    if (!Ctx) return;
    const ctx = new Ctx();
    [523.25, 659.25].forEach((freq, i) => {
      const osc = ctx.createOscillator();
      const gain = ctx.createGain();
      osc.type = 'sine';
      osc.frequency.value = freq;
      gain.gain.setValueAtTime(0.08, ctx.currentTime + i * 0.14);
      gain.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + i * 0.14 + 0.25);
      osc.connect(gain);
      gain.connect(ctx.destination);
      osc.start(ctx.currentTime + i * 0.14);
      osc.stop(ctx.currentTime + i * 0.14 + 0.26);
    });
  } catch (_) {}
}

function triggerReminderAlert(title) {
  activeAlertTitle = title;
  $('remAlertTitle').textContent = title;
  $('activeReminderAlert').classList.remove('hide');
  playReminderChime();
  if ('Notification' in window && Notification.permission === 'granted') {
    new Notification('BG09 Study Reminder', { body: title });
  }
  toast('Reminder: ' + title);
}

function updateReminderBadges() {
  const activeCount = remindersCache.filter((r) => r.active !== 0).length;
  $('homeRemCount').textContent = String(remindersCache.length);
  const badge = $('remBadge');
  if (activeCount > 0) {
    badge.textContent = activeCount > 99 ? '99+' : String(activeCount);
    badge.classList.remove('hide');
  } else {
    badge.classList.add('hide');
  }
  $('homeRemModeNote').textContent = me ? `Synced to ${me.name}'s account` : 'Active in browser (sign in to sync across devices)';
}

function renderReminderRows(container, onAfterChange) {
  if (!container) return;
  container.innerHTML =
    remindersCache
      .map((r) => {
        const isActive = r.active !== 0;
        const cd = formatCountdown(r.at, r.active);
        return `
        <div class="rem-row ${isActive ? '' : 'paused'}">
          <div class="row-main">
            <div style="display:flex;align-items:center;gap:8px;flex-wrap:wrap">
              <strong>${esc(r.title)}</strong>
              <span class="rem-countdown ${cd.due ? 'due' : ''}" data-cd-id="${esc(r.id)}">${esc(cd.text)}</span>
            </div>
            <span class="row-sub">${formatDateTime(r.at)} · ${isActive ? 'Active' : 'Paused'}</span>
          </div>
          <div class="row-actions">
            <button type="button" class="btn sm outline" data-test-rem="${esc(r.id)}">Test</button>
            <button type="button" class="btn sm soft" data-tog-rem="${esc(r.id)}">${isActive ? 'Pause' : 'Activate'}</button>
            <button type="button" class="btn sm danger-soft" data-del-rem="${esc(r.id)}">Delete</button>
          </div>
        </div>`;
      })
      .join('') || '<p class="section-sub">No active reminders yet. Schedule one on the left or click a quick preset.</p>';

  container.querySelectorAll('[data-test-rem]').forEach((b) => {
    b.onclick = () => {
      const rem = remindersCache.find((x) => String(x.id) === b.dataset.testRem);
      if (rem) triggerReminderAlert(rem.title);
    };
  });
  container.querySelectorAll('[data-tog-rem]').forEach((b) => {
    b.onclick = async () => {
      await toggleReminder(b.dataset.togRem);
      if (onAfterChange) onAfterChange();
    };
  });
  container.querySelectorAll('[data-del-rem]').forEach((b) => {
    b.onclick = async () => {
      await deleteReminder(b.dataset.delRem);
      if (onAfterChange) onAfterChange();
    };
  });
}

async function loadReminders() {
  if (me) {
    try {
      const res = await api('/my/reminders');
      remindersCache = res.reminders || [];
    } catch (_) {
      remindersCache = [];
    }
  } else {
    remindersCache = getGuestReminders();
  }
  updateReminderBadges();
  renderReminderRows($('homeRemindersList'));
}

async function createReminder(title, isoAt) {
  const clean = String(title || '').trim();
  if (!clean || Number.isNaN(Date.parse(isoAt))) throw new Error('Valid reminder title and time required');
  if (me) {
    await api('/my/reminders', { method: 'POST', body: JSON.stringify({ title: clean, at: isoAt }) });
  } else {
    const list = getGuestReminders();
    list.push({ id: 'g-' + Date.now() + '-' + Math.random().toString(36).slice(2, 6), title: clean, at: isoAt, active: 1 });
    list.sort((a, b) => new Date(a.at) - new Date(b.at));
    saveGuestReminders(list);
  }
  if ('Notification' in window && Notification.permission === 'default') {
    Notification.requestPermission();
  }
  await loadReminders();
}

async function toggleReminder(id) {
  if (me) {
    await api(`/my/reminders/${id}/toggle`, { method: 'POST', body: '{}' });
  } else {
    const list = getGuestReminders().map((r) => (String(r.id) === String(id) ? { ...r, active: r.active === 0 ? 1 : 0 } : r));
    saveGuestReminders(list);
  }
  await loadReminders();
}

async function deleteReminder(id) {
  if (me) {
    await api(`/my/reminders/${id}`, { method: 'DELETE' });
  } else {
    saveGuestReminders(getGuestReminders().filter((r) => String(r.id) !== String(id)));
  }
  sessionStorage.removeItem('reminder-' + id);
  await loadReminders();
}

function updateNotifButtonState() {
  const btn = $('desktopNotifBtn');
  if (!btn) return;
  if (!('Notification' in window)) {
    btn.textContent = 'Browser Alerts Unsupported';
    btn.disabled = true;
  } else if (Notification.permission === 'granted') {
    btn.textContent = 'Desktop Alerts: Enabled';
  } else if (Notification.permission === 'denied') {
    btn.textContent = 'Desktop Alerts: Blocked';
  } else {
    btn.textContent = 'Enable Browser Alerts';
  }
}

$('desktopNotifBtn').onclick = async () => {
  if (!('Notification' in window)) return;
  await Notification.requestPermission();
  updateNotifButtonState();
};

$('headerReminderBtn').onclick = () => {
  showPublicLanding();
  $('reminders-hub').scrollIntoView({ behavior: 'smooth' });
};

$('remDismissBtn').onclick = () => $('activeReminderAlert').classList.add('hide');
$('remSnoozeBtn').onclick = async () => {
  $('activeReminderAlert').classList.add('hide');
  if (activeAlertTitle) {
    await createReminder(activeAlertTitle, new Date(Date.now() + 5 * 60000).toISOString());
    toast('Snoozed for 5 minutes');
  }
};

document.querySelectorAll('[data-preset-sec]').forEach((btn) => {
  btn.onclick = () => {
    const sec = Number(btn.dataset.presetSec) || 60;
    const targetIso = new Date(Date.now() + sec * 1000).toISOString();
    $('homeRemAt').dataset.exactIso = targetIso;
    $('homeRemAt').value = defaultLocalDateTime(sec);
    if (!$('homeRemTitle').value.trim()) {
      $('homeRemTitle').value = sec <= 15 ? 'Quick Study Session Check' : 'Scheduled Study Session';
    }
    toast(`Preset set for +${sec < 60 ? sec + 's' : Math.round(sec / 60) + 'm'}`);
  };
});

$('homeRemAt').oninput = () => {
  delete $('homeRemAt').dataset.exactIso;
};

$('homeReminderForm').onsubmit = async (e) => {
  e.preventDefault();
  try {
    const title = $('homeRemTitle').value.trim();
    const exactIso = $('homeRemAt').dataset.exactIso;
    const iso = exactIso || new Date($('homeRemAt').value).toISOString();
    delete $('homeRemAt').dataset.exactIso;
    await createReminder(title, iso);
    $('homeRemTitle').value = '';
    $('homeRemAt').value = defaultLocalDateTime(900);
    toast('Active reminder scheduled');
  } catch (err) {
    toast(err.message);
  }
};

// Live 1-second reminder ticker & trigger
setInterval(() => {
  const now = Date.now();
  for (const r of remindersCache) {
    const badge = document.querySelector(`[data-cd-id="${r.id}"]`);
    if (badge) {
      const cd = formatCountdown(r.at, r.active);
      badge.textContent = cd.text;
      badge.classList.toggle('due', cd.due);
    }
    if (r.active === 0) continue;
    const t = new Date(r.at).getTime();
    const key = 'reminder-' + r.id + '-' + r.at;
    if (t <= now && t > now - 300000 && !sessionStorage.getItem(key)) {
      sessionStorage.setItem(key, '1');
      triggerReminderAlert(r.title);
    }
  }
}, 1000);

// ==================== Problem #29: Library Book Search (List + Position) ====================
let listSearchMode = 'custom';
let lastMatchedCustomIndex = -1;
const DEFAULT_CUSTOM_LIST = [
  'The Alchemist',
  'Wings of Fire',
  'Atomic Habits',
  'Clean Code',
  'A Brief History of Time'
];

function getCustomList() {
  try {
    const raw = localStorage.getItem('bg09_custom_book_list');
    if (!raw) return [...DEFAULT_CUSTOM_LIST];
    const parsed = JSON.parse(raw);
    return Array.isArray(parsed) ? parsed : [...DEFAULT_CUSTOM_LIST];
  } catch (_) {
    return [...DEFAULT_CUSTOM_LIST];
  }
}

function saveCustomList(list) {
  localStorage.setItem('bg09_custom_book_list', JSON.stringify(list));
}

function renderCustomBookList() {
  const list = getCustomList();
  $('customListCount').textContent = String(list.length);
  $('customBookList').innerHTML =
    list
      .map(
        (title, idx) => `
      <li class="${idx === lastMatchedCustomIndex ? 'matched' : ''}">
        <div>
          <span class="list-pos-badge">#${idx + 1}</span>
          <span>${esc(title)}</span>
        </div>
        <button type="button" class="btn-text" data-rm-list="${idx}" aria-label="Remove ${esc(title)}">Remove</button>
      </li>`
      )
      .join('') || '<li class="section-sub">Your library list is empty. Add book names above or click "Load Main Catalog".</li>';

  $('customBookList').querySelectorAll('[data-rm-list]').forEach((btn) => {
    btn.onclick = () => {
      const next = getCustomList();
      next.splice(Number(btn.dataset.rmList), 1);
      lastMatchedCustomIndex = -1;
      saveCustomList(next);
      renderCustomBookList();
    };
  });
}

function setListSearchMode(mode) {
  listSearchMode = mode;
  $('listModeTabs').querySelectorAll('[data-list-mode]').forEach((btn) => {
    btn.classList.toggle('active', btn.dataset.listMode === mode);
  });
  $('customListPanel').classList.toggle('hide', mode !== 'custom');
  $('searchStepTitle').textContent =
    mode === 'custom'
      ? '2. Search Book Title in Custom List'
      : 'Search Book Title in Main Library Catalog';
  $('listSearchResult').className = 'list-result-box';
  $('listSearchResult').innerHTML =
    '<p class="section-sub">Enter a book title above and click <strong>Search List</strong> to see whether it is available and its exact position in the list.</p>';
}

$('listModeTabs').querySelectorAll('[data-list-mode]').forEach((btn) => {
  btn.onclick = () => setListSearchMode(btn.dataset.listMode);
});

$('addListBookForm').onsubmit = (e) => {
  e.preventDefault();
  const title = $('newListBookInput').value.trim();
  if (!title) return;
  const list = getCustomList();
  if (list.some((x) => x.toLowerCase() === title.toLowerCase())) {
    toast('This book is already in the list');
    return;
  }
  list.push(title);
  saveCustomList(list);
  $('newListBookInput').value = '';
  lastMatchedCustomIndex = -1;
  renderCustomBookList();
  toast(`Added "${title}" at position #${list.length}`);
};

$('bulkListForm').onsubmit = (e) => {
  e.preventDefault();
  const raw = $('bulkListInput').value;
  const entries = raw
    .split(/[\n,]+/)
    .map((s) => s.trim())
    .filter(Boolean);
  if (!entries.length) {
    toast('Enter at least one book name');
    return;
  }
  const unique = [];
  for (const t of entries) {
    if (!unique.some((u) => u.toLowerCase() === t.toLowerCase())) unique.push(t);
  }
  saveCustomList(unique);
  lastMatchedCustomIndex = -1;
  renderCustomBookList();
  toast(`Accepted ${unique.length} books into library list`);
};

$('loadCatalogToListBtn').onclick = async () => {
  try {
    const res = await api('/books');
    const titles = res.books.map((b) => b.title);
    saveCustomList(titles);
    lastMatchedCustomIndex = -1;
    renderCustomBookList();
    toast(`Loaded ${titles.length} books from catalog`);
  } catch (err) {
    toast(err.message);
  }
};

$('clearCustomListBtn').onclick = () => {
  saveCustomList([]);
  lastMatchedCustomIndex = -1;
  renderCustomBookList();
  $('listSearchResult').className = 'list-result-box';
  $('listSearchResult').innerHTML = '<p class="section-sub">Library list cleared. Add book names to begin searching.</p>';
};

$('listTitleSearchForm').onsubmit = async (e) => {
  e.preventDefault();
  const query = $('listSearchTitleInput').value.trim();
  if (!query) return;
  const box = $('listSearchResult');

  if (listSearchMode === 'custom') {
    const list = getCustomList();
    const qLower = query.toLowerCase();
    let idx = list.findIndex((t) => t.toLowerCase() === qLower);
    if (idx < 0) idx = list.findIndex((t) => t.toLowerCase().includes(qLower));
    lastMatchedCustomIndex = idx;
    renderCustomBookList();

    if (idx >= 0) {
      box.className = 'list-result-box found';
      box.innerHTML = `
        <span class="status-pill status-ok">AVAILABLE IN LIBRARY LIST</span>
        <h3 style="margin:10px 0 4px;font-family:Manrope,sans-serif">${esc(list[idx])}</h3>
        <div class="list-result-metrics">
          <div class="list-metric"><small>AVAILABILITY</small><strong>Available</strong></div>
          <div class="list-metric"><small>POSITION IN LIST</small><strong>#${idx + 1} of ${list.length}</strong></div>
        </div>
      `;
    } else {
      box.className = 'list-result-box missing';
      box.innerHTML = `
        <span class="status-pill status-out">NOT AVAILABLE</span>
        <h3 style="margin:10px 0 4px;font-family:Manrope,sans-serif">"${esc(query)}" not found</h3>
        <p class="section-sub" style="margin:0">Searched ${list.length} book(s) in your custom library list. Position: Not in list.</p>
      `;
    }
  } else {
    try {
      const res = await api('/list-search?title=' + encodeURIComponent(query));
      if (res.found && res.book) {
        const b = res.book;
        box.className = 'list-result-box found';
        box.innerHTML = `
          <span class="status-pill ${res.available ? 'status-ok' : 'status-low'}">${
          res.available ? 'AVAILABLE' : 'IN LIST · 0 COPIES FREE'
        }</span>
          <h3 style="margin:10px 0 4px;font-family:Manrope,sans-serif">${esc(b.title)}</h3>
          <p class="section-sub" style="margin:0">by ${esc(b.author)} · ${esc(b.building || '')} ${esc(b.room || '')} ${esc(b.shelf || '')}</p>
          <div class="list-result-metrics">
            <div class="list-metric"><small>AVAILABILITY</small><strong>${res.available ? `Available (${b.available}/${b.total})` : 'Checked out (0/' + b.total + ')'}</strong></div>
            <div class="list-metric"><small>POSITION IN LIST</small><strong>#${res.position} of ${res.total_in_list}</strong></div>
          </div>
          <div style="margin-top:12px"><button type="button" class="btn sm outline" id="openListFoundBook">Open Book Details</button></div>
        `;
        $('openListFoundBook').onclick = () => openBookDetail(b.id);
      } else {
        box.className = 'list-result-box missing';
        box.innerHTML = `
          <span class="status-pill status-out">NOT AVAILABLE</span>
          <h3 style="margin:10px 0 4px;font-family:Manrope,sans-serif">"${esc(query)}" not found</h3>
          <p class="section-sub" style="margin:0">Searched ${res.total_in_list} book(s) in the main library catalog. Position: Not in list.</p>
        `;
      }
    } catch (err) {
      toast(err.message);
    }
  }
};

// ==================== Focus Pomodoro Study Timer & Reading Tracker ====================
let pomoTotalSeconds = 25 * 60;
let pomoRemainingSeconds = 25 * 60;
let pomoMode = 'focus';
let pomoInterval = null;

function formatClock(sec) {
  const s = Math.max(0, Math.floor(sec));
  const m = Math.floor(s / 60);
  const r = s % 60;
  return `${String(m).padStart(2, '0')}:${String(r).padStart(2, '0')}`;
}

function updatePomoDisplay() {
  $('pomoClock').textContent = formatClock(pomoRemainingSeconds);
}

async function loadStudyStats() {
  if (me) {
    try {
      const s = await api('/my/study-stats');
      $('pomoTotalMins').textContent = `${s.total_minutes} min`;
      $('pomoTotalSess').textContent = String(s.total_sessions);
      return;
    } catch (_) {}
  }
  try {
    const arr = JSON.parse(localStorage.getItem('bg09_guest_study') || '[]');
    const mins = arr.reduce((n, x) => n + (Number(x.minutes) || 0), 0);
    $('pomoTotalMins').textContent = `${mins} min`;
    $('pomoTotalSess').textContent = String(arr.length);
  } catch (_) {}
}

async function logStudySession(customMinutes) {
  const mins = Math.max(1, Number(customMinutes) || Math.round(pomoTotalSeconds / 60) || 1);
  const sel = $('pomoBookSelect');
  const bookId = Number(sel?.value || 0);
  const bookTitle = bookId > 0 ? sel.options[sel.selectedIndex]?.text || 'Book Study' : 'General Study Session';
  if (me) {
    await api('/my/study-sessions', {
      method: 'POST',
      body: JSON.stringify({ book_id: bookId, book_title: bookTitle, minutes: mins, mode: pomoMode })
    });
  } else {
    const arr = JSON.parse(localStorage.getItem('bg09_guest_study') || '[]');
    arr.push({ book_id: bookId, book_title: bookTitle, minutes: mins, mode: pomoMode, created: new Date().toISOString() });
    localStorage.setItem('bg09_guest_study', JSON.stringify(arr));
  }
  await loadStudyStats();
  toast(`Logged ${mins} min study session`);
}

$('pomoModeChips').querySelectorAll('button').forEach((btn) => {
  btn.onclick = () => {
    clearInterval(pomoInterval);
    pomoInterval = null;
    $('pomoStartBtn').disabled = false;
    $('pomoPauseBtn').disabled = true;
    $('pomoModeChips').querySelectorAll('button').forEach((b) => b.classList.remove('active'));
    btn.classList.add('active');
    pomoMode = btn.dataset.pomoMode || 'focus';
    pomoTotalSeconds = btn.dataset.pomoSec ? Number(btn.dataset.pomoSec) : Number(btn.dataset.pomoMin) * 60;
    pomoRemainingSeconds = pomoTotalSeconds;
    $('pomoStatusText').textContent = `Ready (${pomoMode.replace('_', ' ')})`;
    updatePomoDisplay();
  };
});

$('pomoStartBtn').onclick = () => {
  if (pomoInterval) return;
  $('pomoStartBtn').disabled = true;
  $('pomoPauseBtn').disabled = false;
  $('pomoStatusText').textContent = 'Timer running...';
  pomoInterval = setInterval(async () => {
    pomoRemainingSeconds--;
    updatePomoDisplay();
    if (pomoRemainingSeconds <= 0) {
      clearInterval(pomoInterval);
      pomoInterval = null;
      $('pomoStartBtn').disabled = false;
      $('pomoPauseBtn').disabled = true;
      $('pomoStatusText').textContent = 'Session completed!';
      triggerReminderAlert(`Focus session complete (${pomoMode})`);
      await logStudySession(Math.max(1, Math.round(pomoTotalSeconds / 60)));
      pomoRemainingSeconds = pomoTotalSeconds;
      updatePomoDisplay();
    }
  }, 1000);
};

$('pomoPauseBtn').onclick = () => {
  clearInterval(pomoInterval);
  pomoInterval = null;
  $('pomoStartBtn').disabled = false;
  $('pomoPauseBtn').disabled = true;
  $('pomoStatusText').textContent = 'Paused';
};

$('pomoResetBtn').onclick = () => {
  clearInterval(pomoInterval);
  pomoInterval = null;
  pomoRemainingSeconds = pomoTotalSeconds;
  $('pomoStartBtn').disabled = false;
  $('pomoPauseBtn').disabled = true;
  $('pomoStatusText').textContent = 'Ready to focus';
  updatePomoDisplay();
};

$('pomoLogBtn').onclick = () => logStudySession(Math.max(1, Math.round(pomoTotalSeconds / 60)));

// ==================== Community Book Requests ====================
async function loadRequests() {
  try {
    const res = await api('/requests');
    $('reqCount').textContent = String(res.requests.length);
    $('requestsList').innerHTML =
      res.requests
        .map(
          (r) => `
        <div class="row">
          <div class="row-main">
            <strong>${esc(r.title)} ${r.author ? `<span class="row-sub">by ${esc(r.author)}</span>` : ''}</strong>
            <span class="row-sub">${esc(r.category)} · Requested by ${esc(r.requested_by)}</span>
          </div>
          <button type="button" class="btn sm soft" data-upvote="${r.id}">▲ ${r.votes}</button>
        </div>`
        )
        .join('') || '<p class="section-sub">No book requests yet. Submit the first one!</p>';

    $('requestsList').querySelectorAll('[data-upvote]').forEach((btn) => {
      btn.onclick = async () => {
        await api(`/requests/${btn.dataset.upvote}/upvote`, { method: 'POST', body: '{}' });
        loadRequests();
      };
    });
  } catch (_) {}
}

$('requestBookForm').onsubmit = async (e) => {
  e.preventDefault();
  try {
    const data = Object.fromEntries(new FormData(e.target));
    await api('/requests', { method: 'POST', body: JSON.stringify(data) });
    e.target.reset();
    toast('Book request submitted!');
    loadRequests();
  } catch (err) {
    toast(err.message);
  }
};

// ==================== Separate Digital Reading Room (Read & Download PDFs) ====================
function renderDigitalLibrary() {
  const container = $('digitalBooks');
  if (!container) return;
  const pdfBooks = allBooksCache.filter((b) => b.pdf_available && b.pdf_authorized);
  const selCat = $('digitalCategory').value;
  const q = $('digitalQuery').value.trim().toLowerCase();

  const cats = [...new Set(pdfBooks.map((b) => b.category).filter(Boolean))].sort();
  $('digitalCategory').innerHTML =
    '<option value="">All PDF categories</option>' +
    cats.map((c) => `<option value="${esc(c)}" ${c === selCat ? 'selected' : ''}>${esc(c)}</option>`).join('');

  const filtered = pdfBooks.filter((b) => {
    if (selCat && b.category !== selCat) return false;
    if (q && !b.title.toLowerCase().includes(q) && !b.author.toLowerCase().includes(q) && !b.category.toLowerCase().includes(q)) {
      return false;
    }
    return true;
  });

  $('digitalCount').textContent = `${filtered.length} of ${pdfBooks.length} PDF books`;

  container.innerHTML =
    filtered
      .map(
        (b) => `
      <article class="book-card" data-dig-id="${b.id}">
        ${renderCover(b, 'cover')}
        <div class="book-meta">
          <div class="book-top">
            <span class="cat-tag">${esc(b.category)}</span>
            <span class="pdf-pill">PDF Ready</span>
          </div>
          <h3>${esc(b.title)}</h3>
          <p class="book-author">by ${esc(b.author)}${b.pages ? ` · ${b.pages} pages` : ''}</p>
          <div class="book-loc">⌖ ${esc(b.building || 'Main Library')} · ${esc(b.room || 'General')} · ${esc(b.shelf || 'Shelf')}</div>
          <div class="card-actions">
            <button type="button" class="btn sm soft" data-dig-read="${b.id}">📖 Read Online</button>
            <a class="btn sm primary" href="/api/books/${b.id}/pdf" data-dig-dl="${b.id}">⬇ Download PDF</a>
            <button type="button" class="btn sm outline" data-dig-info="${b.id}">⌖ Details</button>
          </div>
        </div>
      </article>
    `
      )
      .join('') ||
    `<div class="empty-state">
      <strong>No matching digital PDF books found.</strong>
      <p>Try clearing your filter or upload a new book PDF above.</p>
    </div>`;

  container.querySelectorAll('[data-dig-read]').forEach((btn) => {
    btn.onclick = (e) => {
      e.stopPropagation();
      const book = pdfBooks.find((x) => String(x.id) === btn.dataset.digRead);
      if (book) {
        recordRecentBook(book);
        openPdfReader(book);
      }
    };
  });
  container.querySelectorAll('[data-dig-dl]').forEach((a) => {
    a.onclick = (e) => e.stopPropagation();
  });
  container.querySelectorAll('[data-dig-info]').forEach((btn) => {
    btn.onclick = (e) => {
      e.stopPropagation();
      openBookDetail(btn.dataset.digInfo);
    };
  });
  container.querySelectorAll('[data-dig-id]').forEach((card) => {
    card.onclick = () => {
      const book = pdfBooks.find((x) => String(x.id) === card.dataset.digId);
      if (book) {
        recordRecentBook(book);
        openPdfReader(book);
      }
    };
  });
}

$('digitalQuery').oninput = renderDigitalLibrary;
$('digitalCategory').onchange = renderDigitalLibrary;
$('digitalAddPdfBtn').onclick = openAddBookModal;

// ==================== Knowledge Hub AI Library Assistant ====================
function resetAiChat() {
  $('aiMessages').innerHTML = `
    <div class="ai-msg bot">
      Hello! I am <strong>Knowledge Hub AI</strong>, your library assistant. Ask me to locate any book's physical shelf, find downloadable PDFs, recommend titles, or check your loans &amp; library stats.
    </div>
  `;
}

function toggleAiPanel(forceOpen) {
  const panel = $('aiPanel');
  const shouldOpen = forceOpen !== undefined ? forceOpen : panel.classList.contains('hide');
  panel.classList.toggle('hide', !shouldOpen);
  if (shouldOpen) {
    if (!$('aiMessages').children.length) resetAiChat();
    $('aiInput').focus();
  }
}

$('aiToggleBtn').onclick = () => toggleAiPanel();
$('headerAiBtn').onclick = () => toggleAiPanel(true);
$('aiCloseBtn').onclick = () => toggleAiPanel(false);
$('aiClearBtn').onclick = resetAiChat;

function appendAiBotReply(res) {
  const wrap = document.createElement('div');
  wrap.className = 'ai-msg bot';
  const booksHtml = (res.books || [])
    .map((b, i) => {
      const pos = res.positions?.[i] ? `#${res.positions[i]} · ` : '';
      return `
      <div class="ai-book-hit">
        <strong>${pos}${esc(b.title)}</strong>
        <span class="row-sub">by ${esc(b.author)} · ${b.available}/${b.total} available</span>
        <span class="row-sub">⌖ ${esc(b.building || 'Library')} · Fl ${esc(b.floor || '1')} · ${esc(b.room || '')} · ${esc(b.shelf || '')}</span>
        <div class="row-actions" style="margin-top:4px">
          <button type="button" class="btn sm outline" data-ai-open="${b.id}">Open</button>
          ${
            b.pdf_available && b.pdf_authorized
              ? `<button type="button" class="btn sm soft" data-ai-read="${b.id}">📖 Read</button>
                 <a class="btn sm primary" href="/api/books/${b.id}/pdf">⬇ PDF</a>`
              : ''
          }
        </div>
      </div>`;
    })
    .join('');

  wrap.innerHTML = `<div>${esc(res.reply)}</div>${booksHtml}`;
  wrap.querySelectorAll('[data-ai-open]').forEach((btn) => {
    btn.onclick = () => openBookDetail(btn.dataset.aiOpen);
  });
  wrap.querySelectorAll('[data-ai-read]').forEach((btn) => {
    btn.onclick = () => {
      const book = (res.books || []).find((x) => String(x.id) === btn.dataset.aiRead);
      if (book) openPdfReader(book);
    };
  });
  $('aiMessages').appendChild(wrap);
  $('aiMessages').scrollTop = $('aiMessages').scrollHeight;
}

async function sendAiMessage(text) {
  const msg = String(text || '').trim();
  if (!msg) return;
  if (!$('aiMessages').children.length) resetAiChat();

  const userBubble = document.createElement('div');
  userBubble.className = 'ai-msg user';
  userBubble.textContent = msg;
  $('aiMessages').appendChild(userBubble);
  $('aiMessages').scrollTop = $('aiMessages').scrollHeight;

  try {
    const res = await api('/assistant', { method: 'POST', body: JSON.stringify({ message: msg }) });
    appendAiBotReply(res);
  } catch (err) {
    appendAiBotReply({ reply: 'Sorry, I encountered an error: ' + err.message, books: [] });
  }
}

$('aiForm').onsubmit = (e) => {
  e.preventDefault();
  const val = $('aiInput').value.trim();
  if (!val) return;
  $('aiInput').value = '';
  sendAiMessage(val);
};

$('aiPromptChips').querySelectorAll('[data-ai-prompt]').forEach((chip) => {
  chip.onclick = () => sendAiMessage(chip.dataset.aiPrompt);
});

// ==================== Book Reviews & Rating Graph Analytics ====================
function renderRatingGraphHtml(avg, total, breakdown) {
  const bd = breakdown || { 5: 0, 4: 0, 3: 0, 2: 0, 1: 0 };
  const safeTotal = Number(total) || 0;
  const score = Number(avg || 0).toFixed(1);
  const starsInt = Math.round(Number(avg || 0));
  const bars = [5, 4, 3, 2, 1]
    .map((star) => {
      const count = Number(bd[star] ?? bd[String(star)] ?? 0);
      const pct = safeTotal > 0 ? Math.round((count / safeTotal) * 100) : 0;
      return `
        <div class="rating-bar-row">
          <span>${star} ★</span>
          <div class="rating-bar-track"><div class="rating-bar-fill" style="width:${pct}%"></div></div>
          <span style="text-align:right;color:var(--muted)">${count} (${pct}%)</span>
        </div>
      `;
    })
    .join('');

  return `
    <div class="rating-summary-box">
      <div class="rating-big-score">
        <b>${safeTotal > 0 ? score : '—'}</b>
        <span>${'★'.repeat(starsInt)}${'☆'.repeat(Math.max(0, 5 - starsInt))}</span>
        <small>${safeTotal} ${safeTotal === 1 ? 'review' : 'reviews'}</small>
      </div>
      <div class="rating-bars">${bars}</div>
    </div>
  `;
}

async function loadReviewsSummary() {
  try {
    const selectedId = $('reviewBookSelect').value;
    const sum = await api('/reviews/summary');

    if (!selectedId) {
      $('revGraphTitle').textContent = 'Overall Library Rating Distribution';
      $('overallReviewGraph').innerHTML = renderRatingGraphHtml(sum.overall_avg, sum.total_reviews, sum.breakdown);
      $('selectedBookReviewsWrap').classList.add('hide');
    } else {
      const detail = await api('/books/' + selectedId);
      const b = detail.book;
      $('revGraphTitle').textContent = `Rating Graph: ${b.title}`;
      $('overallReviewGraph').innerHTML = renderRatingGraphHtml(b.avg_rating, detail.reviews.length, detail.rating_breakdown);
      const wrap = $('selectedBookReviewsWrap');
      wrap.classList.remove('hide');
      wrap.innerHTML = `
        <div class="list-panel-head">
          <strong>Reader Reviews for "${esc(b.title)}" (${detail.reviews.length})</strong>
          <button type="button" class="btn sm primary" id="openSelectedRevBook">Write / Update Review</button>
        </div>
        ${
          detail.reviews.length
            ? detail.reviews
                .map(
                  (r) => `
              <div class="review-card">
                <div style="display:flex;justify-content:space-between;align-items:center">
                  <strong style="font-size:13px">${esc(r.name)}</strong>
                  <span class="rating-pill">${'★'.repeat(r.rating)}${'☆'.repeat(5 - r.rating)}</span>
                </div>
                ${r.body ? `<p style="font-size:13px;color:var(--muted);margin:5px 0 0">${esc(r.body)}</p>` : ''}
              </div>
            `
                )
                .join('')
            : '<p class="section-sub">No reviews for this book yet. Click "Write / Update Review" to add the first one!</p>'
        }
      `;
      $('openSelectedRevBook').onclick = () => openBookDetail(b.id);
    }

    $('topReviewedChart').innerHTML =
      sum.top_books
        .map((b) => {
          const pct = Math.min(100, Math.round((Number(b.avg_rating || 0) / 5) * 100));
          return `
          <div class="top-book-bar-row" data-top-book="${b.id}">
            <div class="top-book-bar-head">
              <strong>${esc(b.title)}</strong>
              <span class="rating-pill">★ ${Number(b.avg_rating).toFixed(1)} (${b.review_count})</span>
            </div>
            <div class="rating-bar-track"><div class="rating-bar-fill" style="width:${pct}%"></div></div>
          </div>
        `;
        })
        .join('') || '<p class="section-sub">No reviews submitted yet.</p>';

    $('topReviewedChart').querySelectorAll('[data-top-book]').forEach((row) => {
      row.onclick = () => {
        $('reviewBookSelect').value = row.dataset.topBook;
        loadReviewsSummary();
      };
    });
  } catch (_) {}
}

$('reviewBookSelect').onchange = loadReviewsSummary;

async function init() {
  renderCustomBookList();
  renderRecentBar();
  $('homeRemAt').value = defaultLocalDateTime(900);
  updateNotifButtonState();
  updatePomoDisplay();
  const meRes = await api('/me');
  me = meRes.user;
  updateNav();
  await Promise.all([loadStats(), loadCatalog(), loadShelfMap(), loadReminders(), loadStudyStats(), loadRequests(), loadReviewsSummary()]);
  const deepBook = new URLSearchParams(location.search).get('book');
  if (deepBook) openBookDetail(deepBook);
}

init().catch((err) => toast(err.message));
