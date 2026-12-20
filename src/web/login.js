/* Shared console and dashboard sign-in. Keep the token out of the URL. */
(function () {
  "use strict";
  const $ = id => document.getElementById(id);
  $("login").onsubmit = async (e) => {
    e.preventDefault();
    const token = $("token"), note = $("login-note"), button = $("login").querySelector("button");
    button.disabled = true;
    note.textContent = "Signing in…";
    try {
      const r = await fetch("/api/login", {
        method: "POST", headers: { "X-Requested-With": "tcpser", "X-Tcpser-Token": token.value }
      });
      if (r.ok) { location.replace(location.pathname); return; }
      note.textContent = r.status === 401 ? "Token not accepted. Try again." : "Sign-in failed (HTTP " + r.status + ").";
    } catch (e) { note.textContent = "Sign-in failed. Check the connection and try again."; }
    finally { token.value = ""; button.disabled = false; token.focus(); }
  };
})();
