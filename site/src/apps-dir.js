// Progressive enhancement for the /apps/ directory filter bar and homepage highlight tabs.
// No inline scripts or styles (strict CSP).

// ---- /apps/ directory filter
const dir = document.querySelector('[data-apps-dir]');
if (dir) {
  const cards = [...dir.querySelectorAll('[data-app-card]')];
  const kindBtns = [...dir.querySelectorAll('[data-filter-kind]')];
  const catBtns = [...dir.querySelectorAll('[data-filter-cat]')];
  const search = dir.querySelector('[data-app-search]');
  const countEl = dir.querySelector('[data-dir-count]');
  const emptyEl = dir.querySelector('[data-dir-empty]');
  let kind = 'all', cat = 'all', q = '';

  const apply = () => {
    const needle = q.trim().toLowerCase();
    let shown = 0;
    for (const c of cards) {
      const okKind = kind === 'all' || (kind === 'ai' ? c.dataset.ai === 'true' : c.dataset.kind === kind);
      const okCat = cat === 'all' || c.dataset.category === cat;
      const okQ = !needle || (c.dataset.search || '').includes(needle);
      const show = okKind && okCat && okQ;
      c.hidden = !show;
      if (show) shown++;
    }
    if (countEl) countEl.textContent = `Showing ${shown} of ${cards.length} apps`;
    if (emptyEl) emptyEl.hidden = shown > 0;
  };

  for (const b of kindBtns) b.addEventListener('click', () => {
    kind = b.dataset.filterKind;
    for (const x of kindBtns) x.setAttribute('aria-pressed', x === b ? 'true' : 'false');
    apply();
  });
  for (const b of catBtns) b.addEventListener('click', () => {
    cat = b.dataset.filterCat;
    for (const x of catBtns) x.setAttribute('aria-pressed', x === b ? 'true' : 'false');
    apply();
  });
  if (search) search.addEventListener('input', () => { q = search.value; apply(); });
}

// ---- Homepage highlight tabs
const hl = document.querySelector('[data-hl-box]');
if (hl) {
  const tabs = [...hl.querySelectorAll('[data-hl-tab]')];
  const panels = [...hl.querySelectorAll('[data-hl-panel]')];
  const pick = (id) => {
    for (const t of tabs) {
      const on = t.dataset.hlTab === id;
      t.setAttribute('aria-selected', on ? 'true' : 'false');
      t.tabIndex = on ? 0 : -1;
    }
    for (const p of panels) p.hidden = p.dataset.hlPanel !== id;
  };
  for (const t of tabs) t.addEventListener('click', () => pick(t.dataset.hlTab));
}
