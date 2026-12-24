// Asks a browser what small pages come to, for util_css_test to agree with.
//
//     node generate.mjs [path to Chrome] > answers.json
//
// Selectors and the cascade have no suite that can be run without a browser,
// so a browser is the suite. The pages are made up here, from a seed, and none
// of them is anybody's: nothing is fetched. `answers.json` is what Chrome said,
// and its first line says which.
//
// What is left out is what the two are not meant to agree about: whatever
// depends on a mouse, on the size of things, or on which way text runs; what the
// standard has and Chrome does not yet, `[a=b s]`, `:lang("en", fr)` and
// `:heading`; and what css.hh says is not done, `:defined` and `var()`.

import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

let seed = 398;
const rnd = n => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return (seed >>> 8) % n; };
const pick = a => a[rnd(a.length)];
const some = (n, f) => Array.from({ length: n }, f);

// ---- pages

const TAGS = ['div', 'div', 'p', 'span', 'span', 'a', 'b', 'ul', 'li', 'li', 'section', 'h1', 'h2',
              'pre', 'table', 'tbody', 'tr', 'td', 'input', 'button', 'details', 'summary', 'x-y'];

function element(depth) {
  const tag = pick(TAGS);
  const at = [];
  if (!rnd(3)) at.push(`id=${pick(['i', 'j', 'K'])}`);
  if (rnd(3)) at.push(`class="${some(1 + rnd(2), () => pick(['a', 'b', 'c', 'D', 'a-b'])).join(' ')}"`);
  if (!rnd(4)) at.push(pick(['title=t', 'title="t u"', 'title=T', 'lang=en-GB', 'lang=de', 'hidden',
                             'type=TEXT', 'type=checkbox checked', 'disabled', 'href=x', 'data-x="a b c"',
                             'data-x=ab-c', 'open', 'data-x']));
  if (!rnd(9)) at.push(`style="${declarations(1)}"`);
  let inside = '';
  if (tag !== 'input') {
    if (depth) inside = some(rnd(4), () => element(depth - 1)).join('');
    if (rnd(2)) inside += pick(['x', ' ', '<!--c-->', '']);
    inside += `</${tag}>`;
  }
  return `<${tag}${at.length ? ' ' + at.join(' ') : ''}>${inside}`;
}

// A page in srcdoc is never in quirks mode, so all of them say they are not.
const page = () => '<!DOCTYPE html>' + some(2 + rnd(3), () => element(3)).join('');

// ---- selectors

function simple(depth) {
  const all = [
    () => '.' + pick(['a', 'b', 'c', 'D', 'd', 'a-b', '\\61']),
    () => '.' + pick(['a', 'b', 'c']),
    () => '#' + pick(['i', 'j', 'K', 'k']),
    () => pick(['[title]', '[title=t]', '[title="T" i]', '[title~=u]', '[data-x|=ab]',
                '[data-x^=a]', '[data-x$=c]', '[data-x*="b c"]', '[data-x~=b]', '[data-x=""]',
                '[type=text]', '[TITLE]', '[data-x*=""]', '[lang|=en]', '[*|title]',
                '[ title = "t" ]']),
    () => ':' + pick(['first-child', 'last-child', 'only-child', 'first-of-type', 'last-of-type',
                      'only-of-type', 'empty', 'root', 'link', 'any-link', 'enabled', 'disabled',
                      'checked', 'hover', 'focus', 'FIRST-CHILD', 'target']),
    () => `:nth-${pick(['', 'last-'])}${pick(['child', 'of-type'])}(${pick(['2', 'odd', 'even', '2n',
                      '3n+1', '-n+2', 'n', ' 2n - 1 ', 'n+2', '0n+1', '-2n+3'])})`,
    () => `:lang(${pick(['en', 'de', 'en-gb'])})`,
  ];
  const deep = [
    () => `:is(${list(depth - 1)})`,
    () => `:where(${list(depth - 1)})`,
    () => `:not(${list(depth - 1)})`,
    () => `:has(${pick(['', '> ', '+ ', '~ '])}${plain(1)})`,
    () => `:nth-${pick(['', 'last-'])}child(${pick(['1', '2', 'odd', 'n+2'])} of ${plain(0)})`,
    () => `:is(${pick(['.a, :nope', ':nope, .b', '', '::before, .c'])})`,
  ];
  return depth > 0 && !rnd(4) ? pick(deep)() : pick(all)();
}

const compound = depth => {
  const type = pick(['', '', '', 'div', 'span', 'p', 'li', 'a', 'b', '*', 'DIV', 'td', 'x-y', '*|span']);
  const rest = some(type && rnd(2) ? 0 : 1 + !rnd(3), () => simple(depth)).join('');
  return type + rest;
};

const complex = (depth, n) => {
  let s = compound(depth);
  for (let i = 0; i < n; i++) s += pick([' ', ' ', ' > ', '>', ' + ', '~ ']) + compound(depth);
  return s;
};

const plain = n => complex(0, rnd(n + 1));
const selector = depth => complex(depth, rnd(3));
const list = depth => some(1 + rnd(2), () => selector(depth)).join(', ');

const WRITTEN = [
  'a b', '&', '& > div', ':scope', ':root', '*', '*:not(div)', ':not(*)', ':not()', ':is()', ':where()',
  ':has()', 'div,', ', div', 'div > > p', '> div', 'div >', '..a', '.a.b', '.a .b', '#1', '#\\31', '.1a',
  '[title', '[title="t"', '[title=t', '[]', '[=x]', '[title=]', '[title==t]', '[title=t x]', '[title i]',
  ':nope', '::nope', 'div::before', 'div:before', '::before', '::-webkit-nope', ':-webkit-nope',
  ':not(::before)', ':is(::before, .a)', ':has(:has(a))', ':has(::before)', 'div:hover', ':not(:hover)',
  ':nth-child()', ':nth-child(n of)', ':nth-child(2 of .a, .b)', ':nth-of-type(2 of .a)', ':nth-child(-n)',
  ':nth-child(+3)', ':nth-child(+ 3)', ':nth-child(3n + -1)', ':nth-child(n-1)', ':nth-last-child(2n+0)',
  'svg|a', '|div', '*|*', '*|div', 'div|', '\\64 iv', 'd\\69v', '.\\61 .b', '.a-b', '.-b', '.--b',
  ':lang(en)', ':lang()', ':first-child:last-child', ':empty', ':not(:empty)',
  ':is(div, p) > :is(span, a)', ':not(.a, .b)', ':not(.a):not(.b)', 'div p, span', '.a/**/.b',
  '.a/**/ .b', 'div/**/>/**/p', ':read-only', ':read-write', ':required', ':optional',
  ':placeholder-shown', ':checked', ':disabled', ':enabled', ':any-link', ':link', ':visited',
  ':is(:is(:is(.a)))', ':has(> .a, + .b)', ':not(:has(*))', '.a:has(~ .b)', 'li:nth-child(odd of .a)',
  'a:not([href])', '[hidden]', 'x-y', ':host', ':open', 'details:open', '~ p',
];

// ---- stylesheets

const VALUES = {
  display: ['none', 'block', 'inline', 'contents', 'inline-block', 'flex', 'grid', 'list-item', 'table',
            'inline-flex', 'table-cell', 'block flow', 'inline flow-root', 'flex block', 'BLOCK', 'inherit',
            'initial', 'unset', 'revert', 'nope', 'none block', 'list-item block',
            'flow-root', 'inline grid'],
  visibility: ['hidden', 'visible', 'collapse', 'inherit', 'initial', 'unset', 'nope', 'revert'],
  'white-space': ['pre', 'normal', 'nowrap', 'pre-wrap', 'pre-line', 'break-spaces', 'inherit', 'initial',
                  'preserve nowrap', 'collapse', 'nowrap preserve-breaks', 'nope', 'wrap', 'pre wrap'],
  'white-space-collapse': ['preserve', 'collapse', 'preserve-breaks', 'nope'],
  'text-wrap': ['nowrap', 'wrap', 'balance', 'nowrap stable', 'nope'],
  'text-wrap-mode': ['nowrap', 'wrap'],
  'list-style': ['none', 'inside', 'none inside', 'square', 'url(x) none', 'none none', 'none square', 'square circle',
                 'inherit', 'none none none', '"x"', 'initial'],
  'list-style-type': ['none', 'disc', '"-"', 'none none', 'nope', 'inherit'],
  float: ['left', 'right', 'none', 'inline-start', 'inline-end', 'inherit', 'initial', 'revert', 'nope', 'left right'],
  all: ['unset', 'initial', 'inherit', 'revert', 'nope'],
  color: ['red'],
};

function declarations(n) {
  return some(n, () => {
    const p = pick(['display', 'display', 'display', 'visibility', 'visibility', 'white-space', 'white-space',
                    'white-space-collapse', 'text-wrap', 'text-wrap-mode', 'color', 'color', 'list-style', 'list-style-type', 'float', 'float',
                    rnd(4) ? 'display' : 'all']);
    return `${p}:${pick(VALUES[p])}${rnd(6) ? '' : pick(['!important', ' ! IMPORTANT', '!nope'])}`;
  }).join(';');
}

const QUERIES = ['screen', 'print', 'all', 'not print', 'only screen', '(min-width: 800px)', '(max-width: 800px)',
  '(width >= 64em)', '(width > 64em)', '(500px < width <= 1024px)', 'screen and (min-width: 1px)',
  'not screen and (min-width: 1px)', 'print, (min-width: 1px)', '(orientation: landscape)',
  '(orientation: portrait)', '(nope: 1)', 'not (nope: 1)', '(min-width: 1px) and (nope: 1)',
  '(min-width: 1px) or (nope: 1)', '(min-width: 1px) and (max-width: 2px)', 'not ((min-width: 1px) and (nope))',
  '(width)', '(color)', '(monochrome)', '', 'nope', 'screen and', '(min-width: 1px) and (max-width: 9999px)',
  '(min-aspect-ratio: 1/1)', '(aspect-ratio > 3/2)', 'not all', '((width))', '(400px <= width)',
  '(width = 1024px)', 'screen, print and (nope', '(min-width: 1px) and (color) or (width)', '(min-width: -1px)'];

const CONDITIONS = ['(display: grid)', 'not (display: grid)', '(display: grid) and (color: red)',
  'selector(a > b)', 'selector(:nope)', 'not selector(:nope)', '(display: grid) and selector(:nope)',
  '(display: grid) or selector(:nope)', '((display: grid))', 'nope', 'selector(a, b)'];

function rules(depth) {
  return some(1 + rnd(4), () => {
    const kind = rnd(depth > 0 ? 12 : 6);
    if (kind === 6) return `@media ${pick(QUERIES)}{${rules(depth - 1)}}`;
    if (kind === 7) return `@supports ${pick(CONDITIONS)}{${rules(depth - 1)}}`;
    if (kind === 8) return `@layer ${pick(['x', 'y', 'x.z', '', 'y.x'])}{${rules(depth - 1)}}`;
    if (kind === 9) return pick(['@layer y,x;', '@layer x.w, y;', '@nope {a{display:none}}', '@nope a;', ';', '}',
                                 '<!--', 'nope;', '@media{', '@charset "x";']);
    if (kind > 9)
      return `${list(1)}{${declarations(1)};${some(1 + rnd(2), () =>
        `${pick(['&', '& ', '> ', '+ ', '', '.a &', '&:not(', '@media ' + pick(QUERIES) + '{'])}`).map(p =>
          p === '&:not(' ? `&:not(${plain(0)}){${declarations(1)}}` :
          p[0] === '@' ? `${p}${declarations(1)}}` :
          p.trim().endsWith('&') && p !== '&' ? `${p.trim()} {${declarations(1)}}` :
          `${p}${p === '&' ? simple(0) : plain(1)}{${declarations(1)}}`).join('')}${declarations(1)}}`;
    return `${list(1)}{${declarations(1 + rnd(2))}}`;
  }).join('\n');
}

// ---- the browser

const chromePath = process.argv[2] || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
const profile = mkdtempSync(join(tmpdir(), 'css-browser-'));
const chrome = spawn(chromePath, ['--headless=new', '--disable-gpu', '--no-first-run', '--user-data-dir=' + profile,
                                  '--remote-debugging-port=0', 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
const stop = () => { chrome.kill('SIGKILL'); };
process.on('exit', stop);
process.on('SIGINT', () => process.exit(1));

const url = await new Promise((yes, no) => {
  let said = '';
  chrome.stderr.on('data', d => { said += d; const m = said.match(/ws:\/\/\S+/); if (m) yes(m[0]); });
  setTimeout(() => no(new Error('no browser')), 20000);
});
const ws = new WebSocket(url);
await new Promise(r => { ws.onopen = r; });

let id = 0;
const waiting = new Map();
ws.onmessage = m => { const o = JSON.parse(m.data); if (o.id) { waiting.get(o.id)(o); waiting.delete(o.id); } };
const send = (method, params = {}, sessionId) => new Promise(r => {
  waiting.set(++id, r);
  ws.send(JSON.stringify({ id, method, params, sessionId }));
});

const { result: { product } } = await send('Browser.getVersion');
const { result: { targetId } } = await send('Target.createTarget', { url: 'about:blank' });
const { result: { sessionId } } = await send('Target.attachToTarget', { targetId, flatten: true });

async function evaluate(expression) {
  const r = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true }, sessionId);
  if (r.result.exceptionDetails) throw new Error(JSON.stringify(r.result.exceptionDetails));
  return r.result.value ?? r.result.result.value;
}

// In a frame that runs no scripts, as jynx does not, and of a size that is
// css::medium's.
await evaluate(`(() => {
  const f = document.createElement('iframe');
  f.setAttribute('sandbox', 'allow-same-origin');
  f.style.cssText = 'width:1024px;height:768px;border:0';
  document.body.append(f);
  window.show = page => new Promise(r => { f.onload = () => r(f.contentDocument); f.srcdoc = page; });
  window.which = (d, s) => { try { const e = [...d.querySelectorAll('*')];
    return [...d.querySelectorAll(s)].map(x => e.indexOf(x)); } catch { return null; } };
  window.styles = d => [...d.querySelectorAll('*')].map(e => { const c = d.defaultView.getComputedStyle(e);
    return [c.display, c.visibility, c.whiteSpaceCollapse, c.textWrapMode,
      c.listStyleType === 'none' && c.listStyleImage === 'none' ? 'unmarked' : 'marked',
      c.float].join(' '); });
})()`);

const J = JSON.stringify;
const out = { browser: product, selectors: [], sheets: [] };

const FIXED = '<!DOCTYPE html><div id=i class="a b" title=t lang=en-GB><p class=a><span class=b>x</span><a href=x>y</a>' +
  '<a>z</a></p><p class=b></p><ul><li class=a><li><li class=a><li class=b><li class=a></ul></div>' +
  '<div class="c a-b" hidden><input required><input disabled placeholder=x><input type=checkbox checked>' +
  '<textarea></textarea><fieldset disabled><legend><input></legend><input></fieldset><x-y></x-y>' +
  '<select><option>a<option selected>b</select><details open><summary>s</summary></details><h2 title="t u">h</h2></div>';

const pages = [FIXED, ...some(24, page)];
for (const [n, p] of pages.entries()) {
  const all = n === 0 ? WRITTEN : some(24, () => list(2));
  const answers = await evaluate(`show(${J(p)}).then(d => ${J(all)}.map(s => which(d, s)))`);
  out.selectors.push({ page: p, ask: all.map((s, i) => [s, answers[i]]) });
}

for (let i = 0; i < 300; i++) {
  const p = page().replace(/ hidden/g, '');
  // Chrome's `hidden` is not a rule, so `revert` does something else to it.
  const css = some(1 + rnd(2), () => rules(2));
  const whole = p.replace(/^(<!DOCTYPE html>)?/, '$1' + css.map(c => `<style>${c}</style>`).join(''));
  out.sheets.push({ page: whole, styles: await evaluate(`show(${J(whole)}).then(styles)`) });
}

console.log('{"browser":' + J(out.browser) + ',\n"selectors":[\n' + out.selectors.map(s => J(s)).join(',\n') +
            '\n],"sheets":[\n' + out.sheets.map(s => J(s)).join(',\n') + '\n]}');

ws.close();
stop();
await new Promise(r => setTimeout(r, 500));
rmSync(profile, { recursive: true, force: true });
process.exit(0);
