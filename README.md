# HP-15C LE and CE native ARM firmware

This project builds replacement firmware for the **HP-15C Limited Edition**
from 2011, and the **HP-15C Collector’s Edition**.
Hans Liss directed the work and tested firmware on physical calculators. OpenAI Codex assisted with the implementation and analysis.

The firmware runs the calculator, its stored programs, and its mathematical
operations directly on the ARM processor. The build requires no stock
firmware image or Nut ROM. Release **2026-11-29** builds one image per model with two selectable
precision modes. Both use the same calculator display and keypad.

| Mode | Stored precision | LE arena | CE arena | Number entry and CLEAR PREFIX |
| --- | ---: | ---: | ---: | --- |
| Standard | 10 significant decimal digits | 315 six-byte cells | 4,411 six-byte cells | Ten-digit entry and one mantissa page |
| Wide | 34 significant decimal digits | 111 sixteen-byte cells | 1,647 sixteen-byte cells | 34-digit scrolling entry and four mantissa pages |

The shared arena holds numbered registers, matrix cells, and program bytes.
Both modes include complex arithmetic, matrices, statistics, SOLVE,
and numerical integration.

_Note: While I've been careful to replicate all the functionality of the 15C
in this version, I have not tried to make it indistinguishable. For instance,
program listings look different, for no better reason than that's how it
turned out. I am not inclined to make it look exactly same unless there's
a functionality difference that warrants it._

## INSTALLATION

### Limited Edition

Use the **serial pogo-pin programming cable** for the HP-15C LE. The cable
has a locking pogo-pin connector, a control box with ERASE and RESET
buttons, and a DE-9 serial connector. The USB cable for the HP-15C
Collector's Edition is incompatible.

Supply MySamBa separately. Flashing erases the calculator's memory, so
record any programs and register values you want to keep before starting.

1. Remove the battery cover and attach the pogo connector. The widths
   of its side tabs determine the orientation.
2. Connect the cable to an RS-232 serial port or a USB-to-RS-232 adapter
   with a matching male DE-9 connector. A TTL serial adapter is incompatible.
3. Start MySamBa, select the serial port, and choose one of the 128 KiB
   firmware files from the build. Wait to press Send.
4. With the calculator on, hold ERASE on the cable's control box.
   Press and release RESET. The calculator turns off.
5. Press ON, then release ERASE. Press RESET again, then press ON.
   The display can remain blank at this point.
6. Press Send in MySamBa and wait for programming to finish.

A clean first start displays `Pr Error`. Press backspace to clear it.
To see the version, start with the calculator off, hold **g** and
**ENTER**, and press **ON**. Release the keys, select **2.C** with **2**,
and advance past the checksum. The next two screens show `2026-11-29`
and `HAns LIss`.

### Selecting precision

A fresh installation starts in **10-digit** mode. To change precision,
enter the factory menu with **g**, **ENTER**, and **ON**, then press **6**
to view the active setting. Press **6** again to toggle between **10** and
**34**, and press **ENTER** to apply. Press **ON** in the selector to cancel.
Confirming the active setting preserves memory.

Changing precision clears registers, matrices, programs, and stack
values and restores the default keyboard profile. The calculator shows
`Pr Error`. Normal OFF/ON preserves both the selected precision and
calculator memory.

### CH340

If MySamBa cannot open the serial port, check the adapter and its driver
in Device Manager. Driver version 3.5.2019.1, dated 2019-01-30, was used
successfully with a CH340 adapter in the original standalone project.

### Collector’s Edition

Use the CE USB flashing procedure to load a file named `HP15C_CE_…bin`
at address `0x4000`. The 112 KiB image leaves the bootloader below that
address in place. Keep a backup of the original firmware and calculator
data for restoration. The replacement firmware currently provides no
USB diagnostics or program backup service.

Hardware checks:

1. Reset and check for `Pr Error`. Press backspace to clear it.
2. Press **2 ENTER 3 +** and check for `5.0000`.
3. Turn OFF and ON. Check that `5.0000` returns.
4. Press **g MEM**. After a clear, expect R19 as the highest allocated
   register and 4,391 free cells in standard precision or 1,627 in wide
   precision. The expected screens are `19.4391.0-0` and `19.1627.0-0`.
   The points separate fields. With very large allocations, program details
   appear only when they fit after the register and free-cell counts.
   Release **MEM** and check that the screen returns to X after about two
   seconds. Try two quick taps of the same digit and check that both appear.
5. In FIX 4, enter `f LBL A, 5, f PSE, 6, ×, f PSE, 5, ÷, g RTN` in
   program mode. Return to run mode, press **ENTER**, then **f A**. The
   display should hold `5.0000` and then `30.0000` for about one second
   each before settling on `6.0000`. The CE uses its 32 kHz oscillator for
   PSE, the keyboard scan interval, and temporary display timing.
6. With the CE off, hold **.** and tap **ON** to toggle the radix mark
   while preserving calculator memory. With the CE off, hold **−** and
   tap **ON** to clear calculator memory and display `Pr Error`. Keep the
   modifier held until the display appears.

The CE uses the nominal 115 kHz system RC clock while idle. Active-idle
power, annunciators, blink timing, and full calculator behavior still
need hardware qualification. OFF uses RETENTION. The CE linker reserves
26 KiB for retained state and 6 KiB for the stack and working memory.

### Collector’s Edition clock benchmarks

Wait for the calculator to turn off. Hold **g** and **ENTER**, tap **ON**,
and keep holding **g** and **ENTER** until the factory menu appears.
Release the keys and select the clock menu with **5**. Press **5** again to cycle
through **0.115**, **4**, **12** MHz, and **Auto**. Press **ENTER** to apply the
selection and return to the factory menu. Press **ON** to leave the
factory menu, then turn the calculator on again if it powers off.
The selection survives normal OFF/ON cycles and resets to **Auto**
after a hardware reset.

The selected clock applies during key execution, typing, and program
execution. The CE returns to its low-power clock during PSE and after
roughly 125 ms of input inactivity when no program is running. The
keyboard scan cadence and display deadlines still use the independent
32 kHz clock.

In **Auto**, typing and ordinary key commands use 4 MHz. Stored programs,
SOLVE, and integration start at 12 MHz. Auto attempts the PLL after five
seconds of active execution. PSE pauses the timer. The firmware
tries the 48 MHz crystal-derived clock first and uses the internal RCFAST
reference for a nominal 44 MHz if OSC0 does not start. When the PLL
cannot start, the firmware continues at 12 MHz.

On the tested CE, the internal PLL measured about 45 MHz. The 100-step
SIN benchmark took just over 8 seconds in Auto and 15.9 seconds at fixed
12 MHz. ON stopped a boosted run, and normal OFF/ON worked afterward.

Press **1** inside the clock menu to test the clock directly. The test displays
`48. CCC.MM`, where `MM` is the approximate CPU frequency in MHz.
Codes **000** and **008** indicate success with the 32 kHz and independent
RCSYS timer sources respectively. Other codes are **001** for
an unavailable PLL reference, **002** for PLL lock timeout, **003** for
flash high-speed timeout, **004** for power scaling timeout, and **005**
for a rejected clock selection. **006** means the RCFAST test could not
start and **007** means neither independent timer source was available.

For a recovery build, set `-DHP15C_CE_EXPERIMENTAL_PLL=OFF`. It starts
at 0.115 MHz after a hardware reset, caps Auto at 12 MHz, and its test
displays `12. CCC.MM`.

In 34-digit mode, time each test from the last keypress to the result.
Use DEG and FIX 4 throughout.

- **5.1 SIN** should display `0.0889`.
- **5.1 g LN** should display `1.6292`.
- To test a stored calculation, program **f LBL A, ENTER, ×, 2, −, g RTN**.
  In run mode, press **1 ENTER 2 f SOLVE A**. The root should display
  `1.4142`. Keep the program for the other clock settings.
- To check the Auto boost, program
  **f LBL D, 5.1, SIN, f ISG 0, GTO D, g RTN**. Enter
  **0.09901 STO 0** before each run, then time **f D** at fixed 12 MHz
  and again in Auto. Both should display `0.0889` after 100 iterations.
  Also interrupt an Auto run with **ON** after it has run for more than
  five seconds, then check that the keyboard and OFF/ON still respond.

## BUILD

You need CMake 3.20 or newer, Python 3.8 or newer, an ARM bare-metal GCC
toolchain with `arm-none-eabi-objcopy`, and a build tool such as Make
or Ninja. The reference release used ARM GCC 13.2.1.

From this directory, run:

```sh
cmake -S . -B build
cmake --build build --parallel
```

The default target builds both model images under `build/release/`.

| Image | Programmed size |
| --- | ---: |
| `HP15C_LE_2026-11-29.bin` | 131,072 bytes, including the CRC trailer |
| `HP15C_CE_2026-11-29.bin` | 114,688 bytes, including the CE additive checksum |

Set `HP15C_ARM_PREFIX` at CMake configure time if your toolchain uses
a different command prefix. Compiler or linker changes can change the
output bytes.

## NOTES

### Stock compatibility

The native firmware uses its own program and retained-memory formats.
Re-enter programs from stock firmware. The two precision modes use distinct retained layouts in the same arena. Standard math stores ten digits and uses
different working representations by operation, so last-digit differences
from stock are possible. The wide mode keeps the exponent range and
the normal display formats while extending stored precision.

In wide mode, press `f CLEAR PREFIX` once for a timed view.
Repeat it to pin the first ten digits, then press again for each
subsequent page. The press after digits 31–34 returns to the normal
display. Long direct calculations blink `running` after approximately
0.2 seconds. Very large general complex powers and deeply nested
numerical calls have documented limits. [Internals](INTERNALS.md)

### Keyboard scanner

The scanner uses separate press and release debounce thresholds. The LE
defaults to **3/5/8** and the CE to **1/3/6** (press samples, release
samples, and timer units). The factory menu's **4.P** submenu adjusts the thresholds and scan
interval. Each timer unit is nominally 1/1024 second between full matrix
sweeps. A lower value schedules the next sweep sooner. In the CE foreground
loop, other work can delay a scheduled sweep. Save with **ENTER** to retain
the profile across OFF/ON. Press **4**, then **ENTER**, inside **4.P** to
replace a saved profile with the board defaults.

### Developer pointers

- `src/board/` holds startup assembly, the hardware loop, and the ARM
  flash and SRAM linker layout.
- `src/runtime/` holds keypad dispatch, the retained arena, and the
  bytecode interpreter.
- `src/math/` holds standard and wide arithmetic and the numerical
  controllers.
- `src/display/` holds formatting and LCD access. `src/keyboard/` holds
  the scanner and its retained profile.
- `tools/` holds the flash checksum writers.
  [Internals](INTERNALS.md)

The source is distributed under the BSD Zero Clause License. [License](LICENSE)
