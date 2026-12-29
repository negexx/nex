const q = document.getElementById('q'), hits = document.getElementById('hits');
const side = document.getElementById('side'), menu = document.getElementById('menu');
let selected = 0;

function show() {
  const text = q.value.trim().toLowerCase();
  hits.hidden = !text;
  if (!text) return;
  // Exact name first, then a name that starts with the text, then anything that contains it.
  const rank = ([name, owner]) => {
    const n = name.toLowerCase();
    if (n === text) return 0;
    if (n.startsWith(text)) return 1;
    return n.includes(text) ? 2 : (owner + '.' + name).toLowerCase().includes(text) ? 3 : 9;
  };
  const found = INDEX.map(e => [rank(e), e]).filter(r => r[0] < 9).sort((a, b) => a[0] - b[0]).slice(0, 40);
  hits.replaceChildren(...found.map(([, [name, owner, url]], i) => {
    const li = document.createElement('li'), a = document.createElement('a'), where = document.createElement('span');
    a.href = url;
    a.textContent = name;
    where.textContent = owner;
    a.append(where);
    a.setAttribute('aria-selected', i === 0);
    li.append(a);
    return li;
  }));
  if (!found.length) {
    const li = document.createElement('li');
    li.className = 'none';
    li.textContent = 'No type or method has that name.';
    hits.append(li);
  }
  selected = 0;
}

function close() { q.value = ''; hits.hidden = true; }

q.addEventListener('input', show);
q.addEventListener('keydown', e => {
  const links = hits.querySelectorAll('a');
  if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
    e.preventDefault();
    if (!links.length) return;
    links[selected].setAttribute('aria-selected', false);
    selected = (selected + (e.key === 'ArrowDown' ? 1 : links.length - 1)) % links.length;
    links[selected].setAttribute('aria-selected', true);
    links[selected].scrollIntoView({ block: 'nearest' });
  } else if (e.key === 'Enter' && links.length) {
    links[selected].click();
  } else if (e.key === 'Escape') {
    close();
    q.blur();
  }
});
hits.addEventListener('click', e => { if (e.target.closest('a')) close(); });
document.addEventListener('click', e => { if (!e.target.closest('.search')) hits.hidden = true; });
document.addEventListener('keydown', e => {
  if (e.key === '/' && document.activeElement !== q) { e.preventDefault(); q.focus(); }
});

menu.addEventListener('click', () => menu.setAttribute('aria-expanded', side.classList.toggle('open')));

document.querySelectorAll('.copy').forEach(b => b.addEventListener('click', async () => {
  try {
    await navigator.clipboard.writeText(b.closest('figure').querySelector('pre code').textContent);
    b.textContent = 'Copied';
  } catch {
    b.textContent = 'Copy failed';
  }
  setTimeout(() => { b.textContent = 'Copy'; }, 1500);
}));

// Mark the section being read in the right-hand list.
const links = new Map([...document.querySelectorAll('.toc a')].map(a => [a.hash.slice(1), a]));
if (links.size) {
  const seen = new IntersectionObserver(entries => entries.forEach(e => {
    if (!e.isIntersecting) return;
    links.forEach(a => a.removeAttribute('aria-current'));
    const a = links.get(e.target.id);
    a.setAttribute('aria-current', 'location');
    a.scrollIntoView({ block: 'nearest' });
  }), { rootMargin: '-80px 0px -70% 0px' });
  links.forEach((_, id) => { const t = document.getElementById(id); if (t) seen.observe(t); });
}
