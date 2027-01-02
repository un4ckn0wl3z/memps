/* Cheat files of other tools, and what a trainer is told of them. Used by memps' page, where the Makefile puts it in, and by
 * the app for Windows (app/), so that both read a file alike. Plain functions, for a browser of any kind. */
/* AES-256, CBC, to read .mc4. The browser's own only works over https. */
function unAes(b, key, iv) {
  const S = new Uint8Array(256), I = new Uint8Array(256), x = n => (n << 1 ^ (n & 128 ? 0x11b : 0)) & 255; let p = 1, q = 1;
  do { p ^= x(p); q ^= q << 1; q ^= q << 2; q ^= q << 4; q &= 255; if (q & 128) q ^= 9; S[p] = (q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4) ^ 99) & 255; } while (p !== 1);
  S[0] = 99; S.forEach((v, i) => { I[v] = i; });
  const w = [...key]; for (let i = 32, c = 1; i < 240; i += 4) { let t = w.slice(i - 4); if (i % 32 === 0) { t = [S[t[1]] ^ c, S[t[2]], S[t[3]], S[t[0]]]; c = x(c); } else if (i % 32 === 16) t = t.map(v => S[v]); for (let k = 0; k < 4; k++) w.push(w[i - 32 + k] ^ t[k]); }
  const M = [9, 11, 13, 14].map(m => Uint8Array.from({ length: 256 }, (_, v) => { let o = 0; for (let k = m; k; k >>= 1) { if (k & 1) o ^= v; v = x(v); } return o; })), [m9, mb, md, me] = M, out = new Uint8Array(b.length), t = new Uint8Array(16), u = new Uint8Array(16);
  for (let at = 0; at < b.length; at += 16) {
    for (let k = 0; k < 16; k++) t[k] = b[at + k] ^ w[224 + k];
    for (let n = 13; n >= 0; n--) {
      for (let k = 0; k < 16; k++) u[(k + (k & 3) * 4) & 15] = I[t[k]];
      for (let k = 0; k < 16; k++) t[k] = u[k] ^ w[n * 16 + k];
      if (n) for (let k = 0; k < 16; k += 4) { const [a, c, d, e] = t.subarray(k, k + 4); t[k] = me[a] ^ mb[c] ^ md[d] ^ m9[e]; t[k + 1] = m9[a] ^ me[c] ^ mb[d] ^ md[e]; t[k + 2] = md[a] ^ m9[c] ^ me[d] ^ mb[e]; t[k + 3] = mb[a] ^ md[c] ^ m9[d] ^ me[e]; }
    }
    for (let k = 0; k < 16; k++) out[at + k] = t[k] ^ (at ? b[at - 16 + k] : iv[k]);
  }
  return out;
}
/* A file into { title, version, game, by, cheats: [{ name, note, module, button, needs, lines: [{ off, whole, area, on, was }] }], bad: [text] }. */
function readCheats(bytes) {
  const abc = t => Uint8Array.from(t, c => c.charCodeAt(0)), text = b => new TextDecoder(b[0] === 0xff && b[1] === 0xfe ? 'utf-16le' : b[0] === 0xfe && b[1] === 0xff ? 'utf-16be' : 'utf-8').decode(b).replace(/^\ufeff/, '').replace(/\0+$/, '').trim();
  let t = text(bytes);
  if (/^[A-Za-z0-9+/=\s]+$/.test(t) && t.length > 40) {
    let b; try { t = t.replace(/[\s=]/g, ''); b = abc(atob(t.length % 4 === 1 ? t.slice(0, -1) : t)); } catch { throw new Error('it can\'t be read'); }
    b = unAes(b.subarray(0, b.length & ~15), abc('304c6528f659c766110239a51cl5dd9c'), abc('u@}kzW2u[u(8DWar')); const end = b[b.length - 1]; t = text(end > 0 && end <= 16 ? b.subarray(0, b.length - end) : b);
  }
  if (t[0] !== '{') { /* some were escaped once more, some have a character too many in front */
    if (/^\W{0,3}&lt;/.test(t)) t = t.replace(/\\?&quot;/g, '"').replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&apos;|&#39;/g, "'").replace(/&amp;/g, '&');
    const x = t.search(/<\?xml|<Trainer/i); if (x > 0 && x < 9) t = t.slice(x);
  }
  const f = { title: '', version: '', game: '', by: '', cheats: [], bad: [] }, str = v => typeof v === 'string' ? v : typeof v === 'number' ? '' + v : '', hex = v => str(v).replace(/[\s-]/g, '').replace(/^0x/i, '');
  const add = (name, note, module, button, list) => {
    const lines = []; let bad = '';
    for (const m of list) {
      const off = hex(m.off), on = hex(m.on), was = hex(m.was); if (!off) continue; /* only a remark by the author */
      if (!/^[0-9a-f]{1,16}$/i.test(off) || !/^([0-9a-f]{2})+$/i.test(on) || !/^([0-9a-f]{2})*$/i.test(was)) { bad = 'a number in it isn\'t complete (' + (off + ' ' + on).slice(0, 40) + ')'; break; }
      lines.push({ off, on, was, whole: !!m.whole, area: /^\d+$/.test(str(m.section).trim()) && +m.section > 0 });
    }
    if (bad) f.bad.push((name || 'one') + ': ' + bad); else if (lines.length) f.cheats.push({ name: name.trim() || 'Without a name', note, module: module || 'eboot.bin', button, needs: '', lines });
  };
  if (t[0] === '{') {
    let j; try { j = JSON.parse(t); } catch { throw new Error('it isn\'t complete JSON'); }
    if (j.format === 'memps') throw new Error('this one is from memps itself. Use Share, then Import'); if (!Array.isArray(j.mods)) throw new Error('it has no cheats in it');
    f.title = str(j.id); f.version = str(j.version); f.game = str(j.name); f.by = (Array.isArray(j.credits) ? j.credits : [j.credits]).map(str).filter(Boolean).join(', ');
    const mem = m => (Array.isArray(m?.memory) ? m.memory : []).map(l => ({ off: l.offset, on: l.on, was: l.off, section: l.section, whole: l.absolute === true || l.absolute === 'true' }));
    if (j.master) add('Master Code', '', str(j.process), false, mem(j.master));
    for (const m of j.mods) add(str(m?.name), str(m?.description) || str(m?.hint), str(j.process), m?.type === 'button', mem(m));
  } else if (t[0] === '<') {
    let d = new DOMParser().parseFromString(t, 'text/xml'); if (d.querySelector('parsererror')) d = new DOMParser().parseFromString(t.replace(/^<\?[^>]*>/, ''), 'text/html'); /* some aren't quite right */
    const all = (e, n) => [...e.getElementsByTagName('*')].filter(k => k.localName.toLowerCase() === n), at = (e, n) => [...e.attributes].find(a => a.name.toLowerCase() === n)?.value || '', one = (e, n) => all(e, n)[0]?.textContent.trim() || '';
    const root = all(d, 'trainer')[0]; if (!root) throw new Error('it has no cheats in it');
    f.title = at(root, 'cusa'); f.version = at(root, 'version'); f.game = at(root, 'game'); f.by = at(root, 'moder');
    for (const c of all(root, 'cheat')) add(at(c, 'text'), at(c, 'description'), at(root, 'process'), false, all(c, 'cheatline').map(l => ({ off: one(l, 'offset'), on: one(l, 'valueon'), was: one(l, 'valueoff'), section: one(l, 'section'), whole: /^(true|1|yes)$/i.test(one(l, 'absolute')) })));
  } else throw new Error('it is none of the known kinds');
  f.title = f.title.trim().toUpperCase().slice(0, 11); f.version = f.version.trim().replace(/^v/i, '').slice(0, 19);
  /* Many change something within the code of a "Master Code", which has to be on first. Files say so in many ways. Some of these count from an area of memory that only their tool knows, but can be found within that code. */
  const says = /\b(requires?|req\.?|needs?|enable|with|use)\s+(the\s+)?(MC\b|master[\s-]*(code|switch))/i, wants = c => /^\s*(↳|→|➜|└|╰|-+>)/.test(c.name) || says.test(c.name) || /\(\s*MC\s*\)/.test(c.name) || says.test(c.note), leads = c => (/master[\s-]*(codes?|switch)/i.test(c.name) || /\bMC\b.*must be (on|enabled)/i.test(c.name)) && !says.test(c.name) && !/^\s*(↳|→|➜|└|╰|-+>)/.test(c.name), low = h => parseInt(h.slice(-2), 16);
  const masters = f.cheats.filter(leads);
  if (masters.length) for (const c of f.cheats) if (!masters.includes(c)) {
    const l = c.lines[0];
    if (c.lines.length === 1 && l.area && l.was) {
      const w = l.was.toUpperCase(), fit = []; for (const m of masters) for (const n of m.lines) for (let k = 0, o = n.on.toUpperCase(); k + w.length <= o.length; k += 2) if (o.startsWith(w, k)) fit.push({ name: m.name, off: (BigInt('0x' + n.off) + BigInt(k / 2)).toString(16), whole: n.whole });
      const near = fit.filter(x => low(x.off) === low(l.off)), hit = fit.length === 1 ? fit[0] : near.length === 1 ? near[0] : null;
      if (hit) { Object.assign(l, { off: hit.off, whole: hit.whole, area: false }); c.needs = hit.name; continue; }
    }
    if (!wants(c)) { if (/^\s*--/.test(c.name) && masters.length === 1) c.note = ('Perhaps needs “' + masters[0].name + '” on first. ' + c.note).trim(); continue; }
    if (masters.length === 1) c.needs = masters[0].name; else c.note = ('Needs one of the master codes in this file switched on. ' + c.note).trim();
  }
  for (const c of f.cheats.filter(c => c.lines.reduce((n, l) => n + l.on.length + l.was.length + 24, 0) > 5e4)) { f.bad.push(c.name + ': it is too long for memps'); f.cheats.splice(f.cheats.indexOf(c), 1); }
  return f;
}
const cheatForm = (f, file, c) => ({ file, made: f.version, title: f.title, module: c.module.slice(0, 39), name: c.name.slice(0, 190), note: c.note.slice(0, 290), needs: c.needs.slice(0, 190), button: +c.button, lines: c.lines.map(l => l.off + ' ' + (l.whole ? 'w' : '') + (l.area ? 'a' : '') + '. ' + l.on + ' ' + (l.was || '-')).join(',') });
/* What is written into trainer.elf: see trainer.c. */
function cheatLines(menu, title, version, game, by, forms) {
  const enc = o => new URLSearchParams(o).toString();
  return ['info ' + enc({ title_id: title, name: forms[0].module, module: forms[0].module, version, game: (game || title).slice(0, 90), note: (by ? 'Cheats by ' + by + '. ' : '').slice(0, 280), ...(menu ? { menu: 1 } : {}) }), ...forms.map(o => 'cheat ' + enc(o))];
}
const cheatFile = (menu, title, version) => ((title || 'game') + '_' + version).replace(/[^\p{L}\p{N}._-]+/gu, '_') + (menu ? '_menu.elf' : '_trainer.elf');
const CHEATFILE = /(^|\/)([A-Z]{4}\d{5})[_-]v?(\d[\d.]*?)(_[^\/]*)?\.(json|shn|mc4)$/i, plainVersion = v => v.split('.').filter(Boolean).map(Number).join('.').replace(/(\.0)+$/, '');
