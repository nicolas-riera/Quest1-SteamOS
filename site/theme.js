// The viewer's choice of dark or light, set before the page is drawn. Without one, the system's (as in the app).
try {
  var chosen = localStorage.getItem('q1-theme');
  if (chosen === 'dark' || chosen === 'light') document.documentElement.dataset.theme = chosen;
} catch (e) { /* private window: the system's */ }
document.documentElement.classList.add('js');
