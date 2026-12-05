# AK1052 pin map for a microcontroller swap (e.g. ESP32)

What every AK1052D pin does on this board, so a replacement MCU can take over the same nets.
Written 2026-11-11 from the datasheet (Rev 2.1.0, Table 2-1, PDF p9–14), the firmware analysis (`deepdive/`, `gd32/deepdive/`) and the hardware sessions (notes §3.6).

Evidence labels: **HW** = confirmed on the unit, **code** = what the firmware does (stock and ours), **DS** = datasheet, *(inferred)* = not proven. The GD32 on the matrix board stays (option A), so the display needs only three wires.

## 1. Signals a replacement must provide

| Function | AK1052 pin (QFN48) | AK1052 pin name | Goes to | Dir | Evidence | What the replacement needs |
|---|---|---|---|---|---|---|
| **Display data** | 34 | GPIO11 / UART2_TXD | pad TX2 → matrix connector → GD32 PA10 (USART0 RX) | out | code (both ends); wiring *(inferred)* | UART TX, 230400 8N1, 3.3 V. One way: the GD32 never sends |
| **Display enable** | 36 | GPIO13 / JTAG_TDI | matrix board, *(inferred)* power enable | out | code: high at screen init, low at power off and offline charge | GPIO, push pull |
| **Display control 2** | 37 | GPIO15 / UART2_RXD | *(inferred)* GD32 NRST (pad `RST`, 10 k pull up). Probably the pad labelled RX2, since pin 37 is the UART2 RX pad | out | code: set high after UART2 opens, then 100 ms wait | GPIO, push pull |
| Display start order | | | | | code, HW | GPIO13 high → UART on (line idle high) → GPIO15 high → wait ≥ 0.6 s → packets padded to 32 bytes (notes §7.4, `gd32/deepdive/G2-link.md`) |
| **Key ladder** (5 buttons) | 43 *(inferred)*, else 35 | AIN0 / GPIO10 (else GPIO24 / AIN1) | resistor ladder | in, analog | HW voltages; code: ADC channel with result in 0x401014 [9:0] (vendor id 0x36); the other channel ([29:20]) is the vendor's boot supply check "vol:t". Which channel is which pin is in neither the code nor the datasheet. Pin 43 *(inferred)*: first result field, AIN0 is the datasheet's keypad pin and analog by default, and system init (0x22DCC8) reconfigures pin 35's pad. Easier for a swap: tap the ladder net at the button board | ADC input, 0–1.1 V. Measured (3.3 V reference): play 9 mV, minus 236, clock 506, plus 766, sun 1,060 mV. Windows ±35 mV (BOARD key section) |
| **Power key** | 17 | ONOFF | power button | in | HW: 1 = pressed; also wakes the PMU from off | Key input **and** a power latch circuit (key switches power on, MCU holds it). Measure the pressed level first (VBAT or 3.3 V?) |
| **Speaker amplifier enable** | 39 | GPIO17 / JTAG_TCK | amplifier enable | out | HW: high = on, amplifier needs about 200 ms after switch on | GPIO |
| **Audio out** | 7, 6 (left +/−), 4, 5 (right +/−) | HP_LP, HP_LN, HP_RP, HP_RN | amplifier input *(inferred)*; which pins the board routes to it is unknown (copper, not code) | out, analog | DS: differential headphone driver, 32 Ω rated. Code: both channels are always powered (HP ON 0x801750 reads mode byte 0x802CEE = 2 from the RAM image, its only reference: clears bits 8 and 9) and both carry signal (mono duplicated to L and R, A2DP stereo), so no code depends on the wiring | I2S DAC into the existing amplifier, or an I2S amplifier instead. ESP32-S3 has no DAC; classic ESP32 has only 8 bit DACs |
| **Charger plugged** | 40 | GPIO20 / JTAG_TDO | USB 5 V sense *(inferred divider)* | in | HW: 1 = plugged, seen within 2 s | GPIO input (check the voltage it sees) |
| **Debug log** | 32 | GPIO6 / UART0_TXD | pad TX0 | out | HW | UART TX 115200. On the AK1052 it is also the boot strap (low at reset = USB boot) |
| **Debug input** | 33 | GPIO7 / UART0_RXD | pad RX0 | in | HW (our command link) | UART RX |
| **Unknown output** | 42 | GPIO14 / JTAG_TMS | unknown | out | code: only use is `app_power_on_check` 0x20DD02 (Divoom app code, not SDK): set to output and high right after the boot supply check, before the key combo, charger check and the 500 ms power key hold. Never driven low, never read, never given a peripheral function (only UART pin sets are ever claimed), not in any BOARD table. DS: already pulled high by an internal 28 k at reset, so the write only turns weak high into strong high | Trace it before a swap. If untraced, copy it: one output driven high at power on |

## 2. Power, charging, clocks

| Function | Pin | Name | Evidence | Notes for a swap |
|---|---|---|---|---|
| Battery | 18 | VBAT | DS: 3.5–4.5 V | The AK1052 measures the battery internally (no divider on the board for it). A replacement needs its own divider to an ADC |
| USB 5 V in | 19 | VIN_CHG | DS: charger input, 3.5–5.0 V, wakeup | |
| Charger control | 15, 16 | CHG_GATE / GPI4, ISENSE / GPIO30 | DS: external charger transistor gate and current sense | Whether this board uses them is unknown. HW: the battery charges with no firmware involvement, so charging lives in the AK1052 PMU. **A replacement needs a charger IC** |
| 3.3 V net | 24 | VDD33 | HW: feeding 3.3 V into the board net powered both the AK1052 and the flash | *(inferred)* made by the AK1052's LDO33, 250 mA max (DS). An ESP32 (Wi-Fi peaks about 500 mA) needs its own regulator |
| Power off | – | PMU inside the AK1052 | HW: firmware sets a PMU bit, power is cut, the power key wakes it | No GPIO power hold exists. **The power latch lives inside the AK1052**: a replacement needs its own latch circuit, or stays on and sleeps |
| Internal supplies | 8, 11, 12, 14, 25, 48 | HPVDD, VDD12_OSC_VCO, VDD12_RF, VCC33_RF, VDD12, VCM3/VDD_MIC | DS | AK1052 only, not needed |
| Reset / audio reference | 3 | VCM2 / RESET | HW: acts as reset only when the AK1052 runs from 3.3 V alone; on battery it is the 1.5 V audio reference and pulling it low does **not** reset | See §4 |
| 26 MHz crystal | 9, 10 | XTAL26MO, XTAL26MI | DS | AK1052 only (Y1 *(inferred)*) |
| 32.768 kHz crystal | 20, 21 | XTAL32KO, XTAL32KI | DS; HW: the RTC keeps counting while the unit is off | Replacement needs its own RTC: ESP32 RTC with a 32 kHz crystal in deep sleep, or an RTC chip if power is really cut |
| Bluetooth antenna | 13 | BT_TX/RX | DS | Not reusable; ESP32 modules carry their own antenna |
| Ground | 49 | exposed pad | DS | |

## 3. Storage, USB, unused pins

| Function | Pin | Name | Goes to | Evidence | Notes |
|---|---|---|---|---|---|
| Flash CS | 29 | SPI0_CS | FM25Q128A pin 1 | HW (in circuit programming) | All six lines through 33 Ω resistors. Optional on an ESP32: keep it for fonts, animations and voice prompts on a second SPI bus, or drop it |
| Flash CLK | 27 | SPI0_CLK | flash pin 6 | HW | |
| Flash IO0 | 26 | SPI0_DOUT | flash pin 5 (DI) | HW | |
| Flash IO1 | 30 | SPI0_DIN | flash pin 2 (DO) | HW | |
| Flash IO2 | 31 | SPI0_WP / GPIO27 | flash pin 3 (WP#) | HW | Must be driven high (notes §3.6.1) |
| Flash IO3 | 28 | SPI0_HOLD / GPIO18 | flash pin 7 (HOLD#) | HW | Must be driven high |
| USB data | 22, 23 | USB_DM, USB_DP | USB connector *(inferred; continuity unproven, ROM USB boot never enumerated)* | DS | ESP32-S3 native USB could reuse them |
| Microphone | 44–47, bias 48 | MIC0, MIC1, VDD_MIC | unknown | DS; vendor code has recording features | Check whether a mic is fitted |
| Line in | 1, 2 (left), 44, 45 (right) | LineIn | unknown | DS (pins 1/2 P and N swapped between table and figure) | Probably unused |
| Spare | 35 | GPIO24 / AIN1 | unknown | code: vendor fallback amplifier pin; BOARD says GPIO17 | One of 35 and 43 is the key ladder |
| Spare | 38, 41 | GPIO12 / JTAG_RST, GPIO19 / JTAG_RTCK | unknown | | Probably unconnected |

Vendor id 0x24 in the BOARD `gpio` section is *(inferred)* GPI4 = pin 15; its role is unknown.

## 4. Taking the AK1052 out of circuit

- **Tying pin 3 low does not work on battery** (HW, notes §3.6.1): with VBAT present the pin is the audio reference. The bodge in notes §8 (keep the AK1052, hold it in reset) only works if VBAT is cut from it.
- Cleanest route: remove the AK1052 (QFN48, hot air). That also removes the 3.3 V regulator, the charger, the power latch, the RTC and the battery measurement, so the replacement board needs: 3.3 V regulator (≥ 500 mA peak), Li-ion charger, power latch on the power key, battery divider, RTC, I2S DAC or amplifier.
- If the flash is kept, its six lines and the 33 Ω resistors stay as they are.

## 5. Meter checks before a swap (unit off, read only)

1. Pins 43 and 35 to the button ladder resistors.
2. Pins 4–7 to the amplifier input; read the amplifier's part marking.
3. Pin 17: voltage with the power key pressed (unit on).
4. Pin 40: what feeds it and its voltage with USB plugged.
5. Pin 42 (GPIO14): where it goes.
6. Pins 34, 36, 37 to the matrix connector; the full connector pinout including the LED supply.
7. Pins 15, 16: is there a charger transistor?
8. Pin 24: everything on the 3.3 V net; is there any other regulator on the main board?
9. Pins 44–48: is a microphone fitted?
10. Pins 22, 23 to the USB connector D− and D+.
