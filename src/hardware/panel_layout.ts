import type { PanelButtonDef } from './panel.ts';

/**
 * Hardware-verified 6x6 Front Panel Button Matrix for the Alesis QS6.1 (v1.01 ROM).
 * Every (col, row) coordinate was dynamically verified by probing Port 4 strobe -> Port 3
 * readback against the live running H8/510 firmware.
 */

export const QS61_BUTTONS: Record<string, PanelButtonDef> = {
  // ---- Mode / Utility / Sequence ----
  PROG:       { id: 'PROG',       label: 'PROG',        subLabel: 'PROGRAM',  col: 3, row: 4, group: 'mode' },
  MIX:        { id: 'MIX',        label: 'MIX',         subLabel: 'MULTI',    col: 3, row: 5, group: 'mode' },
  EDIT:       { id: 'EDIT',       label: 'EDIT',        subLabel: 'SELECT',   col: 1, row: 0, group: 'mode' },
  STORE:      { id: 'STORE',      label: 'STORE',       subLabel: 'SAVE',     col: 1, row: 3, group: 'mode' },
  COMPARE:    { id: 'COMPARE',    label: 'COMPARE',     subLabel: 'ORIG',     col: 2, row: 0, group: 'mode' },
  SEQ_SELECT: { id: 'SEQ_SELECT', label: 'SEQ',         subLabel: 'SELECT',   col: 2, row: 1, group: 'mode' },
  SEQ_START:  { id: 'SEQ_START',  label: 'START',       subLabel: 'STOP',     col: 2, row: 2, group: 'mode' },

  // ---- Bank & Global / Navigation ----
  BANK_LEFT:  { id: 'BANK_LEFT',  label: '◄ BANK',      subLabel: 'PREV',     col: 0, row: 5, group: 'bank' },
  BANK_RIGHT: { id: 'BANK_RIGHT', label: 'BANK ►',      subLabel: 'GLOBAL',   col: 0, row: 4, group: 'bank' },
  PAGE_LEFT:  { id: 'PAGE_LEFT',  label: '◄ PAGE',      subLabel: '',         col: 1, row: 5, group: 'nav' },
  PAGE_RIGHT: { id: 'PAGE_RIGHT', label: 'PAGE ►',      subLabel: '',         col: 1, row: 2, group: 'nav' },
  VALUE_DOWN: { id: 'VALUE_DOWN', label: 'VALUE ▼',     subLabel: 'DEC / NO', col: 1, row: 4, group: 'nav' },
  VALUE_UP:   { id: 'VALUE_UP',   label: 'VALUE ▲',     subLabel: 'INC / YES',col: 1, row: 1, group: 'nav' },

  // ---- 0..9 Program / Edit Function Buttons ----
  NUM_0: { id: 'NUM_0', label: '0', subLabel: 'VOICE',    col: 0, row: 3, group: 'num' },
  NUM_1: { id: 'NUM_1', label: '1', subLabel: 'LEVEL',    col: 0, row: 2, group: 'num' },
  NUM_2: { id: 'NUM_2', label: '2', subLabel: 'PITCH',    col: 0, row: 1, group: 'num' },
  NUM_3: { id: 'NUM_3', label: '3', subLabel: 'FILTER',   col: 0, row: 0, group: 'num' },
  NUM_4: { id: 'NUM_4', label: '4', subLabel: 'AMP',      col: 4, row: 0, group: 'num' },
  NUM_5: { id: 'NUM_5', label: '5', subLabel: 'RANGE',    col: 4, row: 1, group: 'num' },
  NUM_6: { id: 'NUM_6', label: '6', subLabel: 'MOD 1-3',  col: 4, row: 2, group: 'num' },
  NUM_7: { id: 'NUM_7', label: '7', subLabel: 'MOD 4-6',  col: 4, row: 3, group: 'num' },
  NUM_8: { id: 'NUM_8', label: '8', subLabel: 'LFO',      col: 4, row: 4, group: 'num' },
  NUM_9: { id: 'NUM_9', label: '9', subLabel: 'ENV',      col: 4, row: 5, group: 'num' },

  // ---- 00..120 Sound Group / Tens Selection Buttons ----
  GRP_00:  { id: 'GRP_00',  label: '00',  subLabel: 'PIANO',    col: 3, row: 3, group: 'sound' },
  GRP_10:  { id: 'GRP_10',  label: '10',  subLabel: 'BASS',     col: 5, row: 0, group: 'sound' },
  GRP_20:  { id: 'GRP_20',  label: '20',  subLabel: 'STRINGS',  col: 5, row: 1, group: 'sound' },
  GRP_30:  { id: 'GRP_30',  label: '30',  subLabel: 'BRASS',    col: 5, row: 2, group: 'sound' },
  GRP_40:  { id: 'GRP_40',  label: '40',  subLabel: 'WDWIND',   col: 5, row: 3, group: 'sound' },
  GRP_50:  { id: 'GRP_50',  label: '50',  subLabel: 'VOICE',    col: 5, row: 4, group: 'sound' },
  GRP_60:  { id: 'GRP_60',  label: '60',  subLabel: 'SYN PAD',  col: 5, row: 5, group: 'sound' },
  GRP_70:  { id: 'GRP_70',  label: '70',  subLabel: 'CLAV/KY',  col: 3, row: 2, group: 'sound' },
  GRP_80:  { id: 'GRP_80',  label: '80',  subLabel: 'RHYTHM',   col: 3, row: 1, group: 'sound' },
  GRP_90:  { id: 'GRP_90',  label: '90',  subLabel: 'PERC',     col: 3, row: 0, group: 'sound' },
  GRP_100: { id: 'GRP_100', label: '100', subLabel: 'LEAD',     col: 2, row: 5, group: 'sound' },
  GRP_110: { id: 'GRP_110', label: '110', subLabel: 'SYNTH',    col: 2, row: 4, group: 'sound' },
  GRP_120: { id: 'GRP_120', label: '120', subLabel: 'DRUMS',    col: 2, row: 3, group: 'sound' },
};

export const QS61_BUTTON_LIST: PanelButtonDef[] = Object.values(QS61_BUTTONS);
