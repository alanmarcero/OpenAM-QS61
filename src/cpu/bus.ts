export interface MemoryBus {
  read8(addr: number): number;
  write8(addr: number, val: number): void;
  read16(addr: number): number;
  write16(addr: number, val: number): void;
}
