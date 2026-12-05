# Sparrow V pinout

Extracted from `sparrow_V1.sch` (Eagle 6.1, 2016). The files of an earlier, different design
(`sparrow_V.sch`/`.brd`: LTC3105 solar harvester, SHT21, DF9 connector, no USB) are not this board.

## Core

| Function | Part | MCU pins |
|---|---|---|
| MCU | ATmega644RFR2 (64 KB flash, 8 KB RAM, 2 KB EEPROM) | |
| System clock | 16 MHz crystal (Q4) | XTAL1/XTAL2 |
| RTC crystal | 32.768 kHz (Q3) | PG3/TOSC2, PG4/TOSC1 |
| USB serial | FT231XS (U1) | FT TXD → **PE0/RXD0**, FT RXD ← **PE1/TXD0** |
| Auto-reset | FT231X DTR → C16 100 nF → RSTN (R5 100 k pull-up, button S1) | |
| User LED | LED4, R9 330 Ω, cathode to GND | **PB7, active high** |
| USB TX/RX LEDs | LED1/LED2 driven by the FT231X | (not MCU) |
| Antenna | chip antenna U8 (R4 0 Ω) or u.FL X1 (R1 0 Ω) through balun F1 | RFP/RFN |
| Power | USB 5 V → BAS70-05 → NCP1117-3.3 → SJ1 → VBAT; battery holder / IN_BAT → BAS40-04 → VBAT → TLV61225 boost → 3V3 | |
| Sensors | none on board (net V_EN on PE7 goes nowhere) | |

The bootloader is ATmegaBOOT (stk500v1, 57600) from the clkdiv8 Arduino package (`boards.txt` "sparrowv").
The I2C pins SCL = PD0 and SDA = PD1 go to J1.1/J1.2 with no on-board pull-ups.

## Headers (net names as in the schematic)

| J1 | Signal | MCU | | J2 | Signal | MCU |
|---|---|---|---|---|---|---|
| 1 | SCL | PD0 | | 1 | VIN | |
| 2 | SDA | PD1 | | 4 | IN_BAT | |
| 3 | RESET | RSTN | | 5 | A7 | PF7 / TDI |
| 5 | D0/RX | PD2 / RXD1 | | 6 | A6 | PF6 / TDO |
| 6 | D1/TX | PD3 / TXD1 | | 7 | A5 | PF5 / TMS |
| 7 | D4 | PE3 / OC3A | | 8 | A4 | |
| 8 | D10 | PB0 | | 9 | A3 | PF3/4 / TCK |
| 9 | D11/MOSI | PB2 | | 10 | A2 | PF2 |
| 10 | D12/MISO | PB3 | | 11 | A1 | PF1 |
| 11 | D9 | PB4 | | 12 | A0 | PF0 |
| 12 | D8 | PB5 | | 13, 14 | +3V3 | |
| 13 | D5 | PE2 | | 15 | D13/SCK | PB1 |
| 14 | D7 | PB6 | | | | |
| 15 | D6 (LED) | PB7 | | | | |

D2 (PE5) and D3 (PE4) are named nets with no header pin. ICSP J4: 1 MISO, 2 +3V3, 3 SCK, 4 MOSI, 5 RESET, 6 GND.
Note: the clkdiv8 Arduino variant `sparrowv5` numbers the pins differently (its D10 = PB7 = the LED).
