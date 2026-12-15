import { describe, it, expect } from 'vitest';
import { H8510Cpu, SR_C, SR_N, SR_V, SR_Z } from '../src/cpu/h8510.ts';
import { H8510Intc } from '../src/cpu/h8510_intc.ts';
import { H8510Peripherals } from '../src/cpu/h8510_periph.ts';
import type { MemoryBus } from '../src/cpu/bus.ts';

class FlatBus implements MemoryBus {
  mem = new Uint8Array(0x200000);
  read8(addr: number): number { return this.mem[addr & 0x1fffff]; }
  write8(addr: number, val: number): void { this.mem[addr & 0x1fffff] = val & 0xff; }
  read16(addr: number): number {
    const a = addr & 0x1fffff;
    return (this.mem[a] << 8) | this.mem[(a + 1) & 0x1fffff];
  }
  write16(addr: number, val: number): void {
    const a = addr & 0x1fffff;
    this.mem[a] = (val >> 8) & 0xff;
    this.mem[(a + 1) & 0x1fffff] = val & 0xff;
  }
  loadProgram(addr: number, bytes: number[]): void {
    for (let i = 0; i < bytes.length; i++) this.mem[addr + i] = bytes[i];
  }
  setResetVector(cp: number, pc: number): void {
    this.write16(0, cp);
    this.write16(2, pc);
  }
}

describe('Hitachi H8/510 CPU Core', () => {
  it('boots from maximum-mode reset vector and executes register/memory MOV & ALU', () => {
    const bus = new FlatBus();
    const intc = new H8510Intc();
    const cpu = new H8510Cpu(bus, intc);

    bus.setResetVector(0x00, 0x0200);
    bus.loadProgram(0x0200, [
      0x04, 0x10, 0x8f,       // LDC.B #0x10, TP
      0x5f, 0x00, 0x00,       // MOV.W #0x0000, SP
      0x04, 0x10, 0x8d,       // LDC.B #0x10, DP
      0x58, 0x12, 0x34,       // MOV.W #0x1234, R0
      0x59, 0x00, 0x56,       // MOV.W #0x0056, R1
      0xa9, 0x20,             // ADD.W R1, R0 -> 0x128A
      0x1d, 0x00, 0x10, 0x90, // MOV.W R0, @0x0010:16 (DP=0x10 -> 0x100010)
    ]);

    cpu.reset();
    expect(cpu.pc24()).toBe(0x000200);
    for (let i = 0; i < 7; i++) cpu.step();

    expect(cpu.tp).toBe(0x10);
    expect(cpu.dp).toBe(0x10);
    expect(cpu.r[0]).toBe(0x128a);
    expect(bus.read16(0x100010)).toBe(0x128a);
  });

  it('handles MULXU, DIVXU (byte & word), and divide-by-zero exception', () => {
    const bus = new FlatBus();
    const intc = new H8510Intc();
    const cpu = new H8510Cpu(bus, intc);

    bus.setResetVector(0x00, 0x0200);
    bus.write16(3 * 4, 0x00);
    bus.write16(3 * 4 + 2, 0x0500); // Divide-by-zero vector
    bus.loadProgram(0x0200, [
      0x04, 0x10, 0x8f, // LDC.B #0x10, TP
      0x5f, 0x01, 0x00, // MOV.W #0x0100, SP
      0x50, 0x19,       // MOV.B #25, R0
      0x04, 0x0a, 0xa8, // MULXU.B #10, R0 -> R0 = 250 (0x00FA)
      0x04, 0x07, 0xb8, // DIVXU.B #7, R0  -> 250/7 = 35 rem 5 -> R0 = 0x0523
      0x5a, 0x10, 0x00, // MOV.W #0x1000, R2
      0x0c, 0x00, 0x20, 0xaa, // MULXU.W #0x0020, R2 -> R2:R3 = 0x0002_0000
      0x0c, 0x00, 0x05, 0xba, // DIVXU.W #5, R2 -> 0x20000/5 = 0x6666 rem 2 -> R2=2, R3=0x6666
      0x04, 0x00, 0xb8, // DIVXU.B #0, R0 -> vector 3!
    ]);

    cpu.reset();
    for (let i = 0; i < 4; i++) cpu.step();
    expect(cpu.r[0]).toBe(250);
    cpu.step();
    expect(cpu.r[0]).toBe((5 << 8) | 35);
    cpu.step(); cpu.step();
    expect(cpu.r[2]).toBe(0x0002);
    expect(cpu.r[3]).toBe(0x0000);
    cpu.step();
    expect(cpu.r[2]).toBe(2);
    expect(cpu.r[3]).toBe(0x6666);
    cpu.step();
    expect(cpu.pc24()).toBe(0x000500);
  });

  it('handles Alesis QS EP:DP stack save/restore quirk and PJSR/PRTS', () => {
    const bus = new FlatBus();
    const intc = new H8510Intc();
    const cpu = new H8510Cpu(bus, intc);

    bus.setResetVector(0x00, 0x0200);
    bus.loadProgram(0x0200, [
      0x04, 0x10, 0x8f, // LDC.B #0x10, TP
      0x5f, 0x02, 0x00, // MOV.W #0x0200, SP
      0x04, 0x09, 0x8c, // LDC.B #0x09, EP
      0x04, 0x11, 0x8d, // LDC.B #0x11, DP
      0xbf, 0x9c,       // STC.W EP, @-SP -> pushes 0x0911
      0x04, 0x00, 0x8c, // LDC.B #0x00, EP
      0x04, 0x00, 0x8d, // LDC.B #0x00, DP
      0xcf, 0x8c,       // LDC.W @SP+, EP -> restores EP=0x09, DP=0x11
      0x03, 0x01, 0x03, 0x00, // PJSR 0x010300
    ]);
    bus.loadProgram(0x010300, [
      0x58, 0xca, 0xfe, // MOV.W #0xCAFE, R0
      0x11, 0x19,       // PRTS
    ]);

    cpu.reset();
    for (let i = 0; i < 8; i++) cpu.step();
    expect(cpu.ep).toBe(0x09);
    expect(cpu.dp).toBe(0x11);
    expect(cpu.r[7]).toBe(0x0200);

    cpu.step(); // PJSR
    expect(cpu.pc24()).toBe(0x010300);
    cpu.step(); // MOV
    cpu.step(); // PRTS
    expect(cpu.r[0]).toBe(0xcafe);
    expect(cpu.pc24()).toBe(0x00021a);
  });

  it('handles SCB/F loop, STM/LDM, and bit operations', () => {
    const bus = new FlatBus();
    const intc = new H8510Intc();
    const cpu = new H8510Cpu(bus, intc);

    bus.setResetVector(0x00, 0x0200);
    bus.loadProgram(0x0200, [
      0x04, 0x10, 0x8f, // LDC.B #0x10, TP
      0x5f, 0x02, 0x00, // MOV.W #0x0200, SP
      0x58, 0x00, 0x00, // MOV.W #0, R0
      0x59, 0x00, 0x04, // MOV.W #4, R1 (loops 5 times: 4,3,2,1,0 -> 0xFFFF exits)
      0xa8, 0x08,       // ADD:Q.W #+1, R0
      0x01, 0xb9, 0xfb, // SCB/F R1, -5 (back to ADD:Q)
      0x12, 0x03,       // STM #(R0,R1)
      0x58, 0x00, 0x00, // MOV.W #0, R0
      0x59, 0x00, 0x00, // MOV.W #0, R1
      0x02, 0x03,       // LDM #(R0,R1)
    ]);

    cpu.reset();
    for (let i = 0; i < 4 + 10; i++) cpu.step();
    expect(cpu.r[0]).toBe(5);
    expect(cpu.r[1]).toBe(0xffff);

    for (let i = 0; i < 4; i++) cpu.step();
    expect(cpu.r[0]).toBe(5);
    expect(cpu.r[1]).toBe(0xffff);
    expect(cpu.r[7]).toBe(0x0200);
  });

  it('fires FRT1 OCIA interrupt through H8510Peripherals and INTC', () => {
    const bus = new FlatBus();
    const periph = new H8510Peripherals({
      readPort: () => 0xff,
      writePort: () => {},
      readAdc: () => 512,
      onSciTx: () => {},
    });
    const cpu = new H8510Cpu(bus, periph.intc);

    bus.setResetVector(0x00, 0x0200);
    bus.write16(41 * 4, 0x00);
    bus.write16(41 * 4 + 2, 0x0400); // FRT1 OCIA ISR
    bus.loadProgram(0x0200, [
      0x04, 0x10, 0x8f,       // LDC.B #0x10, TP
      0x5f, 0x02, 0x00,       // MOV.W #0x0200, SP
      0x0c, 0x00, 0x00, 0x88, // LDC.W #0x0000, SR (unmask interrupts)
      0x20, 0xfe,             // BRA self
    ]);
    bus.loadProgram(0x0400, [
      0x58, 0x11, 0x22, // MOV.W #0x1122, R0
      0x0a,             // RTE
    ]);

    cpu.reset();
    periph.reset();
    // Configure FRT1: OCIAE=1, div=4, CCLRA=1, OCRA=10, IPRB=0x30 (level 3)
    periph.write8(0xfea0, 0x20);
    periph.write8(0xfea1, 0x01);
    periph.write8(0xfea4, 0x00);
    periph.write8(0xfea5, 0x0a);
    periph.write8(0xff01, 0x30);

    for (let i = 0; i < 30; i++) {
      const c = cpu.step();
      periph.step(c);
    }
    expect(cpu.r[0]).toBe(0x1122);
    expect(cpu.sr & (SR_C | SR_V | SR_Z | SR_N)).toBe(0);
  });
});
