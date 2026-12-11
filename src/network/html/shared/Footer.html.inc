<dialog id="webMessageDialog" class="web-dialog" aria-labelledby="webDialogTitle" aria-describedby="webDialogMessage">
  <form method="dialog">
    <h2 id="webDialogTitle"></h2>
    <p id="webDialogMessage"></p>
    <div class="web-dialog-actions">
      <button id="webDialogCancel" value="cancel">Cancel</button>
      <button id="webDialogConfirm" value="confirm">OK</button>
    </div>
  </form>
</dialog>
<div id="webToast" class="toast" role="status" aria-live="polite"></div>
<script>
const webMessageDialog = document.getElementById('webMessageDialog');
const webDialogTitle = document.getElementById('webDialogTitle');
const webDialogMessage = document.getElementById('webDialogMessage');
const webDialogCancel = document.getElementById('webDialogCancel');
const webDialogConfirm = document.getElementById('webDialogConfirm');
let webDialogQueue = Promise.resolve();

function showWebDialog(title, message, confirm) {
  const result = webDialogQueue.then(() => new Promise(resolve => {
    webDialogTitle.textContent = title;
    webDialogMessage.textContent = String(message);
    webDialogCancel.hidden = !confirm;
    webDialogConfirm.textContent = confirm ? 'Confirm' : 'OK';
    webDialogConfirm.inert = confirm && !cfLink.ok;  // offline: a question can only be cancelled
    webMessageDialog.returnValue = '';
    webMessageDialog.addEventListener('close', () => {
      resolve(webMessageDialog.returnValue === 'confirm');
    }, { once: true });
    webMessageDialog.showModal();
  }));
  webDialogQueue = result.then(() => undefined, () => undefined);
  return result;
}

function showWebAlert(message) {
  return showWebDialog('Notice', message, false).then(() => undefined);
}

function showWebConfirm(message) {
  return showWebDialog('Confirm action', message, true);
}

const webToast = document.getElementById('webToast');
let webToastTimeout;

function showWebToast(message, isError) {
  clearTimeout(webToastTimeout);
  webToast.textContent = message;
  webToast.className = 'toast' + (isError ? ' error' : '');
  webToast.style.display = 'block';
  webToastTimeout = setTimeout(() => { webToast.style.display = 'none'; }, 4000);
}

// A locked or expired session answers 401: go to the code page, which returns here afterwards.
const cfFetch = window.fetch;
window.fetch = function() {
  return cfFetch.apply(this, arguments).then(function(r) {
    if (r.status === 401 && location.pathname !== '/lock') {
      location.href = '/lock?next=' + encodeURIComponent(location.pathname + location.search);
    }
    return r;
  });
};

// Icon and row helpers shared by the pages.
function cfIcon(name, size) {
  return '<svg class="tx-ico" width="' + (size || 20) + '" height="' + (size || 20) + '"><use href="/assets/icons.svg#' + name + '"></use></svg>';
}
function cfEsc(s) {
  return String(s).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;').replaceAll("'", '&#039;');
}
function cfSize(bytes) {
  if (!bytes) return '0 B';
  const u = ['B', 'KB', 'MB', 'GB', 'TB'];
  const i = Math.min(u.length - 1, Math.floor(Math.log(bytes) / Math.log(1024)));
  const v = bytes / Math.pow(1024, i);
  return (i < 2 ? Math.round(v) : Math.round(v * 10) / 10) + ' ' + u[i];
}

// 6p: the link to the reader. /api/status (already there, cheap: no card access) is asked every 10 s, every 5 s while
// it does not answer, with 3 s to answer. Two misses in a row: the tag that says "Connected" says "Disconnected",
// and the page's controls are off (an upload under way ends, cfOnDisconnect) until the reader answers again, when
// the page loads what it lists afresh (cfOnReconnect). Not while the tab is hidden, nor while an HTTP upload holds
// the reader's one web connection (it would wait behind it); WebSocket uploads use their own port.
const cfLink = { ok: true, misses: 0, timer: 0 };
// While the reader does not answer, everything but the header's mark, wordmark and tag is inert (no click, no
// keyboard focus) and dimmed (web.css .cf-offline [inert]): the page's parts, the back link, and in an open dialog all
// but its close button (a question keeps Cancel; a notice keeps OK). Only what this set is undone again.
const CF_INERT = '.tx-wrap > :not(.tx-top):not(dialog):not(script):not(.toast),' +
  ' .tx-top > :not(.tx-top-end):not(.brand-link):not([data-link]),' +
  ' body > :not(.tx-wrap):not(dialog):not(script):not(.toast), dialog .modal > :not(.modal-close)';
function cfInert(off) {
  if (!off) {
    document.querySelectorAll('[data-cf-inert]').forEach(el => { el.inert = false; delete el.dataset.cfInert; });
  } else {
    document.querySelectorAll(CF_INERT).forEach(el => { if (!el.inert) { el.inert = true; el.dataset.cfInert = '1'; } });
  }
  webDialogConfirm.inert = off && !webDialogCancel.hidden;
}
// A file dropped on the dimmed page would otherwise open in the browser in its place.
['dragover', 'drop'].forEach(t => document.addEventListener(t, e => { if (!cfLink.ok) e.preventDefault(); }));
function cfSetLink(ok) {
  if (ok === cfLink.ok) return;
  cfLink.ok = ok;
  document.body.classList.toggle('cf-offline', !ok);
  document.querySelectorAll('[data-link]').forEach(t => { t.textContent = ok ? 'Connected' : 'Disconnected'; });
  cfInert(!ok);
  const hook = ok ? window.cfOnReconnect : window.cfOnDisconnect;
  if (typeof hook === 'function') Promise.resolve().then(hook).catch(e => console.error(e));
}
async function cfBeat() {
  clearTimeout(cfLink.timer);
  if (!document.hidden && !(typeof currentUploadXhr !== 'undefined' && currentUploadXhr)) {
    const ctl = new AbortController();
    const t = setTimeout(() => ctl.abort(), 3000);
    let ok = false;
    try { ok = (await fetch('/api/status', { cache: 'no-store', signal: ctl.signal })).ok; } catch (e) {}
    clearTimeout(t);
    if (ok) { cfLink.misses = 0; cfSetLink(true); } else if (++cfLink.misses >= 2) cfSetLink(false);
  }
  cfLink.timer = setTimeout(cfBeat, cfLink.ok ? 10000 : 5000);
}
cfLink.timer = setTimeout(cfBeat, 10000);
document.addEventListener('visibilitychange', () => { if (!document.hidden) cfBeat(); });
</script>
