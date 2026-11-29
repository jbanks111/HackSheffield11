const menuButton = document.querySelector('.menu-toggle');
const menu = document.querySelector('#site-nav');

menuButton?.addEventListener('click', () => {
  const isOpen = menuButton.getAttribute('aria-expanded') === 'true';
  menuButton.setAttribute('aria-expanded', String(!isOpen));
  menu?.classList.toggle('open', !isOpen);
  menuButton.querySelector('span').textContent = isOpen ? '+' : '×';
});

menu?.querySelectorAll('a').forEach((link) => {
  link.addEventListener('click', () => {
    menu.classList.remove('open');
    menuButton?.setAttribute('aria-expanded', 'false');
    const icon = menuButton?.querySelector('span');
    if (icon) icon.textContent = '+';
  });
});

const terminal = document.querySelector('#terminal-text');
const messages = ['incident dates: aug 21—31, 1992', 'location: boundary county, idaho', 'history is more than a headline'];
let messageIndex = 0;
if (terminal && !window.matchMedia('(prefers-reduced-motion: reduce)').matches) {
  window.setInterval(() => {
    messageIndex = (messageIndex + 1) % messages.length;
    terminal.textContent = messages[messageIndex];
  }, 3200);
}

document.querySelector('#year').textContent = new Date().getFullYear();
