# Sparrow v4.2 pinout

Extracted from `sparrow_V2brd.sch` / `sparrow_V2brd.brd` (PCB silkscreen "ver 2.0").
The schematic and PCB netlists were cross-checked pad by pad (64 nets, 0 mismatches).
Note: the public github.com/dantudose/Sparrow `sparrow_v4.2.sch` is a different board
(the sensor Node for the Nest programmer). Don't use it for this one.

## Core

| Function | Part | MCU pins |
|---|---|---|
| MCU | ATmega128RFA1-ZU, QFN64 | |
| System clock | 16 MHz crystal (Q5) | XTAL1/XTAL2 |
| RTC crystal | 32.768 kHz (Q1) | PG3/TOSC2, PG4/TOSC1 |
| USB serial | FT231XS (U1) | FT TXD → **PE0/RXD0**, FT RXD ← **PE1/TXD0** |
| Auto-reset | FT231X DTR → 100 nF → RSTN | |
| User LED | LED4, 330 Ω, cathode to GND | **D10 = PB6, active high** |
| USB TX/RX LEDs | LED1/LED2 driven by the FT231X | (not MCU) |
| Reset button | S2 | RSTN |
| Antenna | chip antenna U8 (R4 0Ω) or u.FL X1 (R1 0Ω) through balun F1 | RFP/RFN |
| Power | USB 5 V → polyfuse → NCP1117-3.3; battery holder / IN_BAT → TLV61225 boost → 3V3 | |

The bootloader is ATmegaBOOT (stk500v1, 57600 baud) on USART0.

## Headers

| J1 | Signal | MCU | | J2 | Signal | MCU |
|---|---|---|---|---|---|---|
| 1 | SCL | PD0 / INT0 | | 1 | VIN | |
| 2 | SDA | PD1 / INT1 | | 2 | GND | |
| 3 | RESET | RSTN | | 3 | GND | |
| 4 | GND | | | 4 | IN_BAT | |
| 5 | D0 / RX | PD2 / RXD1 / INT2 | | 5 | A7 | PF7 / ADC7 / TDI |
| 6 | D1 / TX | PD3 / TXD1 / INT3 | | 6 | A6 | PF6 / ADC6 / TDO |
| 7 | D2 | PE5 / OC3C / INT5 | | 7 | A5 | PF5 / ADC5 / TMS |
| 8 | D3 | PE6 / T3 / INT6 | | 8 | A4 | PF4 / ADC4 / TCK |
| 9 | D4 / MOSI | PB2 / PDI | | 9 | A3 | PF3 / ADC3 |
| 10 | D5 / MISO | PB3 / PDO | | 10 | A2 | PF2 / ADC2 |
| 11 | D6 | PE4 / OC3B / INT4 | | 11 | A1 | PF1 / ADC1 |
| 12 | D7 | PE7 / ICP3 / INT7 | | 12 | A0 | PF0 / ADC0 |
| 13 | D8 | PB4 / OC2A | | 13 | +3V3 | |
| 14 | D9 | PB7 / OC0A / OC1C | | 14 | +3V3 | |
| 15 | D10 (LED) | PB6 / OC1B | | 15 | D13 / SCK | PB1 |

ISP header J4 (2×3): 1 MISO/PB3, 2 +3V3, 3 SCK/PB1, 4 MOSI/PB2, 5 RESET, 6 GND.

D0/D1 on the header are **USART1**. The USB console is **USART0** (PE0/PE1), which
isn't on the headers.
