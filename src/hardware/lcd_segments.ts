/**
 * Alesis QS6.1 Custom Segmented LCD Glass Decoder
 *
 * On the physical Alesis QS6.1, the HD44780 drives a custom backlit LCD glass:
 *  - DDRAM cols 0..13 (lines 0 & 1): standard 5x8 dot-matrix character cells (or full 16 chars in Store/Message screens)
 *  - CGRAM glyph 0 (0x00..0x07, placed at Line 1 col 14): 3-digit 7-segment Program/Mix Number + Mode Annunciators
 *      byte 1: bit 4 = hundreds '1' (top), bit 3 = MIX, bit 2 = PROG, bit 1 = EDIT
 *      byte 2..5: bits 4..3 = tens 7-seg, bits 2..1 = ones 7-seg, byte 2 bit 4 = hundreds '1' (bottom)
 *      byte 4: bit 0 = MIDI activity
 *      byte 7: Mix/Sound channel bars (channels 1..5)
 *  - CGRAM glyph 1 (0x08..0x0F, placed at Line 1 col 15): Mix/Sound channel bars & bank indicators
 *  - CGRAM glyph 3 (0x18..0x1F, placed at Line 0 col 14): Real-time Controller A (bits 4:3) & B (bits 1:0) 8-row bars
 *  - CGRAM glyph 4 (0x20..0x27, placed at Line 0 col 15): Real-time Controller C (bits 4:3) & D (bits 1:0) 8-row bars
 */

export interface Qs61LcdGlassState {
  /** Decoded 7-segment display string (e.g. "00", "01", "120", or "" if hidden) */
  sevenSegText: string;
  /** Raw 7-segment bitmasks [hundredsOn, tensMask, onesMask] (a=1,b=2,c=4,d=8,e=16,f=32,g=64) */
  hundredsOne: boolean;
  tensSegments: number;
  onesSegments: number;
  /** Hardware annunciator icons decoded from CGRAM 0 & 1 */
  isProg: boolean;
  isMix: boolean;
  isEdit: boolean;
  isMidi: boolean;
  isEdited: boolean;
  /** Live 0..8 bar-graph heights for Controllers A, B, C, D decoded directly from CGRAM 3 & 4 */
  controllerBars: [number, number, number, number];
  /** True when cols 14..15 hold custom CGRAM segment icons rather than normal ASCII text */
  hasCustomCols: boolean;
  /** Active Sound / Mix channel bitmap decoded from CGRAM 0[7] & CGRAM 1 */
  channelMask: number;
}

const DIGIT_PATTERNS: Record<number, string> = {
  0b0111111: '0',
  0b0000110: '1',
  0b1011011: '2',
  0b1001111: '3',
  0b1100110: '4',
  0b1101101: '5',
  0b1111101: '6',
  0b0000111: '7',
  0b1111111: '8',
  0b1101111: '9',
  0b0000000: ' ',
};

function decode7Seg(b2: number, b3: number, b4: number, b5: number, shift: number): number {
  const s2 = (b2 >>> shift) & 3;
  const s3 = (b3 >>> shift) & 3;
  const s4 = (b4 >>> shift) & 3;
  const s5 = (b5 >>> shift) & 3;
  // Verified from ROM tables 0x007ED8 (ones, shift=1) & 0x007F00 (tens, shift=3):
  //   b2 bit1 -> seg d (8)
  //   b3 bit1 -> seg e (16), bit0 -> seg c (4)
  //   b4 bit1 -> seg g (64), bit0 -> seg b (2)
  //   b5 bit1 -> seg f (32), bit0 -> seg a (1)
  let mask = 0;
  if (s5 & 1) mask |= 1;   // a (top)
  if (s4 & 1) mask |= 2;   // b (top-right)
  if (s3 & 1) mask |= 4;   // c (bottom-right)
  if (s2 & 2) mask |= 8;   // d (bottom)
  if (s3 & 2) mask |= 16;  // e (bottom-left)
  if (s5 & 2) mask |= 32;  // f (top-left)
  if (s4 & 2) mask |= 64;  // g (middle)
  return mask;
}

function countBarRows(cgram: ArrayLike<number>, glyphIdx: number, bitMask: number): number {
  let count = 0;
  const base = glyphIdx * 8;
  for (let r = 0; r < 8; r++) {
    if ((cgram[base + r] & bitMask) !== 0) count++;
  }
  return count;
}

export function decodeQs61LcdGlass(
  rawLine0: ArrayLike<number>,
  rawLine1: ArrayLike<number>,
  cgram: ArrayLike<number>,
): Qs61LcdGlassState {
  const hasCustomCols = rawLine1[14] === 0 && rawLine1[15] === 1;

  const b1 = cgram[1] ?? 0;
  const b2 = cgram[2] ?? 0;
  const b3 = cgram[3] ?? 0;
  const b4 = cgram[4] ?? 0;
  const b5 = cgram[5] ?? 0;

  const hundredsOne = (b1 & 0x10) !== 0;
  const isMix = (b1 & 0x08) !== 0;
  const isProg = (b1 & 0x04) !== 0;
  const isEdit = (b1 & 0x02) !== 0;
  const isMidi = (b4 & 0x01) !== 0;
  const isEdited = rawLine0[11] === 0x21; // '!'

  // Note: for tens digit, byte 2 bit 4 is shared with hundreds '1' bottom segment when hundredsOne is set
  const tensB2 = hundredsOne ? (b2 & ~0x10) : b2;
  const tensMask = decode7Seg(tensB2, b3, b4, b5, 3);
  //Wait: check tens digit 0,2,3,5,6,8,9: in 0x7F00, byte 0 (b2) is 0x08 (bit 3!), NOT 0x10!
  // Let's fix tens seg d: in 0x7F00, digit 0 is [08, 18, 08, 18] -> b2 bit 3 (s2 & 1), b3 bits 4,3 (18=3), b4 bit 3 (1), b5 bits 4,3 (3)!
  // Let's decode tens accurately using exact 0x7F00 mapping:
  let exactTens = 0;
  if (b5 & 0x08) exactTens |= 1;  // a
  if (b4 & 0x08) exactTens |= 2;  // b
  if (b3 & 0x08) exactTens |= 4;  // c
  if (b2 & 0x08) exactTens |= 8;  // d
  if (b3 & 0x10) exactTens |= 16; // e
  if (b5 & 0x10) exactTens |= 32; // f
  if (b4 & 0x10) exactTens |= 64; // g
  void tensMask;

  const onesMask = decode7Seg(b2, b3, b4, b5, 1);

  const dH = hundredsOne ? '1' : '0';
  const dT = DIGIT_PATTERNS[exactTens] ?? ' ';
  const dO = DIGIT_PATTERNS[onesMask] ?? ' ';
  const sevenSegText = hasCustomCols && (dT !== ' ' || dO !== ' ')
    ? `${hundredsOne ? '1' : '0'}${dT}${dO}`
    : '';
  void dH;

  // Real-time Controller A-D bar graphs in CGRAM 3 & 4 (only when cols 14..15 show glyphs 3 & 4)
  const barsActive = rawLine0[14] === 3 && rawLine0[15] === 4;
  const barA = barsActive ? countBarRows(cgram, 3, 0x18) : 0;
  const barB = barsActive ? countBarRows(cgram, 3, 0x03) : 0;
  const barC = barsActive ? countBarRows(cgram, 4, 0x18) : 0;
  const barD = barsActive ? countBarRows(cgram, 4, 0x03) : 0;

  const channelMask = ((cgram[7] & 0x1f)) | ((cgram[13] & 0x1f) << 5) | ((cgram[15] & 0x1f) << 10);

  return {
    sevenSegText,
    hundredsOne,
    tensSegments: exactTens,
    onesSegments: onesMask,
    isProg,
    isMix,
    isEdit,
    isMidi,
    isEdited,
    controllerBars: [barA, barB, barC, barD],
    hasCustomCols,
    channelMask,
  };
}
