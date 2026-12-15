import { Qs61Machine, AUDIO_SAMPLE_RATE } from '../hardware/qs61_board.ts';

/**
 * Browser-side Zip/Binary ROM loader + Real-Time AudioWorklet Engine + Web MIDI Bridge
 */

/** Extract the first .bin/.rom entry from a ZIP file in-browser using native DecompressionStream */
export async function unpackRomFile(file: File): Promise<{ name: string; bytes: Uint8Array }> {
  const buf = await file.arrayBuffer();
  const u8 = new Uint8Array(buf);

  // Check ZIP magic "PK\x03\x04"
  if (u8.length > 30 && u8[0] === 0x50 && u8[1] === 0x4b && u8[2] === 0x03 && u8[3] === 0x04) {
    const view = new DataView(buf);
    let offset = 0;
    while (offset + 30 < u8.length && view.getUint32(offset, true) === 0x04034b50) {
      const compMethod = view.getUint16(offset + 8, true);
      const compSize = view.getUint32(offset + 18, true);
      const nameLen = view.getUint16(offset + 26, true);
      const extraLen = view.getUint16(offset + 28, true);
      const name = new TextDecoder().decode(u8.subarray(offset + 30, offset + 30 + nameLen));
      const dataStart = offset + 30 + nameLen + extraLen;
      const compData = u8.subarray(dataStart, dataStart + compSize);

      if (!name.endsWith('/')) {
        if (compMethod === 0) {
          return { name, bytes: new Uint8Array(compData) };
        }
        if (compMethod === 8 && typeof DecompressionStream !== 'undefined') {
          const ds = new DecompressionStream('deflate-raw');
          const writer = ds.writable.getWriter();
          writer.write(compData);
          writer.close();
          const outBuf = await new Response(ds.readable).arrayBuffer();
          return { name, bytes: new Uint8Array(outBuf) };
        }
        throw new Error(`Unsupported ZIP compression method ${compMethod}`);
      }
      offset = dataStart + compSize;
    }
    throw new Error('No ROM binary found inside ZIP archive');
  }

  return { name: file.name, bytes: u8 };
}

const WORKLET_CODE = `
class Qs61RingProcessor extends AudioWorkletProcessor {
  constructor() {
    super();
    this.cap = 16384; // stereo frames
    this.bufL = new Float32Array(this.cap);
    this.bufR = new Float32Array(this.cap);
    this.readPos = 0;
    this.writePos = 0;
    this.port.onmessage = (e) => {
      const interleaved = e.data;
      const frames = interleaved.length >> 1;
      for (let i = 0; i < frames; i++) {
        const next = (this.writePos + 1) & (this.cap - 1);
        if (next === this.readPos) break;
        this.bufL[this.writePos] = interleaved[i * 2];
        this.bufR[this.writePos] = interleaved[i * 2 + 1];
        this.writePos = next;
      }
    };
  }
  process(_inputs, outputs) {
    const out = outputs[0];
    if (!out || out.length === 0) return true;
    const outL = out[0];
    const outR = out[1] || out[0];
    for (let i = 0; i < outL.length; i++) {
      if (this.readPos !== this.writePos) {
        outL[i] = this.bufL[this.readPos];
        outR[i] = this.bufR[this.readPos];
        this.readPos = (this.readPos + 1) & (this.cap - 1);
      } else {
        outL[i] = 0;
        outR[i] = 0;
      }
    }
    return true;
  }
}
registerProcessor('qs61-ring-processor', Qs61RingProcessor);
`;

export class Qs61RuntimeEngine {
  public readonly machine: Qs61Machine;
  public audioRunning = false;
  public midiInputs: string[] = [];
  public scopeSamples = new Float32Array(512); // mono oscilloscope ring for UI

  private audioCtx: AudioContext | null = null;
  private workletNode: AudioWorkletNode | null = null;
  private timerId: number | null = null;
  private lastTickMs = 0;
  private frameAccumulator = 0;
  private scopePos = 0;

  constructor(machine: Qs61Machine) {
    this.machine = machine;
  }

  /** Start simulation clock (runs real-time even before AudioContext is unlocked) */
  startLoop(): void {
    if (this.timerId !== null) return;
    this.lastTickMs = performance.now();
    this.frameAccumulator = 0;

    this.timerId = window.setInterval(() => {
      const now = performance.now();
      const dtMs = Math.min(40, Math.max(0, now - this.lastTickMs));
      this.lastTickMs = now;
      if (!this.machine.romLoaded) return;

      this.frameAccumulator += (dtMs / 1000) * AUDIO_SAMPLE_RATE;
      const frames = Math.min(2048, Math.floor(this.frameAccumulator));
      if (frames < 64) return;
      this.frameAccumulator -= frames;

      const interleaved = new Float32Array(frames * 2);
      this.machine.renderAudio(interleaved, frames);

      // Update oscilloscope ring (downsampled 2:1)
      for (let i = 0; i < frames; i += 2) {
        this.scopeSamples[this.scopePos] = (interleaved[i * 2] + interleaved[i * 2 + 1]) * 0.5;
        this.scopePos = (this.scopePos + 1) & 511;
      }

      if (this.workletNode && this.audioCtx && this.audioCtx.state === 'running') {
        this.workletNode.port.postMessage(interleaved, [interleaved.buffer]);
      }
    }, 10);
  }

  stopLoop(): void {
    if (this.timerId !== null) {
      window.clearInterval(this.timerId);
      this.timerId = null;
    }
  }

  async enableAudio(): Promise<boolean> {
    try {
      if (!this.audioCtx) {
        this.audioCtx = new AudioContext({ sampleRate: AUDIO_SAMPLE_RATE, latencyHint: 'interactive' });
        const blob = new Blob([WORKLET_CODE], { type: 'application/javascript' });
        const url = URL.createObjectURL(blob);
        await this.audioCtx.audioWorklet.addModule(url);
        URL.revokeObjectURL(url);
        this.workletNode = new AudioWorkletNode(this.audioCtx, 'qs61-ring-processor', {
          numberOfInputs: 0,
          numberOfOutputs: 1,
          outputChannelCount: [2],
        });
        this.workletNode.connect(this.audioCtx.destination);
      }
      if (this.audioCtx.state === 'suspended') {
        await this.audioCtx.resume();
      }
      this.audioRunning = this.audioCtx.state === 'running';
      return this.audioRunning;
    } catch {
      this.audioRunning = false;
      return false;
    }
  }

  async toggleAudio(): Promise<boolean> {
    if (this.audioCtx && this.audioCtx.state === 'running') {
      await this.audioCtx.suspend();
      this.audioRunning = false;
      return false;
    }
    return this.enableAudio();
  }

  async initWebMidi(onDevicesChanged?: (names: string[]) => void): Promise<string[]> {
    if (!('requestMIDIAccess' in navigator)) return [];
    try {
      const access = await navigator.requestMIDIAccess({ sysex: true });
      const bindInputs = () => {
        const names: string[] = [];
        access.inputs.forEach((input) => {
          names.push(input.name || 'MIDI Device');
          input.onmidimessage = (ev) => {
            if (ev.data && ev.data.length > 0) {
              this.machine.sendMidi(ev.data);
            }
          };
        });
        this.midiInputs = names;
        if (onDevicesChanged) onDevicesChanged(names);
      };
      bindInputs();
      access.onstatechange = bindInputs;
      return this.midiInputs;
    } catch {
      return [];
    }
  }

  destroy(): void {
    this.stopLoop();
    if (this.workletNode) {
      this.workletNode.disconnect();
      this.workletNode = null;
    }
    if (this.audioCtx) {
      void this.audioCtx.close();
      this.audioCtx = null;
    }
  }
}
