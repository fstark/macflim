// Makes credits_font.cpp: the letters of the credits, as pixels, from the Jost font.
//
//   npm install @napi-rs/canvas
//   node credits_font.js 'Jost[wght].ttf' > credits_font.cpp && make format
//
// Jost is at https://github.com/google/fonts/tree/main/ofl/jost

const { createCanvas, GlobalFonts } = require('@napi-rs/canvas');
if (!GlobalFonts.registerFromPath(process.argv[2], 'Jost')) throw new Error('Cannot read the font');

const range = (a, b) => Array.from({ length: b - a + 1 }, (_, i) => a + i);
const characters = [...range(0x20, 0x7e), ...range(0xa1, 0xac), ...range(0xae, 0xff), ...[...'ŒœŠšŸŽž–—‘’“”„•…€'].map(c => c.codePointAt(0))];
const SIDE = 3; // Letters can go out of their box by that much

function letters(weight, size, threshold) {
  const canvas = createCanvas(120, 90), x = canvas.getContext('2d'), base = Math.ceil(size * 1.05), height = Math.ceil(size * 1.38), lines = [];
  for (const code of characters) {
    const ch = String.fromCodePoint(code);
    x.clearRect(0, 0, 120, 90); x.font = `${weight} ${size}px Jost`; x.fillStyle = '#fff'; x.fillText(ch, 10, base);
    const advance = Math.max(1, Math.round(x.measureText(ch).width)), w = advance + 2 * SIDE, data = x.getImageData(10 - SIDE, 0, w, height).data;
    const on = (u, v) => data[(v * w + u) * 4 + 3] >= threshold, xs = [], ys = [];
    for (let v = 0; v < height; v++) for (let u = 0; u < w; u++) if (on(u, v)) { xs.push(u); ys.push(v); }
    const [x0, x1] = xs.length ? [Math.min(...xs), Math.max(...xs)] : [SIDE, SIDE - 1], [y0, y1] = ys.length ? [ys[0], ys.at(-1)] : [0, -1];
    let bits = '';
    for (let v = y0; v <= y1; v++) for (let u = x0; u <= x1; u += 4) { let n = 0; for (let k = 0; k < 4; k++) if (u + k <= x1 && on(u + k, v)) n |= 8 >> k; bits += n.toString(16); }
    lines.push(`{0x${code.toString(16)}, ${advance}, ${x0 - SIDE}, ${y0 - base}, ${x1 - x0 + 1}, ${y1 - y0 + 1}, "${bits}"},`);
  }
  return lines.join('\n');
}

console.log(`// Made by credits_font.js: don't edit.
// Pixels of the Jost font, Copyright 2020 The Jost Project Authors, under the SIL Open Font License: see credits_font.LICENSE

#include "credits_font.hpp"

namespace macflim
{

const std::vector<letter> &big_letters()
{
    static const std::vector<letter> letters = {
${letters(800, 34, 120)}
    };
    return letters;
}

const std::vector<letter> &medium_letters()
{
    static const std::vector<letter> letters = {
${letters(700, 22, 120)}
    };
    return letters;
}

const std::vector<letter> &small_letters()
{
    static const std::vector<letter> letters = {
${letters(600, 16, 115)}
    };
    return letters;
}

} // namespace macflim`);
