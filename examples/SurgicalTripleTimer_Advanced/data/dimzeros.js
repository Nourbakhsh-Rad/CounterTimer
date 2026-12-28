/* Same rules as DimLeadingZeros.h: leading zeros and the separators between
   them are "dim", the rest is normal. The last digit is always normal. */
'use strict';

function dimStart(s) {
  let last = -1;
  for (let i = s.length - 1; i >= 0; i--) if (s[i] >= '0' && s[i] <= '9') { last = i; break; }
  if (last < 0) return s.length;
  for (let i = 0; i < last; i++) {
    const c = s[i];
    if (c >= '1' && c <= '9') return i;
    if (c === '0' && (s[i + 1] === '.' || s[i + 1] === ',')) return i;
  }
  return last;
}

/* HTML for a timer value. `dimColor` is "#rrggbb". */
function dimHtml(text, dimColor) {
  const k = dimStart(text);
  const d = text.slice(0, k), n = text.slice(k);
  return (d ? `<span style="color:${esc(dimColor)}">${esc(d)}</span>` : '') + esc(n);
}
