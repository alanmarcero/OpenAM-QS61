import React, { useRef, useState } from 'react';

interface KeyboardProps {
  activeNotes: Set<number>;
  onNoteOn: (midiNote: number, velocity: number) => void;
  onNoteOff: (midiNote: number) => void;
}

const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const IS_BLACK = [false, true, false, true, false, false, true, false, true, false, true, false];

// QWERTY hint overlay for C3..E5
const QWERTY_HINTS: Record<number, string> = {
  48: 'Z', 49: 'S', 50: 'X', 51: 'D', 52: 'C', 53: 'V', 54: 'G', 55: 'B', 56: 'H', 57: 'N', 58: 'J', 59: 'M',
  60: 'Q', 61: '2', 62: 'W', 63: '3', 64: 'E', 65: 'R', 66: '5', 67: 'T', 68: '6', 69: 'Y', 70: '7', 71: 'U', 72: 'I',
};

export const Keyboard: React.FC<KeyboardProps> = ({ activeNotes, onNoteOn, onNoteOff }) => {
  const [dragging, setDragging] = useState(false);
  const currentDragNote = useRef<number | null>(null);

  // Alesis QS6.1: 61 keys, C2 (MIDI 36) through C7 (MIDI 96)
  const whiteKeys: number[] = [];
  const blackKeys: Array<{ note: number; whiteIndex: number }> = [];

  for (let note = 36; note <= 96; note++) {
    const pc = note % 12;
    if (IS_BLACK[pc]) {
      blackKeys.push({ note, whiteIndex: whiteKeys.length - 1 });
    } else {
      whiteKeys.push(note);
    }
  }

  const calcVelocity = (e: React.PointerEvent<HTMLButtonElement>): number => {
    const rect = e.currentTarget.getBoundingClientRect();
    const frac = Math.max(0.15, Math.min(1.0, (e.clientY - rect.top) / rect.height));
    return Math.round(40 + frac * 87);
  };

  const handleDown = (note: number, e: React.PointerEvent<HTMLButtonElement>) => {
    e.preventDefault();
    setDragging(true);
    currentDragNote.current = note;
    onNoteOn(note, calcVelocity(e));
  };

  const handleEnter = (note: number, e: React.PointerEvent<HTMLButtonElement>) => {
    if (!dragging) return;
    if (currentDragNote.current !== null && currentDragNote.current !== note) {
      onNoteOff(currentDragNote.current);
    }
    if (currentDragNote.current !== note) {
      currentDragNote.current = note;
      onNoteOn(note, calcVelocity(e));
    }
  };

  const handleUp = () => {
    if (currentDragNote.current !== null) {
      onNoteOff(currentDragNote.current);
      currentDragNote.current = null;
    }
    setDragging(false);
  };

  const whiteCount = whiteKeys.length; // 36 white keys

  return (
    <div
      className="qs-keybed-wrap"
      onPointerUp={handleUp}
      onPointerLeave={handleUp}
    >
      <div className="qs-keybed-felt" />
      <div className="qs-keybed" role="group" aria-label="Alesis QS6.1 61-key Velocity Keyboard (C2-C7)">
        {whiteKeys.map((note) => {
          const isC = note % 12 === 0;
          const oct = Math.floor(note / 12) - 1;
          const active = activeNotes.has(note);
          const hint = QWERTY_HINTS[note];
          return (
            <button
              key={note}
              type="button"
              className={`qs-key-white ${active ? 'is-active' : ''}`}
              style={{ width: `${100 / whiteCount}%` }}
              onPointerDown={(e) => handleDown(note, e)}
              onPointerEnter={(e) => handleEnter(note, e)}
              aria-label={`${NOTE_NAMES[note % 12]}${oct}`}
            >
              {hint && <span className="qs-key-hint">{hint}</span>}
              {isC && <span className="qs-key-oct">C{oct}</span>}
            </button>
          );
        })}

        {blackKeys.map(({ note, whiteIndex }) => {
          const active = activeNotes.has(note);
          const leftPct = ((whiteIndex + 0.68) / whiteCount) * 100;
          const widthPct = (0.64 / whiteCount) * 100;
          const hint = QWERTY_HINTS[note];
          return (
            <button
              key={note}
              type="button"
              className={`qs-key-black ${active ? 'is-active' : ''}`}
              style={{ left: `${leftPct}%`, width: `${widthPct}%` }}
              onPointerDown={(e) => handleDown(note, e)}
              onPointerEnter={(e) => handleEnter(note, e)}
              aria-label={`${NOTE_NAMES[note % 12]}${Math.floor(note / 12) - 1}`}
            >
              {hint && <span className="qs-key-hint-black">{hint}</span>}
            </button>
          );
        })}
      </div>
    </div>
  );
};
