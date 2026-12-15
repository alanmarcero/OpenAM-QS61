import React, { useCallback, useEffect, useRef, useState } from 'react';
import { Qs61Machine, type Qs61Snapshot } from '../hardware/qs61_board.ts';
import { QS61_BUTTONS } from '../hardware/panel_layout.ts';
import type { PanelButtonDef } from '../hardware/panel.ts';
import { Qs61RuntimeEngine, unpackRomFile } from '../audio/audio_engine.ts';
import { FrontPanel, type SliderValues } from './FrontPanel.tsx';
import { Keyboard } from './Keyboard.tsx';
import { Debugger } from './Debugger.tsx';

const QWERTY_MAP: Record<string, number> = {
  z: 48, s: 49, x: 50, d: 51, c: 52, v: 53, g: 54, b: 55, h: 56, n: 57, j: 58, m: 59,
  q: 60, '2': 61, w: 62, '3': 63, e: 64, r: 65, '5': 66, t: 67, '6': 68, y: 69, '7': 70, u: 71, i: 72,
  '9': 73, o: 74, '0': 75, p: 76,
};

declare global {
  interface Window {
    __qs61?: {
      machine: Qs61Machine;
      engine: Qs61RuntimeEngine;
    };
  }
}

export const App: React.FC = () => {
  const machineRef = useRef<Qs61Machine | null>(null);
  const engineRef = useRef<Qs61RuntimeEngine | null>(null);

  if (!machineRef.current) {
    machineRef.current = new Qs61Machine();
    engineRef.current = new Qs61RuntimeEngine(machineRef.current);
  }

  const [snap, setSnap] = useState<Qs61Snapshot>(() => machineRef.current!.snapshot());
  const [romName, setRomName] = useState<string>('');
  const [sampleRomName, setSampleRomName] = useState<string>('');
  const [audioOn, setAudioOn] = useState(false);
  const [showDebugger, setShowDebugger] = useState(true);
  const [midiDevices, setMidiDevices] = useState<string[]>([]);
  const [activeNotes, setActiveNotes] = useState<Set<number>>(() => new Set());
  const [pressedBtn, setPressedBtn] = useState<string | null>(null);
  const [statusMsg, setStatusMsg] = useState<string>('Drop Alesis_QS6.1_v1.01_1C56.bin (or .zip) anywhere to power on');
  const [dragActive, setDragActive] = useState(false);

  const [sliders, setSliders] = useState<SliderValues>({
    master: 0.85,
    a: 0.0,
    b: 0.0,
    c: 0.0,
    d: 0.5,
    pitch: 0.5,
    mod: 0.0,
    sustain: false,
  });

  const romInputRef = useRef<HTMLInputElement | null>(null);
  const sromInputRef = useRef<HTMLInputElement | null>(null);

  useEffect(() => {
    const machine = machineRef.current!;
    const engine = engineRef.current!;
    window.__qs61 = { machine, engine };

    engine.startLoop();
    void engine.initWebMidi((names) => setMidiDevices(names));

    const uiTimer = window.setInterval(() => {
      setSnap(machine.snapshot());
    }, 33); // ~30 fps live UI & hardware inspector refresh

    return () => {
      window.clearInterval(uiTimer);
      engine.destroy();
    };
  }, []);

  const ensureAudio = useCallback(async () => {
    const engine = engineRef.current!;
    if (!engine.audioRunning) {
      const ok = await engine.enableAudio();
      setAudioOn(ok);
    }
  }, []);

  const handleLoadFirmware = useCallback(async (file: File) => {
    try {
      const { name, bytes } = await unpackRomFile(file);
      const machine = machineRef.current!;
      const info = machine.loadRom(bytes);

      // Fast-forward hardware power-on boot (~900ms simulated time) so SRAM & FX microcode initialize instantly
      machine.runMs(900);
      // Select Preset 1 #000 (TrueStereo) like a battery-backed factory QS6.1
      const num0 = QS61_BUTTONS.NUM_0;
      machine.setButton(num0.col, num0.row, true);
      machine.runMs(70);
      machine.setButton(num0.col, num0.row, false);
      machine.runMs(120);

      setRomName(name);
      setStatusMsg(
        `Powered ON · ${name} (CS: 0x${info.checksum.toString(16).toUpperCase().padStart(4, '0')}${info.wasByteSwapped ? ', 16-bit word-swapped' : ''}) · ${machine.soundRom.virtualWaveCount} Virtual SROM waves ready`
      );
      setSnap(machine.snapshot());
    } catch (err) {
      setStatusMsg(`ROM load failed: ${err instanceof Error ? err.message : String(err)}`);
    }
  }, []);

  const handleLoadSampleRom = useCallback(async (file: File) => {
    try {
      const { name, bytes } = await unpackRomFile(file);
      const machine = machineRef.current!;
      machine.loadSampleRom(bytes, false);
      setSampleRomName(name);
      setStatusMsg(`Loaded External 16-bit Sound ROM: ${name} (${(bytes.length / (1024 * 1024)).toFixed(1)} MB)`);
      setSnap(machine.snapshot());
    } catch (err) {
      setStatusMsg(`Sample ROM load failed: ${err instanceof Error ? err.message : String(err)}`);
    }
  }, []);

  const handleToggleAudio = useCallback(async () => {
    const ok = await engineRef.current!.toggleAudio();
    setAudioOn(ok);
  }, []);

  const handleButtonDown = useCallback((btn: PanelButtonDef) => {
    void ensureAudio();
    setPressedBtn(btn.id);
    machineRef.current!.setButton(btn.col, btn.row, true);
  }, [ensureAudio]);

  const handleButtonUp = useCallback((btn: PanelButtonDef) => {
    setPressedBtn((cur) => (cur === btn.id ? null : cur));
    machineRef.current!.setButton(btn.col, btn.row, false);
  }, []);

  const handleSliderChange = useCallback((key: keyof SliderValues, val: number | boolean) => {
    void ensureAudio();
    const p = machineRef.current!.panel;
    setSliders((prev) => ({ ...prev, [key]: val }));
    switch (key) {
      case 'master': p.masterVolume = val as number; break;
      case 'a': p.sliderA = val as number; break;
      case 'b': p.sliderB = val as number; break;
      case 'c': p.sliderC = val as number; break;
      case 'd': p.sliderD = val as number; break;
      case 'pitch': p.pitchWheel = val as number; break;
      case 'mod': p.modWheel = val as number; break;
      case 'sustain': p.sustainPedal = val as boolean; break;
    }
  }, [ensureAudio]);

  const handleNoteOn = useCallback((midiNote: number, velocity = 108) => {
    void ensureAudio();
    const m = machineRef.current!;
    if (!m.romLoaded) return;
    m.keyDown(midiNote, velocity);
    setActiveNotes((prev) => {
      const next = new Set(prev);
      next.add(midiNote);
      return next;
    });
  }, [ensureAudio]);

  const handleNoteOff = useCallback((midiNote: number) => {
    const m = machineRef.current!;
    if (!m.romLoaded) return;
    m.keyUp(midiNote, 64);
    setActiveNotes((prev) => {
      if (!prev.has(midiNote)) return prev;
      const next = new Set(prev);
      next.delete(midiNote);
      return next;
    });
  }, []);

  // QWERTY computer keyboard -> Alesis Keyscan ASIC
  useEffect(() => {
    const heldKeys = new Set<string>();
    const onKeyDown = (e: KeyboardEvent) => {
      if (e.repeat || e.metaKey || e.ctrlKey || e.altKey) return;
      if ((e.target as HTMLElement)?.tagName === 'INPUT') return;
      const note = QWERTY_MAP[e.key.toLowerCase()];
      if (note !== undefined && !heldKeys.has(e.key.toLowerCase())) {
        heldKeys.add(e.key.toLowerCase());
        handleNoteOn(note, 108);
      }
    };
    const onKeyUp = (e: KeyboardEvent) => {
      const k = e.key.toLowerCase();
      const note = QWERTY_MAP[k];
      if (note !== undefined && heldKeys.has(k)) {
        heldKeys.delete(k);
        handleNoteOff(note);
      }
    };
    window.addEventListener('keydown', onKeyDown);
    window.addEventListener('keyup', onKeyUp);
    return () => {
      window.removeEventListener('keydown', onKeyDown);
      window.removeEventListener('keyup', onKeyUp);
    };
  }, [handleNoteOn, handleNoteOff]);

  // Audition a lush 4-note Cmaj9 arpeggiated chord through the real Keyscan ASIC
  const handleAuditionChord = useCallback(() => {
    void ensureAudio();
    const m = machineRef.current!;
    if (!m.romLoaded) return;
    const notes = [48, 60, 64, 67, 71, 74];
    notes.forEach((n, i) => {
      window.setTimeout(() => handleNoteOn(n, 108 - i * 4), i * 55);
      window.setTimeout(() => handleNoteOff(n), 1150 + i * 35);
    });
  }, [ensureAudio, handleNoteOn, handleNoteOff]);

  const handleHardReset = useCallback(() => {
    const m = machineRef.current!;
    if (!m.romLoaded) return;
    m.reset(false);
    m.runMs(900);
    const num0 = QS61_BUTTONS.NUM_0;
    m.setButton(num0.col, num0.row, true);
    m.runMs(70);
    m.setButton(num0.col, num0.row, false);
    m.runMs(120);
    setActiveNotes(new Set());
    setSnap(m.snapshot());
    setStatusMsg('Hardware reset complete (cold SRAM re-initialized, Preset 1 #000 TrueStereo)');
  }, []);

  const handleDrop = useCallback((e: React.DragEvent) => {
    e.preventDefault();
    setDragActive(false);
    const file = e.dataTransfer.files?.[0];
    if (!file) return;
    if (file.size >= 4 * 1024 * 1024) {
      void handleLoadSampleRom(file);
    } else {
      void handleLoadFirmware(file);
    }
  }, [handleLoadFirmware, handleLoadSampleRom]);

  return (
    <div
      className={`qs-app-shell ${dragActive ? 'is-dragging' : ''}`}
      onDragOver={(e) => { e.preventDefault(); setDragActive(true); }}
      onDragLeave={() => setDragActive(false)}
      onDrop={handleDrop}
    >
      {/* Studio Top Toolbar */}
      <header className="qs-toolbar">
        <div className="qs-toolbar-left">
          <span className={`qs-power-dot ${snap.romLoaded ? 'on' : ''}`} />
          <h1 className="qs-toolbar-title">Alesis QS6.1 Hardware Emulator</h1>
          <span className="qs-toolbar-tag">H8/510 · SG ASIC · FX ASIC</span>
        </div>

        <div className="qs-toolbar-actions">
          <input
            ref={romInputRef}
            type="file"
            accept=".bin,.rom,.zip"
            style={{ display: 'none' }}
            data-testid="rom-file-input"
            onChange={(e) => {
              const f = e.target.files?.[0];
              if (f) void handleLoadFirmware(f);
              e.target.value = '';
            }}
          />
          <input
            ref={sromInputRef}
            type="file"
            accept=".bin,.rom,.img,.zip"
            style={{ display: 'none' }}
            onChange={(e) => {
              const f = e.target.files?.[0];
              if (f) void handleLoadSampleRom(f);
              e.target.value = '';
            }}
          />

          <button
            type="button"
            className="qs-tb-btn primary"
            onClick={() => romInputRef.current?.click()}
          >
            {romName ? `ROM: ${romName}` : 'Load Firmware ROM (.bin / .zip)'}
          </button>

          <button
            type="button"
            className="qs-tb-btn"
            onClick={() => sromInputRef.current?.click()}
            title="Optional: Load 16 MB hardware Sound ROM dump (.bin / .rom) to replace the built-in Virtual Sound ROM"
          >
            {sampleRomName ? `SROM: ${sampleRomName}` : '+ 16MB Sample ROM'}
          </button>

          <button
            type="button"
            className={`qs-tb-btn ${audioOn ? 'active' : ''}`}
            onClick={() => void handleToggleAudio()}
            disabled={!snap.romLoaded}
          >
            {audioOn ? 'Audio: ON (48 kHz)' : 'Enable Audio'}
          </button>

          <button
            type="button"
            className="qs-tb-btn"
            onClick={handleAuditionChord}
            disabled={!snap.romLoaded}
            data-testid="btn-audition"
          >
            Audition Chord
          </button>

          <button
            type="button"
            className="qs-tb-btn"
            onClick={handleHardReset}
            disabled={!snap.romLoaded}
          >
            Reset
          </button>

          <button
            type="button"
            className={`qs-tb-btn ${showDebugger ? 'active' : ''}`}
            onClick={() => setShowDebugger((s) => !s)}
            data-testid="btn-toggle-debugger"
          >
            Hardware Inspector
          </button>
        </div>
      </header>

      {/* Main Synthesizer Enclosure */}
      <main className="qs-synth-stage">
        <div className="qs-enclosure">
          <div className="qs-cheek qs-cheek-left" />
          <div className="qs-enclosure-body">
            <FrontPanel
              lcd={snap.lcd}
              romLoaded={snap.romLoaded}
              sliders={sliders}
              pressedButtonId={pressedBtn}
              onButtonDown={handleButtonDown}
              onButtonUp={handleButtonUp}
              onSliderChange={handleSliderChange}
            />
            <Keyboard
              activeNotes={activeNotes}
              onNoteOn={handleNoteOn}
              onNoteOff={handleNoteOff}
            />
          </div>
          <div className="qs-cheek qs-cheek-right" />
        </div>

        {/* Status Bar */}
        <div className="qs-status-strip">
          <span className="qs-status-text">{statusMsg}</span>
          <span className="qs-status-right">
            {midiDevices.length > 0 ? `Web MIDI: ${midiDevices.join(', ')}` : 'QWERTY Keys: Z–M (C3–B3) · Q–I (C4–C5)'}
          </span>
        </div>

        {/* Live Silicon Hardware Inspector */}
        {showDebugger && (
          <Debugger
            snap={snap}
            scopeSamples={engineRef.current!.scopeSamples}
          />
        )}
      </main>
    </div>
  );
};
