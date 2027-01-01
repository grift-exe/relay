// SPDX-License-Identifier: GPL-3.0-or-later
// A QR code for a short address: version 2, level L, mask 0, which holds 32 characters. The PS5's address is only
// known while the app runs, so this one can't be a picture drawn beforehand.
const SIZE = 25, DATA = 34, CHECK = 10;

function checks(data) {
  const log = [], exp = [];
  for (let at = 0, value = 1; at < 255; at++) { exp[at] = value; log[value] = at; value <<= 1; if (value > 255) value ^= 0x11d; }
  const times = (a, b) => (a && b ? exp[(log[a] + log[b]) % 255] : 0);
  let maker = [1];
  for (let at = 0; at < CHECK; at++) {
    const next = [...maker, 0];
    maker.forEach((value, i) => { next[i + 1] ^= times(value, exp[at]); });
    maker = next;
  }
  const rest = [...data, ...Array(CHECK).fill(0)];
  for (let at = 0; at < data.length; at++) { const lead = rest[at]; maker.forEach((value, i) => { rest[at + i] ^= times(value, lead); }); }
  return rest.slice(data.length);
}

// Rows of true (dark) and false, or null for text it can't hold.
export function qr(text) {
  if (!text || text.length > 32 || /[^\x20-\x7e]/.test(text)) return null;
  const bits = [];
  const put = (value, count) => { for (let at = count - 1; at >= 0; at--) bits.push((value >> at) & 1); };
  put(4, 4);
  put(text.length, 8);
  for (const letter of text) put(letter.charCodeAt(0), 8);
  put(0, Math.min(4, DATA * 8 - bits.length));
  while (bits.length % 8) bits.push(0);
  const data = [];
  for (let at = 0; at < bits.length; at += 8) data.push(parseInt(bits.slice(at, at + 8).join(''), 2));
  for (let pad = 0xec; data.length < DATA; pad ^= 0xec ^ 0x11) data.push(pad);

  const cells = Array.from({length: SIZE}, () => Array(SIZE).fill(null));
  const square = (row, column, reach, dark) => {
    for (let y = -reach; y <= reach; y++) for (let x = -reach; x <= reach; x++) {
      if (cells[row + y] && cells[row + y][column + x] !== undefined) cells[row + y][column + x] = dark(Math.max(Math.abs(x), Math.abs(y)));
    }
  };
  for (const [row, column] of [[3, 3], [3, SIZE - 4], [SIZE - 4, 3]]) square(row, column, 4, far => far !== 2 && far !== 4);
  square(SIZE - 7, SIZE - 7, 2, far => far !== 1);
  for (let at = 8; at < SIZE - 8; at++) cells[6][at] = cells[at][6] = at % 2 === 0;
  // Level L with mask 0, with its own check bits
  const format = 0b111011111000100;
  for (let at = 0; at < 15; at++) {
    const dark = !!((format >> at) & 1);
    if (at < 6) cells[at][8] = dark; else if (at < 8) cells[at + 1][8] = dark; else cells[SIZE - 15 + at][8] = dark;
    if (at < 8) cells[8][SIZE - 1 - at] = dark; else if (at < 9) cells[8][7] = dark; else cells[8][14 - at] = dark;
  }
  cells[SIZE - 8][8] = true;

  const stream = [...data, ...checks(data)].flatMap(value => [7, 6, 5, 4, 3, 2, 1, 0].map(at => (value >> at) & 1));
  let next = 0, up = true;
  for (let right = SIZE - 1; right > 0; right -= 2) {
    if (right === 6) right--;
    for (let step = 0; step < SIZE; step++) {
      const row = up ? SIZE - 1 - step : step;
      for (const column of [right, right - 1]) {
        if (cells[row][column] !== null) continue;
        cells[row][column] = !!((stream[next++] || 0) ^ ((row + column) % 2 === 0 ? 1 : 0));
      }
    }
    up = !up;
  }
  return cells;
}

// The dark cells as [row, first column, how many]: far fewer pieces to draw.
export function runs(cells) {
  const list = [];
  cells.forEach((row, y) => row.forEach((dark, x) => {
    if (!dark) return;
    if (x && row[x - 1]) list[list.length - 1][2]++; else list.push([y, x, 1]);
  }));
  return list;
}
