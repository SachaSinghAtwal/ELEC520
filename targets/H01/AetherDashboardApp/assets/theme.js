// Run before the stylesheets so a saved preference applies on the first paint.
(() => {
  const key = 'aether.theme';
  const system = matchMedia('(prefers-color-scheme: dark)');
  const root = document.documentElement;
  const valid = value => value === 'dark' || value === 'light' ? value : 'system';
  let choice = 'system';
  try { choice = valid(localStorage.getItem(key)); } catch { /* Session only. */ }

  function apply() {
    const dark = choice === 'system' ? system.matches : choice === 'dark';
    root.dataset.theme = dark ? 'dark' : 'light';
    document.querySelector('meta[name="theme-color"]').content = dark ? '#171917' : '#F5F2E9';
    const button = document.getElementById('theme-toggle');
    if (!button) return;
    button.setAttribute('aria-pressed', String(dark));
    button.title = dark ? 'Switch to light mode' : 'Switch to dark mode';
    document.getElementById('theme-choice').value = choice;
  }

  function select(value) {
    choice = valid(value);
    apply();
    try { localStorage.setItem(key, choice); } catch { /* Session only. */ }
  }

  apply();
  system.addEventListener('change', apply);
  window.addEventListener('storage', event => {
    if (event.key !== key && event.key !== null) return;
    choice = valid(event.newValue);
    apply();
  });
  document.addEventListener('DOMContentLoaded', () => {
    apply();
    document.getElementById('theme-toggle').onclick = () =>
      select(root.dataset.theme === 'dark' ? 'light' : 'dark');
    document.getElementById('theme-choice').onchange = event => select(event.target.value);
  });
})();
