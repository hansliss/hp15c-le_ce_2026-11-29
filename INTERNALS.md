# Native firmware internals

## Boot and storage

`src/board/board_start.S` sets up the core stack at reset.
`src/board/firmware.ld` places flash at `0x00100000`, core SRAM at
`0x00200000`, and retained SRAM at `0x00300000`. The board uses the
retained bank for calculator state and the keyboard profile. The
linker reserves the last two flash bytes for the little-endian
CRC-16/CCITT-FALSE trailer written by `tools/seal_board.py`.

`FeasibleCalculator` in `src/runtime/runtime.h` describes the retained
layout. `FcStoredValue` gives it a precision-specific cell width. The
arena allocator derives capacity from that width. The two precision engines reuse one retained allocation.
Its first eight bytes store the keyboard profile. The calculator
state begins with `CalculatorFrontend`, the common UI fields,
followed by the active engine's storage. The retained signature
selects the engine at startup. A precision change writes a pending
signature for the new mode so its normal cold boot clears the previous
layout. The wide raw entry is packed two decimal digits per byte.

## Keyboard, display, and execution

`src/board/board.c` owns the keyboard scan cadence, LCD, factory
menu, and backup wake path. `src/keyboard/` supplies the debouncer and
its profile encoding. A second timer allows long direct calculations
to request the blinking `running` display from math checkpoints.
Program execution and numerical commands drive their own running state.

`src/runtime/frontend.inc` implements shared key decoding and program
listing. The board dispatches commands to the active engine.
`src/runtime/runtime.c` and `src/display/display.c` compile once per
precision, with separate internal symbols for each mode.
The program counter and return stack use byte offsets. Most
instructions use one command byte, with an operand byte where needed.
`fc_step` decodes the next instruction and advances the program
counter. `src/display/display.c` formats numeric results and temporary display pages. The board translates these
to the LCD electrodes.

## Arithmetic and numerical calls

`src/math/core.c` defines the standard decimal operations and their
working formats. `src/math/matrix.c` provides matrix arithmetic support.
For the wide variant, `src/runtime/runtime_wide.inc` dispatches packed
values to `src/math/decimal34.c` and `src/math/decimal34_transcend.c`.
`src/math/decimal_arithmetic.inc` supplies digit operations for the
stored mantissa and for the wider working type. The storage codec is
separate from the display formatter.

`src/math/numerics.c` contains the standard root and integration
controllers. Their wide counterparts are in `src/math/decimal34_numerics.inc`.
The runtime callback runs a calculator subprogram for each sample.
It restores transient stack, display, and angle state after sampling
while allowing program writes to registers and user flags to persist.
The board polls for interruption between program instructions.

# Native firmware notes

| Resource | Limited Edition | Collector’s Edition |
| --- | ---: | ---: |
| Linked code and constants | 114,536 bytes | 114,112 bytes |
| Flash image including padding and checksum | 131,072 bytes | 114,688 bytes |
| Space before the checksum trailer | 16,534 bytes | 559 bytes |
| Retained SRAM, including keyboard profile | 2,048 bytes | 26,624 bytes |
| Core SRAM, including board state and stack | 4,096 bytes | 6,144 bytes |
| Arena cells in 10-digit mode | 315 | 4,411 |
| Arena cells in 34-digit mode | 111 | 1,647 |
| Reset MEM display in 10-digit mode | `19 295 0-0` | `19.4391.0-0` |
| Reset MEM display in 34-digit mode | `19 91 0-0` | `19.1627.0-0` |

Each numbered register consumes one arena cell. Matrix elements and
program bytes share the remaining space. RI has a separate slot.
An empty LE program and matrix arena allows allocation through R314
in standard mode or R110 in wide mode.

## Precision boundaries

The standard build stores a ten-digit decimal coefficient and uses
operation-specific working formats. Examples include 13-place decimal
matrix LU intermediates and binary64 workspace for many transcendental
operations. The wide build stores up to 34 significant decimal digits
and keeps the stored scientific exponent range of −99 through +99.
Elementary functions generally use a 48-digit decimal workspace.
FIX, SCI, and ENG use the same display width in both modes.

Complex power uses reduction paths suited to the input. Some very
large general powers return `Error 12` with their operands intact
when reduction of the computed phase would lose accuracy. Certain
nested numerical calculations return `Error 10` when the core SRAM
stack budget would be exceeded.

## SOLVE and numerical integration

Wide SOLVE uses a secant method with bracket fallback. It accepts an
exact zero immediately and otherwise checks both the residual and the
distance between candidates. The search is capped at 256 samples.
Wide integration uses a cubic coordinate transform and Romberg
extrapolation with up to nine levels and 511 samples. FIX, SCI, and
ENG set the uncertainty target. Success leaves the estimate in X
and the uncertainty in Y. The numerical call evaluates a user program
for each sample, so the program's execution time matters.

A future integration option could accept a relative tolerance and an
absolute floor for near-zero results. In a desktop feasibility probe,
`eˣ` over [0, 1] needed 63 samples at a SCI 9-style target, 255 at a
16-digit target, and 511 at a 24-digit target. A 30-digit target
exhausted the budget. These sample counts do not measure calculator
running time. Singular endpoints can also make the extrapolation
uncertainty optimistic. A tighter setting would need an explicit
budget limit and separate accuracy checks on difficult integrands.
Wide SOLVE already converges independently of display format, close to
the stored precision limit. A configurable tolerance there would
mainly offer a way to relax the target for expensive functions.


[Build and installation](README.md)
