import React, { useEffect, useRef } from 'react';
import type { Qs61Snapshot } from '../hardware/qs61_board.ts';

interface DebuggerProps {
  snap: Qs61Snapshot;
  scopeSamples: Float32Array;
}

const h2 = (v: number) => (v & 0xff).toString(16).toUpperCase().padStart(2, '0');
const h4 = (v: number) => (v & 0xffff).toString(16).toUpperCase().padStart(4, '0');
const h6 = (v: number) => (v & 0xffffff).toString(16).toUpperCase().padStart(6, '0');

export const Debugger: React.FC<DebuggerProps> = ({ snap, scopeSamples }) => {
  const scopeRef = useRef<HTMLCanvasElement | null>(null);

  useEffect(() => {
    const canvas = scopeRef.current;
    if (!canvas) return;
    const ctx = canvas.getContext('2d');
    if (!ctx) return;

    const w = canvas.width;
    const h = canvas.height;
    ctx.fillStyle = '#090d12';
    ctx.fillRect(0, 0, w, h);

    // Subtle oscilloscope graticule
    ctx.strokeStyle = 'rgba(56, 189, 248, 0.12)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(0, h / 2);
    ctx.lineTo(w, h / 2);
    for (let x = w / 4; x < w; x += w / 4) {
      ctx.moveTo(x, 0);
      ctx.lineTo(x, h);
    }
    ctx.stroke();

    // Audio waveform
    ctx.strokeStyle = '#38bdf8';
    ctx.lineWidth = 1.6;
    ctx.beginPath();
    const len = scopeSamples.length;
    for (let i = 0; i < len; i++) {
      const x = (i / (len - 1)) * w;
      const y = h / 2 - Math.max(-1, Math.min(1, scopeSamples[i] * 1.8)) * (h * 0.44);
      if (i === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    }
    ctx.stroke();
  }, [snap.cpu.cycles, scopeSamples]);

  const { cpu, sg, fx } = snap;
  const srFlags = [
    cpu.sr & 0x8000 ? 'T' : '·',
    `I${(cpu.sr >> 8) & 7}`,
    cpu.sr & 8 ? 'N' : '·',
    cpu.sr & 4 ? 'Z' : '·',
    cpu.sr & 2 ? 'V' : '·',
    cpu.sr & 1 ? 'C' : '·',
  ].join(' ');

  const activeVoices = sg.voices.filter((v) => v.active && v.ampCur > 2);

  return (
    <div className="qs-debugger" data-testid="hardware-debugger">
      {/* Column 1: Hitachi H8/510 CPU & Live Disassembly */}
      <div className="qs-dbg-card">
        <div className="qs-dbg-header">
          <span>HITACHI H8/510 (HD6415108)</span>
          <span className="qs-dbg-pill">10 MHz φ · {(cpu.instructions / 1e6).toFixed(2)}M inst</span>
        </div>

        <div className="qs-reg-grid">
          <div><span className="reg-k">PC24</span> <span className="reg-v accent">0x{h6(cpu.pc24)}</span></div>
          <div><span className="reg-k">SR</span> <span className="reg-v">0x{h4(cpu.sr)} ({srFlags})</span></div>
          <div><span className="reg-k">PAGES</span> <span className="reg-v">CP:{h2(cpu.cp)} DP:{h2(cpu.dp)} EP:{h2(cpu.ep)} TP:{h2(cpu.tp)} BR:{h2(cpu.br)}</span></div>
          <div className="qs-reg-row">
            {cpu.r.map((val, i) => (
              <span key={i} className="qs-reg-item">
                <span className="reg-k">{i === 6 ? 'FP' : i === 7 ? 'SP' : `R${i}`}</span>
                <span className="reg-v">{h4(val)}</span>
              </span>
            ))}
          </div>
        </div>

        <div className="qs-disasm-box">
          {snap.disasm.slice(0, 8).map((line, i) => (
            <div key={`${line.addr}-${i}`} className={`qs-disasm-line ${i === 0 ? 'is-pc' : ''}`}>
              <span className="da-addr">{h6(line.addr)}</span>
              <span className="da-bytes">{line.bytes}</span>
              <span className="da-text">{line.text}</span>
            </div>
          ))}
        </div>
      </div>

      {/* Column 2: Alesis 64-Voice SG ASIC Monitor */}
      <div className="qs-dbg-card">
        <div className="qs-dbg-header">
          <span>ALESIS SG ASIC (64 VOICES)</span>
          <span className="qs-dbg-pill">{sg.activeCount} / 64 ACTIVE · {sg.totalCommandWrites.toLocaleString()} CMDS</span>
        </div>

        <div className="qs-voice-matrix" title="64 SG ASIC Hardware Voice Channels">
          {sg.voices.map((v) => {
            const level = v.active ? Math.min(1, v.ampCur / 32000) : 0;
            return (
              <div
                key={v.index}
                className={`qs-voice-cell ${level > 0.01 ? 'is-sounding' : v.active ? 'is-gated' : ''}`}
                style={{ '--v-lvl': level } as React.CSSProperties}
                title={`Voice ${v.index}: addr=0x${h6(v.startAddr)} inc=0x${h4(v.phaseInc)} filt=0x${h4(v.filterCur)} amp=0x${h4(v.ampCur)}`}
              >
                <span className="qs-voice-num">{v.index}</span>
                <div className="qs-voice-bar" style={{ width: `${Math.round(level * 100)}%` }} />
              </div>
            );
          })}
        </div>

        <div className="qs-voice-table">
          <div className="vt-head">
            <span>V#</span><span>ROM ADDR</span><span>PITCH</span><span>LPF</span><span>AMP</span><span>BUS</span>
          </div>
          {activeVoices.length === 0 ? (
            <div className="vt-empty">Play keys or click Audition Chord to inspect live SG ASIC voice registers</div>
          ) : (
            activeVoices.slice(0, 5).map((v) => (
              <div key={v.index} className="vt-row">
                <span>{v.index.toString().padStart(2, '0')}</span>
                <span>0x{h6(v.startAddr)}</span>
                <span>{(v.phaseInc / 16384).toFixed(3)}x</span>
                <span>{Math.round((1 - v.filterCur / 65535) * 100)}%</span>
                <span>{Math.round((v.ampCur / 65535) * 100)}%</span>
                <span>B{(v.routeReg >> 4) & 3}</span>
              </div>
            ))
          )}
        </div>
      </div>

      {/* Column 3: FX ASIC + Stereo Audio Scope + I/O */}
      <div className="qs-dbg-card">
        <div className="qs-dbg-header">
          <span>FX ASIC (QUADRAVERB) & AUDIO</span>
          <span className="qs-dbg-pill">{fx.microcodeUploads} DSP OPS · 48 kHz</span>
        </div>

        <canvas ref={scopeRef} width={320} height={88} className="qs-scope-canvas" />

        <div className="qs-meters-grid">
          <div className="qs-meter-row">
            <span>OUT L</span>
            <div className="qs-meter-track"><div className="qs-meter-fill" style={{ width: `${Math.min(100, sg.peakL * 140)}%` }} /></div>
          </div>
          <div className="qs-meter-row">
            <span>OUT R</span>
            <div className="qs-meter-track"><div className="qs-meter-fill" style={{ width: `${Math.min(100, sg.peakR * 140)}%` }} /></div>
          </div>
          {['BUS0 CHOR', 'BUS1 DLAY', 'BUS2 REVB', 'BUS3 OVDR'].map((name, i) => (
            <div key={name} className="qs-meter-row is-fx">
              <span>{name}</span>
              <div className="qs-meter-track">
                <div className="qs-meter-fill fx" style={{ width: `${Math.min(100, fx.busLevels[i] * 350)}%` }} />
              </div>
            </div>
          ))}
        </div>

        <div className="qs-io-footer">
          <span>ROM: {snap.romLoaded ? `0x${h4(snap.romChecksum)}` : 'NONE'}</span>
          <span>SROM: {snap.hasExternalSampleRom ? '16MB EXT' : 'VIRTUAL'}</span>
          <span>MIDI IN/OUT: {snap.midiInCount}/{snap.midiOutCount}</span>
        </div>
      </div>
    </div>
  );
};
