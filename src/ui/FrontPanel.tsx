import React from 'react';
import type { LcdSnapshot } from '../hardware/hd44780.ts';
import type { PanelButtonDef } from '../hardware/panel.ts';
import { QS61_BUTTONS } from '../hardware/panel_layout.ts';
import { decodeQs61LcdGlass } from '../hardware/lcd_segments.ts';
import { LcdDisplay } from './LcdDisplay.tsx';

export interface SliderValues {
  master: number;
  a: number;
  b: number;
  c: number;
  d: number;
  pitch: number;
  mod: number;
  sustain: boolean;
}

interface FrontPanelProps {
  lcd: LcdSnapshot;
  romLoaded: boolean;
  sliders: SliderValues;
  pressedButtonId: string | null;
  onButtonDown: (btn: PanelButtonDef) => void;
  onButtonUp: (btn: PanelButtonDef) => void;
  onSliderChange: (key: keyof SliderValues, val: number | boolean) => void;
}

interface VerticalFaderProps {
  label: string;
  subLabel?: string;
  value: number;
  accent?: boolean;
  onChange: (v: number) => void;
}

const VerticalFader: React.FC<VerticalFaderProps> = ({ label, subLabel, value, accent, onChange }) => {
  const handlePointer = (e: React.PointerEvent<HTMLDivElement>) => {
    const rect = e.currentTarget.getBoundingClientRect();
    const y = Math.max(0, Math.min(1, 1 - (e.clientY - rect.top) / rect.height));
    onChange(y);
  };

  return (
    <div className="qs-fader-unit">
      <div className="qs-fader-top-label">{label}</div>
      <div
        className={`qs-fader-track ${accent ? 'is-accent' : ''}`}
        role="slider"
        aria-label={label}
        aria-valuemin={0}
        aria-valuemax={127}
        aria-valuenow={Math.round(value * 127)}
        onPointerDown={(e) => {
          e.currentTarget.setPointerCapture(e.pointerId);
          handlePointer(e);
        }}
        onPointerMove={(e) => {
          if (e.buttons & 1) handlePointer(e);
        }}
        onDoubleClick={() => onChange(label === 'VOLUME' ? 0.85 : 0)}
      >
        <div className="qs-fader-slot" />
        <div className="qs-fader-ticks">
          {Array.from({ length: 9 }).map((_, i) => (
            <span key={i} className="qs-fader-tick" />
          ))}
        </div>
        <div className="qs-fader-cap" style={{ bottom: `calc(${value} * (100% - 24px))` }}>
          <div className="qs-fader-cap-line" />
        </div>
      </div>
      <div className="qs-fader-sub">{subLabel ?? Math.round(value * 127)}</div>
    </div>
  );
};

interface WheelProps {
  label: string;
  value: number;
  springReturn?: boolean;
  onChange: (v: number) => void;
}

const SynthWheel: React.FC<WheelProps> = ({ label, value, springReturn, onChange }) => {
  const update = (e: React.PointerEvent<HTMLDivElement>) => {
    const rect = e.currentTarget.getBoundingClientRect();
    const y = Math.max(0, Math.min(1, 1 - (e.clientY - rect.top) / rect.height));
    onChange(y);
  };

  return (
    <div className="qs-wheel-unit">
      <div
        className="qs-wheel-housing"
        role="slider"
        aria-label={label}
        aria-valuemin={0}
        aria-valuemax={127}
        aria-valuenow={Math.round(value * 127)}
        onPointerDown={(e) => {
          e.currentTarget.setPointerCapture(e.pointerId);
          update(e);
        }}
        onPointerMove={(e) => {
          if (e.buttons & 1) update(e);
        }}
        onPointerUp={() => {
          if (springReturn) onChange(0.5);
        }}
        onDoubleClick={() => onChange(springReturn ? 0.5 : 0)}
      >
        <div className="qs-wheel-barrel">
          <div className="qs-wheel-notch" style={{ bottom: `calc(${value * 82 + 9}% - 4px)` }} />
        </div>
      </div>
      <div className="qs-wheel-label">{label}</div>
    </div>
  );
};

export const FrontPanel: React.FC<FrontPanelProps> = ({
  lcd,
  romLoaded,
  sliders,
  pressedButtonId,
  onButtonDown,
  onButtonUp,
  onSliderChange,
}) => {
  const glass = decodeQs61LcdGlass(lcd.rawCodes[0], lcd.rawCodes[1], lcd.cgram);

  const renderBtn = (key: keyof typeof QS61_BUTTONS, opts?: { led?: boolean; ledColor?: 'green' | 'amber' | 'red'; wide?: boolean; accent?: boolean }) => {
    const btn = QS61_BUTTONS[key];
    const isPressed = pressedButtonId === btn.id;
    return (
      <div key={btn.id} className={`qs-btn-cell ${opts?.wide ? 'is-wide' : ''}`}>
        {opts?.led !== undefined && (
          <div className={`qs-led ${opts.led ? 'is-lit' : ''} led-${opts.ledColor ?? 'green'}`} />
        )}
        <button
          type="button"
          className={`qs-hw-btn ${isPressed ? 'is-pressed' : ''} ${opts?.accent ? 'is-accent' : ''}`}
          onPointerDown={(e) => {
            e.preventDefault();
            e.currentTarget.setPointerCapture(e.pointerId);
            onButtonDown(btn);
          }}
          onPointerUp={() => onButtonUp(btn)}
          onPointerCancel={() => onButtonUp(btn)}
          data-testid={`btn-${btn.id}`}
        >
          <span className="qs-btn-top">{btn.label}</span>
        </button>
        <span className="qs-btn-sub">{btn.subLabel || '\u00A0'}</span>
      </div>
    );
  };

  return (
    <div className="qs-front-panel">
      {/* Top Alesis Branding Header Strip */}
      <div className="qs-panel-header">
        <div className="qs-brand-left">
          <span className="qs-alesis-logo">ALESIS</span>
          <span className="qs-model-badge">QS6.1</span>
          <span className="qs-model-subtitle">64 VOICE EXPANDABLE SYNTHESIZER</span>
        </div>
        <div className="qs-accent-stripe" />
        <div className="qs-brand-right">
          <span className="qs-chip-spec">H8/510 · 16MB S+S · 4-BUS QUADRAVERB FX</span>
        </div>
      </div>

      {/* Main 3-Column Front Panel Deck */}
      <div className="qs-panel-deck">
        {/* LEFT SECTION: Master Vol + 4 Real-Time Sliders A-D + Pitch/Mod Wheels */}
        <div className="qs-section-left">
          <div className="qs-sliders-row">
            <VerticalFader
              label="VOLUME"
              subLabel="MASTER"
              value={sliders.master}
              accent
              onChange={(v) => onSliderChange('master', v)}
            />
            <div className="qs-slider-divider" />
            <VerticalFader label="CTRL A" value={sliders.a} onChange={(v) => onSliderChange('a', v)} />
            <VerticalFader label="CTRL B" value={sliders.b} onChange={(v) => onSliderChange('b', v)} />
            <VerticalFader label="CTRL C" value={sliders.c} onChange={(v) => onSliderChange('c', v)} />
            <VerticalFader
              label="CTRL D"
              subLabel="EDIT VAL"
              value={sliders.d}
              onChange={(v) => onSliderChange('d', v)}
            />
          </div>

          <div className="qs-wheels-row">
            <SynthWheel label="PITCH" value={sliders.pitch} springReturn onChange={(v) => onSliderChange('pitch', v)} />
            <SynthWheel label="MOD" value={sliders.mod} onChange={(v) => onSliderChange('mod', v)} />
            <button
              type="button"
              className={`qs-sustain-btn ${sliders.sustain ? 'is-on' : ''}`}
              onPointerDown={() => onSliderChange('sustain', !sliders.sustain)}
              title="Toggle Sustain Pedal (Port 4 bit 7)"
            >
              <span className={`qs-led ${sliders.sustain ? 'is-lit' : ''} led-amber`} />
              <span>SUSTAIN</span>
              <span className="qs-btn-sub">HOLD</span>
            </button>
          </div>
        </div>

        {/* CENTER SECTION: Custom Backlit LCD + Mode/Edit/Bank/Nav Controls */}
        <div className="qs-section-center">
          <LcdDisplay lcd={lcd} romLoaded={romLoaded} />

          <div className="qs-center-controls">
            <div className="qs-control-group">
              <div className="qs-group-title">MODE / UTILITY</div>
              <div className="qs-btn-row">
                {renderBtn('PROG', { led: romLoaded && glass.isProg, ledColor: 'green' })}
                {renderBtn('MIX', { led: romLoaded && glass.isMix, ledColor: 'green' })}
                {renderBtn('EDIT', { led: romLoaded && glass.isEdit, ledColor: 'red', accent: true })}
                {renderBtn('STORE', { accent: true })}
                {renderBtn('COMPARE')}
                {renderBtn('SEQ_SELECT')}
                {renderBtn('SEQ_START')}
              </div>
            </div>

            <div className="qs-control-group">
              <div className="qs-group-title">BANK / PAGE / VALUE</div>
              <div className="qs-btn-row">
                {renderBtn('BANK_LEFT')}
                {renderBtn('BANK_RIGHT')}
                <div className="qs-btn-spacer" />
                {renderBtn('PAGE_LEFT')}
                {renderBtn('PAGE_RIGHT')}
                <div className="qs-btn-spacer" />
                {renderBtn('VALUE_DOWN')}
                {renderBtn('VALUE_UP')}
              </div>
            </div>
          </div>
        </div>

        {/* RIGHT SECTION: 00-120 Sound Groups + 0-9 Program / Edit Matrix */}
        <div className="qs-section-right">
          <div className="qs-control-group">
            <div className="qs-group-title">SOUND GROUPS / BANK TENS (00 – 120)</div>
            <div className="qs-grid-groups">
              {renderBtn('GRP_00')}
              {renderBtn('GRP_10')}
              {renderBtn('GRP_20')}
              {renderBtn('GRP_30')}
              {renderBtn('GRP_40')}
              {renderBtn('GRP_50')}
              {renderBtn('GRP_60')}
              {renderBtn('GRP_70')}
              {renderBtn('GRP_80')}
              {renderBtn('GRP_90')}
              {renderBtn('GRP_100')}
              {renderBtn('GRP_110')}
              {renderBtn('GRP_120')}
            </div>
          </div>

          <div className="qs-control-group">
            <div className="qs-group-title">PROGRAM SELECT / EDIT FUNCTIONS (0 – 9)</div>
            <div className="qs-grid-nums">
              {renderBtn('NUM_0')}
              {renderBtn('NUM_1')}
              {renderBtn('NUM_2')}
              {renderBtn('NUM_3')}
              {renderBtn('NUM_4')}
              {renderBtn('NUM_5')}
              {renderBtn('NUM_6')}
              {renderBtn('NUM_7')}
              {renderBtn('NUM_8')}
              {renderBtn('NUM_9')}
            </div>
          </div>
        </div>
      </div>
    </div>
  );
};
