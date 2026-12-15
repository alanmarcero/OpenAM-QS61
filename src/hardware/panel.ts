/**
 * Alesis QS6.1 Front Panel Matrix (6x6 Buttons), Analog Controls (4-way muxed ADC),
 * Pedals, PCMCIA Status Pins, and Panel LED State.
 *
 * Button Matrix Hardware (verified from firmware 0x000F92..0x001159):
 *  - Port 4 (P4DR @ 0xFE87) outputs active-LOW column strobe on bits 0..5:
 *      0x7E -> Col 0, 0x7D -> Col 1, 0x7B -> Col 2, 0x77 -> Col 3, 0x6F -> Col 4, 0x5F -> Col 5
 *  - Port 3 (P3DR @ 0xFE86) bits 7..2 return active-LOW row state for rows 5..0:
 *      Firmware does NOT.B + SHLR x2 -> bit 0 = P3.2 (row 0) .. bit 5 = P3.7 (row 5).
 *  - Total: 6 columns x 6 rows = 36 front-panel buttons.
 *
 * Analog Multiplexer Hardware (verified from firmware 0x000EC8..0x000F8D):
 *  - Port 6 (P6DR @ 0xFE8B) bits 7..6 select analog mux channel 0..3:
 *      mux 0 (P6[7:6]=00): ADDRA = Slider C,  ADDRB = Pitch Wheel, ADDRD = Aftertouch
 *      mux 1 (P6[7:6]=01): ADDRA = Slider A
 *      mux 2 (P6[7:6]=10): ADDRA = Slider B,  ADDRB = Mod Wheel
 *      mux 3 (P6[7:6]=11): ADDRA = Slider D (Edit Value), ADDRB = Pedal 1
 *  - ADC values are 10-bit (0..1023).
 */

export interface PanelButtonDef {
  id: string;
  label: string;
  subLabel?: string;
  col: number; // 0..5
  row: number; // 0..5
  group: 'mode' | 'bank' | 'nav' | 'num' | 'sound' | 'edit';
}

export class Qs61Panel {
  // 6 columns, each a 6-bit mask (bit r = 1 means pressed)
  private buttonCols = new Uint8Array(6);

  // Port latch outputs written by H8/510 CPU
  public port3Out = 0x02;
  public port4Out = 0xff;
  public port5Out = 0x88;
  public port6Out = 0x0d;

  // Analog controls normalized 0.0 .. 1.0 (pitchWheel default 0.5 center)
  public sliderA = 0.0;
  public sliderB = 0.0;
  public sliderC = 0.0;
  public sliderD = 0.5; // Controller D / Edit Value
  public masterVolume = 0.85;
  public pitchWheel = 0.5; // 0.5 = center
  public modWheel = 0.0;
  public aftertouch = 0.0;
  public pedal1 = 0.0;
  public sustainPedal = false;

  // PCMCIA card presence (active-low or active-high verified from firmware)
  public cardAPresent = false;
  public cardBPresent = false;

  // Observed port writes for LED/hardware tracing
  public portWriteLog: Array<{ port: number; val: number }> = [];
  public ledState = 0;

  reset(): void {
    this.buttonCols.fill(0);
    this.port3Out = 0x02;
    this.port4Out = 0xff;
    this.port5Out = 0x88;
    this.port6Out = 0x0d;
    this.ledState = 0;
    this.portWriteLog.length = 0;
  }

  setButton(col: number, row: number, pressed: boolean): void {
    if (col < 0 || col >= 6 || row < 0 || row >= 6) return;
    const mask = 1 << row;
    if (pressed) this.buttonCols[col] |= mask;
    else this.buttonCols[col] &= ~mask;
  }

  isButtonPressed(col: number, row: number): boolean {
    if (col < 0 || col >= 6 || row < 0 || row >= 6) return false;
    return (this.buttonCols[col] & (1 << row)) !== 0;
  }

  clearAllButtons(): void {
    this.buttonCols.fill(0);
  }

  /** Called when CPU reads Port 1..8 */
  readPort(portNum: number): number {
    switch (portNum) {
      case 3: {
        // Button matrix rows on bits 7..2 (active LOW: 1 = unpressed, 0 = pressed)
        let activeRows = 0;
        for (let col = 0; col < 6; col++) {
          if ((this.port4Out & (1 << col)) === 0) {
            activeRows |= this.buttonCols[col];
          }
        }
        const rowBits = ((~activeRows) & 0x3f) << 2;
        return rowBits | (this.port3Out & 0x03);
      }
      case 4: {
        // Bit 7 = Sustain pedal input (1 = released, 0 = pressed)
        const sustainBit = this.sustainPedal ? 0x00 : 0x80;
        return sustainBit | 0x40 | (this.port4Out & 0x3f);
      }
      case 5: {
        // Port 5 inputs: PCMCIA Card A/B detect / write protect (high = no card inserted)
        let val = 0xff;
        if (this.cardAPresent) val &= ~0x01;
        if (this.cardBPresent) val &= ~0x02;
        return val;
      }
      case 6:
        return this.port6Out;
      case 7:
        return 0xff;
      case 8:
        return 0xff;
      default:
        return 0xff;
    }
  }

  /** Called when CPU writes Port 1..8 */
  writePort(portNum: number, val: number): void {
    val &= 0xff;
    switch (portNum) {
      case 3: this.port3Out = val; break;
      case 4: this.port4Out = val; break;
      case 5: this.port5Out = val; break;
      case 6: this.port6Out = val; break;
    }
    if (this.portWriteLog.length < 256) {
      this.portWriteLog.push({ port: portNum, val });
    }
  }

  /** Called by H8/510 ADC when converting channels 0..7 (returns 0..1023) */
  readAdc(channel: number): number {
    const mux = (this.port6Out >> 6) & 3;
    const to10 = (x: number) => Math.max(0, Math.min(1023, Math.round(x * 1023)));

    // Channels 0..3 correspond to ADDRA..ADDRD
    if (channel === 0) {
      // ADDRA: 4 real-time sliders muxed by P6[7:6]
      switch (mux) {
        case 0: return to10(this.sliderC);
        case 1: return to10(this.sliderA);
        case 2: return to10(this.sliderB);
        case 3: return to10(this.sliderD);
      }
    } else if (channel === 1) {
      // ADDRB: Pitch Wheel (mux 0), Mod Wheel (mux 2), Pedal 1 (mux 3)
      switch (mux) {
        case 0: return to10(this.pitchWheel);
        case 2: return to10(this.modWheel);
        case 3: return to10(this.pedal1);
        default: return 0;
      }
    } else if (channel === 3) {
      // ADDRD: Keyboard Channel Aftertouch (mux 0)
      return to10(this.aftertouch);
    }
    return 0;
  }
}
