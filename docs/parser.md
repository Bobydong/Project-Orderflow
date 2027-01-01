# How the ITCH parser works

This guide explains the current C++ parser file by file, then follows a record from its bytes on disk to a decoded message. It is intended to be read alongside the source as the project develops.

The application reads an **already decompressed Nasdaq historical BinaryFILE**. It frames each record, decodes the supported ITCH message types into C++ structs, prints a limited preview, and reports counts. The replay layer reconstructs NVIDIA (`NVDA`) displayed orders by applying `A`, `F`, `E`, `C`, `X`, `D`, and `U` events to the passive `clob::order_book`. A parallel active-reference map validates remaining quantities and preserves replacement metadata. Each successful update leaves both structures describing the same active orders.

The input may have a `.txt` extension, but its contents are binary. The current executable does not decompress `.gz` files, use zlib, or require PowerShell scripts.

## Contents

- [1. The files and their responsibilities](#1-the-files-and-their-responsibilities)
- [2. Build and run](#2-build-and-run)
- [3. The complete data flow](#3-the-complete-data-flow)
- [4. messages.hpp: the decoded data](#4-messageshpp-the-decoded-data)
- [5. framer.hpp and framer.cpp: finding record boundaries](#5-framerhpp-and-framercpp-finding-record-boundaries)
- [6. decoder.hpp and decoder.cpp: interpreting payload bytes](#6-decoderhpp-and-decodercpp-interpreting-payload-bytes)
- [7. The supported message layouts](#7-the-supported-message-layouts)
- [8. printer.hpp and printer.cpp: displaying values](#8-printerhpp-and-printercpp-displaying-values)
- [9. parser.cpp: coordinating the application](#9-parsercpp-coordinating-the-application)
- [10. A worked example through every layer](#10-a-worked-example-through-every-layer)
- [11. Ownership, lifetime, and memory use](#11-ownership-lifetime-and-memory-use)
- [12. Errors, validation, and current limits](#12-errors-validation-and-current-limits)
- [13. Adding another decoder](#13-adding-another-decoder)
- [14. Moving toward order-book replay](#14-moving-toward-order-book-replay)
- [15. Reading order and glossary](#15-reading-order-and-glossary)
- [16. Terminal display and playback](#16-terminal-display-and-playback)
- [17. Graphical producer and consumer](#17-graphical-producer-and-consumer)

## 1. The files and their responsibilities

```text
lib/
|-- parser/
|   |-- messages.hpp          Decoded message structures
|   |-- decoder.hpp           Field-decoding interface
|   `-- framer.hpp            Record-reading interface
|-- replay/
|   |-- book_replay.hpp       NVDA replay state and update interface
|   |-- book_snapshot.hpp     Owning, UI-independent book snapshots
|   |-- replay_clock.hpp      Shared market-time playback clock
|   `-- replay_worker.hpp     Background producer and immutable publication
|-- analytics/
|   |-- order_book_pressure.hpp  Snapshot imbalance calculation and result
|   |-- pressure_history.hpp     Bounded consumer history of pressure samples
|   `-- order_flow.hpp           Producer rolling/cumulative displayed-order flow
|-- terminal/
|   |-- printer.hpp           Plain-text message preview interface
|   `-- terminal_display.hpp  Dashboard and terminal controls
`-- viewer/
    |-- order_book_chart.hpp  Graphical depth-chart interface
    |-- pressure_display.hpp Consumer pressure widget interface
    |-- pressure_history_chart.hpp  Replay-time pressure plot interface
    `-- order_flow_display.hpp   Consumer flow-table interface

src/
|-- parser/
|   |-- parser.cpp            Application entry point and dispatch
|   |-- decoder.cpp           Layout checks and field extraction
|   `-- framer.cpp            BinaryFILE record extraction
|-- replay/
|   |-- book_replay.cpp       Passive order updates and snapshot aggregation
|   |-- replay_clock.cpp      Playback pacing independent of rendering
|   `-- replay_worker.cpp     Ordered replay on a producer thread
|-- analytics/
|   |-- order_book_pressure.cpp  Pure top-depth share imbalance calculation
|   |-- pressure_history.cpp     Ring storage and progress deduplication
|   `-- order_flow.cpp           Replay-time window and volume accounting
|-- terminal/
|   |-- printer.cpp           Plain-text message formatting
|   `-- terminal_display.cpp  Dashboard rendering and keyboard handling
`-- viewer/
    |-- viewer.cpp            Window, controls, and consumer render loop
    |-- order_book_chart.cpp  Full-depth bid/ask bars and plot interaction
    |-- pressure_display.cpp Pressure bar and selected liquidity totals
    |-- pressure_history_chart.cpp  Consumer history sampling and rendering
    `-- order_flow_display.cpp   Rolling bid/ask flow table

tests/
|-- book_replay_tests.cpp
|-- book_replay_updates_tests.cpp
|-- terminal_display_tests.cpp
|-- replay_worker_tests.cpp
|-- order_book_pressure_tests.cpp
|-- pressure_history_tests.cpp
`-- order_flow_tests.cpp
```

Headers under `lib/` and implementations under `src/` use matching `parser/`,
`replay/`, `analytics/`, `terminal/`, and `viewer/` module folders. The parser module handles binary
records and decoded types; replay owns order state, snapshots, pacing, and the
background worker; analytics computes pressure and order-flow metrics; terminal owns text presentation;
viewer owns graphical rendering.
The terminal entry point is `src/parser/parser.cpp`; the graphical entry point is
`src/viewer/viewer.cpp`. Each executable has its own `main()`.

CMake exposes the root `lib/` directory as a public include directory, so includes
use module-qualified names such as `#include "parser/decoder.hpp"` and
`#include "replay/book_replay.hpp"`. Avoid `../` paths between source folders.
`book_snapshot.hpp` belongs to replay because both displays consume snapshots
independently of their rendering code. The terminal and graphical applications
share the same framer, decoder, order-update rules, and playback clock.

| File | Main question it answers |
|---|---|
| [messages.hpp](../lib/parser/messages.hpp) | What C++ values represent a decoded message? |
| [book_replay.hpp](../lib/replay/book_replay.hpp), [book_replay.cpp](../src/replay/book_replay.cpp) | Which decoded events belong to NVDA, and how do they change active orders? |
| [framer.hpp](../lib/parser/framer.hpp), [framer.cpp](../src/parser/framer.cpp) | Which bytes belong to the next message? |
| [decoder.hpp](../lib/parser/decoder.hpp), [decoder.cpp](../src/parser/decoder.cpp) | What do those payload bytes mean? |
| [printer.hpp](../lib/terminal/printer.hpp), [printer.cpp](../src/terminal/printer.cpp) | How should the decoded values appear in the terminal? |
| [parser.cpp](../src/parser/parser.cpp) | Which component should run next, and when is the session complete? |
| [book_snapshot.hpp](../lib/replay/book_snapshot.hpp) | What price-level data does the display own? |
| [terminal_display.hpp](../lib/terminal/terminal_display.hpp), [terminal_display.cpp](../src/terminal/terminal_display.cpp) | How are playback timing, terminal controls, and rendering handled? |
| [replay_clock.hpp](../lib/replay/replay_clock.hpp), [replay_clock.cpp](../src/replay/replay_clock.cpp) | How does feed time map to elapsed real time? |
| [replay_worker.hpp](../lib/replay/replay_worker.hpp), [replay_worker.cpp](../src/replay/replay_worker.cpp) | How does the background producer replay and publish immutable snapshots? |
| [viewer.cpp](../src/viewer/viewer.cpp), [order_book_chart.cpp](../src/viewer/order_book_chart.cpp) | How does the consumer display and control graphical playback? |

### Why separate headers and source files?

A header declares the interface other files can use. For example, `decoder.hpp` declares:

```cpp
bool decode_add_order(const std::vector<char>& payload, AddOrder& order);
```

The function body lives in `decoder.cpp`. `parser.cpp` includes the header so the compiler knows the function's parameters and return type. The linker later connects the call to its compiled implementation.

Each `.cpp` is compiled separately. CMake links the resulting object files into libraries and executables. Each executable has one application entry point: `main()` in `parser.cpp` for `itch_parser`, or in `viewer.cpp` for `itch_viewer`.

`#pragma once` at the top of each header prevents the same header from being processed multiple times within a single translation unit. It does not replace compiling the `.cpp` implementations.

## 2. Build and run

From the repository root, configure a Release build using Ninja and GCC:

```powershell
cmake -S . -B build-ninja -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release
cmake --build build-ninja --target itch_parser
```

Run the extracted file:

```powershell
.\build-ninja\itch_parser.exe .\data\S101819-v50.txt
```

To keep the preview and summary in a file:

```powershell
.\build-ninja\itch_parser.exe .\data\S101819-v50.txt > .\build-ninja\parse-output.txt
```

That redirection saves standard output. Error messages still go to standard error, which remains visible in the terminal.

The relevant [CMake configuration](../CMakeLists.txt) is:

```cmake
add_library(itch_core src/parser/framer.cpp src/parser/decoder.cpp)
target_include_directories(itch_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/lib")
target_compile_features(itch_core PUBLIC cxx_std_20)

add_executable(itch_parser
    src/parser/parser.cpp
    src/terminal/printer.cpp
)
target_compile_features(itch_parser PRIVATE cxx_std_20)
target_link_libraries(itch_parser PRIVATE itch_core book_replay terminal_display)
```

Headers are included by these source files; they do not need separate executable targets. `CMAKE_EXPORT_COMPILE_COMMANDS` also produces a compilation database for editor tooling when using Ninja. The executable links `itch_core`, `book_replay`, and `terminal_display`. The display library depends on the replay interface and shared `replay_clock`; `book_replay` links `clob` from the sibling `../clob-engine` checkout. Set `CLOB_ENGINE_SOURCE_DIR` during CMake configuration for another checkout location. Upstream benchmarks and their dependency download are disabled. The current target has no zlib dependency. The optional graphical build and its dependencies are described in [visualizer.md](visualizer.md).

Build and run both focused C++ replay tests with:

```powershell
cmake --build build-ninja --target book_replay_tests book_replay_updates_tests
ctest --test-dir build-ninja --output-on-failure -R '^nvda_(insertions|order_updates)$' --no-tests=error
```

After changing source code, the normal cycle is simply build, then run. CMake generates the build instructions, Ninja executes them, and GCC compiles and links the C++ code.

## 3. The complete data flow

```text
Uncompressed binary file
        │
        │ std::ifstream opened in binary mode
        ▼
read_frame(input, payload, record_number)
        │
        │ One complete payload in a reusable vector
        ▼
parser.cpp inspects payload[0]
        │
        │ Selects a decoder for S / R / A / F / E / C / X / D / U
        ▼
decode_...(payload, output_struct)
        │
        │ Validated layout and owning C++ field values
        ▼
Apply NVDA order events, increment counters, and optionally print a preview
        │
        └── Repeat until an accepted session ending or an error
```

**Framing** identifies the message boundaries. **Decoding** interprets fields inside those boundaries. **Dispatch** selects the right decoder. The **replay consumer**, `BookReplay`, uses the decoded order events to update retained NVDA state.

Messages are separate records, but their meaning can depend on earlier records. A deletion, for example, refers to an order previously added.

## 4. messages.hpp: the decoded data

This header contains the data types that travel between the decoder, printer, and eventually a book-replay component. It contains no file-reading or printing logic.

### The common header

```cpp
struct MessageHeader {
    std::uint16_t stock_locate{};
    std::uint16_t tracking_number{};
    std::uint64_t timestamp_ns{};
};
```

- `stock_locate` is the feed's numeric identifier for a security. System-wide events use zero.
- `tracking_number` is Nasdaq's tracking field; it is separate from an order reference.
- `timestamp_ns` holds nanoseconds since midnight. The wire field is six bytes, but a 64-bit integer provides enough space for its 48 bits.

The type byte is not stored in `MessageHeader`. `parser.cpp` has already used it to select the concrete message type.

The integer names specify their widths: `uint16_t` is an unsigned 16-bit integer, `uint32_t` is 32 bits, and `uint64_t` is 64 bits. The `{}` initializers initialize numeric fields to zero and character arrays to zero bytes when the containing objects are constructed as used here.

### Concrete message structures

| Struct | Type byte | Stored information beyond the common header |
|---|---|---|
| `SystemEvent` | `S` | Event code. |
| `StockDirectory` | `R` | Symbol, listing metadata, lot information, and security flags. |
| `AddOrder` | `A` | Order reference, side, shares, symbol, and price. |
| `AttributedAddOrder` | `F` | An `AddOrder` plus attribution. |
| `OrderExecuted` | `E` | Order reference, executed shares, and match number. |
| `OrderExecutedWithPrice` | `C` | An `OrderExecuted` plus printable flag and execution price. |
| `OrderCancel` | `X` | Order reference and canceled shares. |
| `OrderDelete` | `D` | Order reference. |
| `OrderReplace` | `U` | Original reference, new reference, replacement shares, and price. |

### Composition reuses shared fields

`F` contains the same order fields as `A`, so its structure contains an `AddOrder`:

```cpp
struct AttributedAddOrder {
    AddOrder order;
    std::array<char, 4> attribution{};
};
```

This is composition: one object contains another. Access its share quantity with `event.order.shares`, or its header with `event.order.header`.

The same pattern is used for `C`: its common execution fields live in `event.execution`, and its extra fields are `event.printable` and `event.execution_price`.

### Fixed-width text owns its bytes

Symbols use `std::array<char, 8>` and attribution uses `std::array<char, 4>`. These arrays store their bytes directly inside the decoded object. They do not point into the input buffer or require separate string allocations.

ITCH text fields are space-padded. An eight-byte symbol might be `AAPL    `, and there may be no terminating null byte. The printer must therefore supply an explicit length rather than treating `.data()` as a C string.

### These structs are not wire layouts

Do not read a payload directly into an `AddOrder` or use `sizeof(AddOrder)` as the expected message length. A C++ struct may contain padding and uses the host's native integer representation. Its in-memory size is not required to match the encoded message size.

The decoder reads explicit byte offsets and assigns values to these structs. This keeps the wire representation separate from the C++ representation.

## 5. framer.hpp and framer.cpp: finding record boundaries

The framer understands the historical BinaryFILE envelope. It does not know which payloads are orders, executions, or system events.

### The record format

```text
[two-byte payload length][payload bytes]
[two-byte payload length][payload bytes]
...
```

The length is big-endian and excludes its own two bytes. For example:

```text
00 24 | 41 ... 35 more payload bytes ...
─────   ────────────────────────────────
length  36-byte payload beginning with A
```

`0x0024` is decimal 36. The complete record occupies 38 bytes: two for the prefix and 36 for the message.

The length prefix and the type byte are different things. The prefix says how many bytes to read; the payload's first byte says how to interpret them.

### The interface

```cpp
FrameResult read_frame(std::istream& input,
                       std::vector<char>& payload,
                       std::uint64_t record_number);
```

- `input` is a reference to the stream owned by `main()`.
- `payload` is a reference to the reusable vector that the function fills.
- `record_number` is the one-based position used in error messages. The framer does not maintain a hidden record counter.

Taking `std::istream&` allows this function to read from a file stream or another input stream, such as an in-memory stream in a test. It does not require ownership of the file.

### The four possible results

```cpp
enum class FrameResult { message, session_end, end_of_file, error };
```

| Result | Meaning | What the caller should do |
|---|---|---|
| `message` | A complete, nonempty payload was read. | Inspect `payload[0]` and dispatch. |
| `session_end` | A zero-length terminator was found, with no trailing bytes. | Finish the scan successfully. |
| `end_of_file` | No prefix bytes were available at a clean record boundary. | Decide whether the session ending is acceptable. |
| `error` | Reading failed, a record was incomplete, or trailing data followed the terminator. | Stop with failure. |

Only use the payload as a new message after `FrameResult::message`. On other results, the vector may still contain old data or an incomplete payload.

### Reading the prefix

The function requests two bytes:

```cpp
char length_bytes[2];
input.read(length_bytes, sizeof(length_bytes));
```

`read()` requests an exact byte count. The stream maintains its position automatically, so the following read begins after the prefix.

If the read fails, three stream observations are important:

- `eof()` indicates that the stream reached its end.
- `bad()` indicates a serious input failure.
- `gcount()` reports how many bytes the most recent unformatted read obtained.

Zero bytes read at EOF, without `bad()`, means there is no next record. Reading only one prefix byte is a truncated record and returns `error`, even if the preceding message was End of Messages.

### Converting big-endian length bytes

```cpp
const auto high = static_cast<unsigned char>(length_bytes[0]);
const auto low = static_cast<unsigned char>(length_bytes[1]);
const std::uint16_t length = (high << 8) | low;
```

This computes `high * 256 + low`. Shifting by eight bits moves the first byte into the high position; bitwise OR combines it with the low byte.

The unsigned conversion matters because ordinary `char` can be signed. Byte values from 128 through 255 must remain positive when converted into a number.

### Reading the payload

For a nonzero length:

```cpp
payload.resize(length);
input.read(payload.data(), static_cast<std::streamsize>(payload.size()));
```

`resize()` sets the number of elements in the vector. If its existing capacity is sufficient, it reuses the allocation. `.data()` supplies the address where the stream should write the bytes. `std::streamsize` is the integer type expected by the stream read operation.

The function returns `message` only if the entire payload is read. This guarantee makes `payload[0]` safe to access: successful messages always have a positive length.

### The terminator and clean EOF

A prefix of `00 00` is a BinaryFILE terminator. The framer calls `peek()` to check that no bytes follow it. `peek()` inspects the next character without consuming it. Trailing bytes or a read failure produce `error`.

Clean physical EOF is returned separately as `end_of_file`. Whether it follows an ITCH `S/C` event is session knowledge that belongs in `parser.cpp`.

## 6. decoder.hpp and decoder.cpp: interpreting payload bytes

The public interface contains one decoding function per supported message type. For example:

```cpp
bool decode_add_order(const std::vector<char>& payload, AddOrder& order);
```

The first argument is a const reference: the decoder reads the existing vector without copying or modifying it. The second is a mutable reference: the function fills the caller's `AddOrder`. The returned `bool` indicates success.

```cpp
AddOrder order;
if (!decode_add_order(payload, order)) {
    // Stop; do not use order as a successfully decoded message.
}
```

### The decoder contract

The caller selects a decoder using `payload[0]`. Each decoder checks its exact payload size before reading its fields. The functions do not independently verify that the type byte matches the selected decoder. For example, `A` and `C` are both 36 bytes, so correct dispatch is essential.

Only use the output as a decoded message if the function returns `true`. Callers should not depend on its contents after failure, especially if they reuse an output object from a previous call.

The decoder does not open files, advance a stream, update an order book, or print successful-message previews. It currently writes validation diagnostics to `std::cerr`; successful formatting belongs in `printer.cpp`.

### read_big_endian()

The file-local helper reads an unsigned number from an explicit offset and width:

```cpp
static std::uint64_t read_big_endian(const std::vector<char>& payload,
                                    std::size_t offset, std::size_t count);
```

Its central operation is the same shift-and-combine pattern used for the prefix:

```cpp
std::uint64_t value = 0;
for (std::size_t i = 0; i < count; ++i) {
    const auto byte = static_cast<unsigned char>(payload[offset + i]);
    value = (value << 8) | byte;
}
```

For bytes `01 02 03`, the accumulated values are `0x01`, then `0x0102`, then `0x010203`. The same helper handles two-byte fields, four-byte quantities and prices, six-byte timestamps, and eight-byte references and match numbers.

The helper returns a 64-bit integer. Callers cast to `uint16_t` or `uint32_t` for narrower fields. It assumes a width of one through eight bytes and a valid range; it does not enforce those bounds itself. The current callers use fixed widths and exact message-length checks to establish them.

### File-local helpers and static

`read_big_endian()`, `decode_header()`, `decode_add_order_fields()`, and `decode_order_executed_fields()` are marked `static`. At file scope, this gives them internal linkage: they are implementation details of `decoder.cpp` and are not callable from another source file through the linker.

Here, `static` does not mean that a function's local variables keep their values between calls. Each invocation still begins with a fresh local accumulator.

### decode_header()

All nine supported message types use the same field positions:

| Payload offset | Bytes | Field |
|---|---|---|
| 0 | 1 | Message type, used by the caller for dispatch. |
| 1 | 2 | Stock locate. |
| 3 | 2 | Tracking number. |
| 5 | 6 | Timestamp in nanoseconds since midnight. |

`decode_header()` reads offsets 1 through 10 into `MessageHeader`. Together with the type byte, these fields form the 11-byte wire header.

All field offsets below are relative to the payload's type byte. They exclude the two-byte BinaryFILE prefix.

## 7. The supported message layouts

### S: System Event, 12 bytes

After the common header, offset 11 contains the one-byte event code. `decode_system_event()` checks the length and validates the code using `system_event_meaning()`.

| Code | Meaning |
|---|---|
| `O` | Start of Messages. |
| `S` | Start of System Hours. |
| `Q` | Start of Market Hours. |
| `M` | End of Market Hours. |
| `E` | End of System Hours. |
| `C` | End of Messages. |

`S/C` refers to a type `S` message carrying event code `C`. It is different from a type `C` execution message.

`system_event_meaning()` returns a pointer to the relevant text, or `nullptr` for an unknown code. The decoder uses it for validation and the printer uses it for the display description.

### R: Stock Directory, 39 bytes

`decode_stock_directory()` fills the directory structure using these offsets after the common header:

| Offset | Bytes | Struct field |
|---|---|---|
| 11 | 8 | `stock` |
| 19 | 1 | `market_category` |
| 20 | 1 | `financial_status` |
| 21 | 4 | `round_lot_size` |
| 25 | 1 | `round_lots_only` |
| 26 | 1 | `issue_classification` |
| 27 | 2 | `issue_subtype` |
| 29 | 1 | `authenticity` |
| 30 | 1 | `short_sale_threshold` |
| 31 | 1 | `ipo_flag` |
| 32 | 1 | `luld_price_tier` |
| 33 | 1 | `etp_flag` |
| 34 | 4 | `etp_leverage_factor` |
| 38 | 1 | `inverse_indicator` |

The numeric fields use the endian helper. Fixed-size text uses `std::copy_n()`, and one-byte flags are copied as characters. For example:

```cpp
std::copy_n(payload.data() + 11, 8, stock.stock.begin());
```

This copies eight bytes beginning at offset 11 into the structure's symbol array. It does not copy a pointer or depend on a null terminator.

The directory flags currently retain their raw codes. The decoder checks the layout size but does not validate every flag's allowed values or translate them all into descriptions. The decoder itself retains no symbol registry. `BookReplay` observes decoded directories and remembers only NVDA's stock-locate code for this session.

### A: Add Order, 36 bytes

| Offset | Bytes | Struct field |
|---|---|---|
| 11 | 8 | `order_reference` |
| 19 | 1 | `side`: `B` or `S`. |
| 20 | 4 | `shares` |
| 24 | 8 | `stock` |
| 32 | 4 | `price` |

`decode_add_order()` checks for exactly 36 bytes, then calls `decode_add_order_fields()`. The helper validates the side and reads the fields shared with `F`.

The reference identifies the displayed order. The quantity is the number of shares added. The price is stored as a fixed-point integer with four implied decimal places: `1151200` represents `115.1200`.

### F: Add Order with Attribution, 40 bytes

`F` has the same offsets as `A` through byte 35. Offsets 36 through 39 hold the four-byte market participant identifier, or MPID.

```text
[A-style fields: 36 bytes][attribution: 4 bytes]
```

`decode_attributed_add_order()` checks for exactly 40 bytes, calls the shared order-field helper to fill `event.order`, and copies the final four bytes into `event.attribution`.

It does not call the public `decode_add_order()` directly, because that function correctly requires the 36-byte `A` layout.

### E: Order Executed, 31 bytes

| Offset | Bytes | Struct field |
|---|---|---|
| 11 | 8 | `order_reference` |
| 19 | 4 | `executed_shares` |
| 23 | 8 | `match_number` |

`decode_order_executed()` checks the size and delegates the common execution fields to `decode_order_executed_fields()`.

An order reference identifies an order; a match number identifies an execution. Several executions can refer to the same order. This message does not carry an explicit execution-price field. Replay uses the reference to find the existing order, subtracts executed shares, and removes the order if its remaining quantity reaches zero.

### C: Order Executed with Price, 36 bytes

`C` shares the `E` fields through offset 30 and adds:

| Offset | Bytes | Struct field |
|---|---|---|
| 31 | 1 | `printable`: `Y` or `N`. |
| 32 | 4 | `execution_price` |

`decode_order_executed_with_price()` validates the size and printable flag, fills `event.execution` using the shared execution helper, then reads the extra fields.

The printable flag concerns trade reporting and volume displays. A non-printable execution is still decoded and counted. Replay subtracts its executed quantity even when the flag is `N`. Its explicit execution price is decoded and previewed but does not reprice the remaining displayed order.

### X: Order Cancel, 23 bytes

| Offset | Bytes | Struct field |
|---|---|---|
| 11 | 8 | `order_reference` |
| 19 | 4 | `canceled_shares` |

The canceled quantity is a reduction, not the new remaining quantity. The decoder extracts it; replay validates it against the referenced order, subtracts it, and removes an order whose quantity reaches zero.

### D: Order Delete, 19 bytes

The only message-specific field is the eight-byte `order_reference` at offset 11. It identifies an order whose entire remaining displayed quantity is removed by replay. There is no quantity field to decode.

### U: Order Replace, 35 bytes

| Offset | Bytes | Struct field |
|---|---|---|
| 11 | 8 | `original_order_reference` |
| 19 | 8 | `new_order_reference` |
| 27 | 4 | `shares` |
| 31 | 4 | `price` |

The replacement's shares are its new total displayed quantity. The new reference is used by subsequent updates. Side, symbol, and attribution are not repeated. Replay copies the original side and attribution, with NVDA implicit in the selected book, and assigns the new reference, total quantity, and price. The replacement joins the back of its price level rather than retaining the original FIFO priority.

## 8. printer.hpp and printer.cpp: displaying values

The printing layer accepts const references to decoded structs. It neither reads the input file nor changes the event.

The public functions mirror the supported types, such as `print_add_order()`, `print_order_cancel()`, and `print_order_replace()`. A file-local `print_header()` handles the repeated common-header output.

`print_attributed_add_order()` reuses `print_add_order(event.order)` and then prints attribution. Similarly, `print_order_executed_with_price()` prints the nested execution and adds its flag and price.

### Showing fixed-width text safely

```cpp
std::string_view(order.stock.data(), order.stock.size())
```

This creates a non-owning text view with an explicit length. It is used immediately for output while `order` is alive. It does not search beyond the array for a null terminator or allocate another string.

The surrounding brackets in output such as `Stock: [AAPL    ]` make padding visible. Directory flags that contain a space may appear blank after their label; that reflects the stored byte.

### Formatting prices without floating point

For a four-decimal price:

```text
whole part      = price / 10000
fractional part = price % 10000
```

The printer uses `std::setw(4)` and `std::setfill('0')` for the fractional part. A raw price of `1230007` prints as `123.0007`, including leading fractional zeros.

`std::setw()` applies to the next formatted field. The fill character persists, so the code restores it to a space after printing the fraction. No conversion to floating point is needed.

## 9. parser.cpp: coordinating the application

`parser.cpp` owns the execution sequence. It includes the public interfaces and keeps the stream, reusable payload vector, counters, last-event state, and a `BookReplay` instance.

### Startup

`parse_program_options()` accepts one input filename and optional display/playback flags. Without display options, the original filename-only invocation still uses the text preview and summary. `--help` shows usage without opening a file.

```cpp
std::ifstream input(options.input_path, std::ios::binary);
```

Binary mode prevents text-specific transformations. On Windows, text mode can translate newline bytes, which would invalidate binary lengths and field offsets. The `.txt` extension does not determine the stream mode.

The stream is a local object. Its destructor closes the file when `main()` exits, including on an early error return.

### Requesting frames

```cpp
const FrameResult result = read_frame(input, payload, records + 1);
```

`records` starts at zero. Passing `records + 1` supplies the number of the next attempted record for diagnostics. A complete message increments `records`; a terminator does not.

The loop handles the three non-message outcomes first. As a result, code below those checks can assume the payload is complete and nonempty.

### Deciding whether EOF is acceptable

The loop tracks `last_was_end_event`. It resets that flag before dispatching every message. Only a successfully decoded `S` with code `C` sets it to true.

If the framer returns clean EOF, the application accepts it only when this flag is true. This supports the local historical file, which lacks the zero-length BinaryFILE terminator. No command-line compatibility flag is required in the current implementation.

An `R` or any other message after `S/C` resets the flag, so later EOF is rejected. However, this is not a full session-state validator: the code does not reject every possible invalid event ordering or require all six system events.

An explicit BinaryFILE terminator is accepted independently of the final message type, including when it is the first record envelope encountered. Empty physical input without a terminator is rejected.

### Dispatching by type

The dispatch chain follows this pattern:

```cpp
if (payload[0] == 'A') {
    AddOrder order;
    if (!decode_add_order(payload, order)) {
        // Report the record number and exit with failure.
    }
    // Count the successfully decoded order and optionally preview it.
}
```

The type selects both the decoding function and the correct output structure. On failure, the decoder prints the field/layout diagnostic, and `main()` adds the message category and record number before returning one.

After successful `R`, `A`, `F`, `E`, `C`, `X`, `D`, or `U` decoding, the application forwards the object to `BookReplay`. A directory with the padded symbol `NVDA    ` selects its locate dynamically. Only matching NVDA order events change the book; other securities still contribute to the global decoder counts. Replay failures stop the scan with a record-number diagnostic.

### Counts and preview limits

The counters use `std::uint64_t`, which comfortably handles a large historical session. `preview_limit` is currently three.

- Every successfully decoded `S` is printed.
- For each of `A/F/E/C/X/D/U`, the first three applied NVDA events of that type are printed. Other securities are decoded and counted but do not receive order-event previews.
- Stock Directory retains its first-three-message preview. The selected NVDA directory is additionally printed when discovered.
- All supported records are decoded and counted, including those beyond the preview limit.
- An unsupported type increments `skipped` after its full payload has been read.

Changing the preview limit changes output volume, not the scan length. Skipping a type currently means skipping its field decoding, not seeking past unread bytes. The next prefix is already at the stream's current position.

Unsupported payloads receive no type-specific checks, and their common headers are not decoded either. The framer only establishes that their length-prefixed bytes were present.

### Completion and output

After an accepted ending, the application prints global decoder totals, counts of applied NVDA events by type, and `NVDA active orders`. Event counters are cumulative message counts; they are not share quantities or remaining-order counts. `active_orders()` reports the current number of entries in the replay map after all accepted events have been applied. A successful run returns zero; invalid arguments, file-open failure, framing failure, decoding failure, replay failure, or unexpected EOF return one.

The parser remains single-threaded. By default it parses at maximum speed and prints its usual previews and summary. With `--display`, it instead shows an in-place dashboard. `--speed` enables timestamp-based pacing, `--start` fast-forwards earlier records without skipping their book updates, and the dashboard reports progress and average processing rate. It does not save decoded events to another file.

## 10. A worked example through every layer

Consider this complete synthetic file, shown in hexadecimal:

```text
00 13
44 00 01 00 02 00 00 00 00 00 03
00 00 00 00 00 00 00 2A
00 00
```

The line breaks are for readability; the file is one uninterrupted byte stream.

### First call to read_frame()

1. The prefix `00 13` becomes decimal 19.
2. The framer resizes the payload vector to 19 bytes.
3. It reads the next 19 bytes and returns `FrameResult::message`.
4. The stream is now positioned at the final `00 00`.

### Dispatch and decoding

`payload[0]` is `0x44`, the ASCII byte for `D`. The application constructs an `OrderDelete` and calls `decode_order_delete()`.

The decoder confirms the 19-byte size, then fills:

```text
header.stock_locate    = 1
header.tracking_number = 2
header.timestamp_ns    = 3
order_reference       = 42
```

The header comes from the bytes at payload offsets 1 through 10. The order reference comes from offsets 11 through 18; its final byte is `0x2A`, decimal 42.

The decoded struct contains those values. In the current CLI, the global record and deletion counters both become one, but this message is not previewed or applied: the tiny file has no NVDA directory entry, so the replay layer has not selected a target locate. This is a framing/decoding example rather than a complete replay input. Calling `print_order_delete()` directly with the decoded struct would display the values above.

### Second call to read_frame()

The final prefix is zero. The framer verifies that there is no trailing byte and returns `session_end`. The application exits the loop and prints its summary.

The file contains one message record plus a terminator, so `Records read` is one, not two.

## 11. Ownership, lifetime, and memory use

| Object | Owner | Lifetime |
|---|---|---|
| Input stream | `main()` | Until the application returns. |
| Payload vector | `main()` | Reused for the full scan. |
| Passive NVDA book | `BookReplay`, owned by `main()` | Retains price levels and active order queues. |
| Active-reference map | `BookReplay` | Retains remaining quantity, side, price, and optional attribution for active orders. |
| Decoded event struct | Its dispatch branch | Until that branch finishes. |
| Fixed-size text arrays | Their decoded struct | Until the struct is destroyed. |
| Printing string views | Temporary printing expressions | While the referenced struct is alive. |

The framer fills the caller's vector. It does not return a borrowed span or retain its own payload buffer. The decoder copies numeric values and fixed-width text into owning structs. A decoded event therefore does not depend on the payload remaining unchanged.

The next `read_frame()` may resize and overwrite `payload`. Any pointer into that vector must not be retained across reads. If a future consumer needs to queue events, it should store owning event values or otherwise provide a suitable lifetime.

There is no custom 4 MiB reader buffer in this version. The code requests one prefix and one payload at a time through the stream, which may buffer file I/O internally. Vector capacity is reused and may grow when a larger message appears.

The two-byte prefix can represent payload lengths up to 65,535 bytes. The vector's logical payload size is bounded by that value, although its allocated capacity can be larger because of the container's growth strategy. The code never stores the entire multi-gigabyte file or the complete event history.

Current decoded structs use integers and fixed arrays rather than dynamically allocated strings. Decoding does not intentionally allocate a new event object on the heap for every record. The passive book and replay map allocate storage for active NVDA orders. Full fills, full cancellations, deletions, and replacements remove old metadata and passive-book entries. Storage therefore follows peak active state rather than retaining every historical add. The two representations intentionally duplicate some order fields so the replay layer can validate the passive library's preconditions.

## 12. Errors, validation, and current limits

| Situation | Responsible component | Result |
|---|---|---|
| File cannot be opened | `parser.cpp` | Print error and return one. |
| Only one prefix byte remains | Framer | `error`, even after `S/C`. |
| Prefix specifies more payload bytes than are available | Framer | `error`. |
| Bytes follow a zero-length terminator | Framer | `error`. |
| Clean EOF follows a valid final `S/C` | Application | Accept and report the missing BinaryFILE terminator. |
| Clean EOF occurs elsewhere | Application | Reject as unexpected. |
| A supported type has the wrong size | Decoder | Return false before reading fields. |
| An `S` code is unknown | Decoder | Return false. |
| An `A` or `F` side is not `B`/`S` | Decoder | Return false. |
| A `C` printable flag is not `Y`/`N` | Decoder | Return false. |
| An NVDA update references an inactive order | Replay | Reject before mutation and report its reference. |
| An NVDA reduction is zero or exceeds the remainder | Replay | Reject before calling the passive library. |
| A replacement has zero shares or an already-active new reference | Replay | Preserve the original order and reject. |
| A type has no decoder | Application | Count as skipped; its body is not validated. |

Layout validation is not complete protocol or book validation. The decoder does not check every flag, timestamp range, price bound, quantity, reference relationship, or session transition. NVDA replay additionally checks symbol/locate consistency, positive add quantities, valid sides, duplicate active references, missing update references, reduction bounds, and replacement constraints. It validates `C` printable flags even when invoked directly without the decoder. It does not retain a history of all past order IDs or validate every protocol/session invariant.

The parser accepts uncompressed historical BinaryFILE input. It does not detect or decompress gzip, handle PCAP/network framing, calculate checksums, or verify archive integrity. Supplying a `.gz` file directly will not work.

Before adding NVDA tracking, the parser refactor was checked against 38 small cases and a full-file output comparison for identical behavior. Those temporary checks are not a permanent parser test harness. Two focused NVDA replay suites are registered with CTest, alongside the terminal and worker suites described below. `nvda_insertions` ([source](../tests/book_replay_tests.cpp)) checks routing, insertion fields, price-level depth, FIFO, attribution retention, and invalid insertion input. `nvda_order_updates` ([source](../tests/book_replay_updates_tests.cpp)) checks partial/full executions and cancellations, deletion, replacement metadata and priority, invalid-update state preservation, and cross-symbol isolation. Both use explicit runtime checks that remain active in Release builds.

For the local `S101819-v50.txt` development dataset, the verified full scan reported:

```text
Records read: 302347067
System Events decoded: 6
Stock Directories decoded: 8887
Add Orders decoded: 132547823
Attributed Add Orders decoded: 1328373
Order Executed messages decoded: 7003614
Order Executed With Price messages decoded: 106494
Order Cancels decoded: 2752498
Order Deletes decoded: 128766419
Order Replacements decoded: 24444132
Other messages skipped: 5388821
```

These are reference observations for this dataset, not expected counts for every ITCH file. Successful decoding and framing do not prove full validity of skipped message bodies. Replay correctness is also checked through deterministic state transitions and a full-session scan, but neither substitutes for a complete protocol/session validator.

## 13. Adding another decoder

The existing separation gives each change a clear destination:

1. **Describe the result in `messages.hpp`.** Add a struct with owning fields. Reuse `MessageHeader` and composition where the layouts share data.
2. **Declare the interface in `decoder.hpp`.** Follow the `bool decode_...(const std::vector<char>&, MessageType&)` pattern.
3. **Implement it in `decoder.cpp`.** Check the exact payload size before reading any field, then use explicit offsets, endian reads, and fixed-width copies.
4. **Add optional preview output in `printer.hpp` and `printer.cpp`.** Keep formatting outside the decoder. Use explicit lengths for text and integer formatting for prices.
5. **Add a dispatch branch and counter in `parser.cpp`.** Increment the count only after successful decoding and apply the preview limit independently of decoding.
6. **Check independent wire examples.** Use known byte sequences with expected values, including high-bit bytes, wrong sizes, and invalid constrained fields. Check interleaved message types and unchanged EOF behavior.
7. **Update this guide's supported layouts and expected behavior.**

The framer usually needs no change when a new ITCH type is added. Its length-prefix job is independent of the message layout.

The public helpers assume the caller dispatches correctly. If decoding is later exposed to other applications, stronger type-byte validation and a persistent unit-test target would be useful follow-up changes.

## 14. Moving toward order-book replay

`BookReplay` now applies the complete set of supported displayed-order updates for NVDA. The class operates on decoded structs; no changes to framing are needed when book behavior changes.

### Selecting NVDA and routing events

`on_stock_directory()` compares the eight-byte symbol against `NVDA    ` and remembers its nonzero stock-locate code for this session. It rejects conflicting directory mappings. The locate is discovered rather than hard-coded.

Adds must match both that locate and the symbol. Other updates do not carry the symbol, so they are routed by their header's locate before any reference lookup. An event for another locate is ignored successfully, even if its reference happens to match an NVDA order. If the target locate has not been discovered, update messages cannot be identified as NVDA and are ignored; supply a complete session including its directory records. A recognizable NVDA add before its directory is an error.

The class supports one target symbol and one session. It does not automatically reset itself for another trading day.

### Why there are two order-state structures

The passive `clob::order_book` maintains ordered bid/ask price levels and FIFO queues. It provides `contains()`, `consume_order()`, `cancel_order()`, and `add_order()`, but it does not expose an arbitrary order's remaining quantity and metadata by reference.

The replay layer therefore also maintains:

```cpp
std::unordered_map<clob::OrderId, TrackedOrder> orders_;
```

The key is the current order reference. Its value is:

```cpp
struct TrackedOrder {
    clob::Order order;
    std::optional<std::array<char, 4>> attribution;
};
```

`clob::Order` stores the reference, side, price, and remaining quantity. The optional attribution is absent for `A` and present for `F`, including any padding in the four original bytes. NVDA's identity is implicit in this single-symbol book, so it need not be copied into every map entry.

The map serves two purposes:

1. Establish the passive library's preconditions before changing state. `consume_order()` assumes that the reference exists and the positive reduction does not exceed the order's size; these conditions must be checked in Release builds too.
2. Retain side and attribution when a `U` message supplies only new reference, quantity, and price.

After each successful public replay call, the map and passive book describe the same active references and remaining quantities. Validation failures do not change either representation or increment applied-event counters.

`book()` exposes a const reference for price-level and best-order inspection. `find_order(reference)` returns a pointer to retained metadata or null for an inactive reference. Treat that pointer as a short-lived observation and do not retain it across replay updates. `active_orders()` returns the map's entry count, not the sum of historical inserts.

### A and F: insertion

`on_add_order()` and `on_attributed_add_order()` share `insert_order()`, which filters the symbol/locate and checks positive quantity and valid side. It converts the side to `clob::Side` and preserves the ITCH fixed-point price.

`insert_tracked_order()` then stages a metadata entry and calls `book_.add_order()`. An already-active reference is rejected. If passive-book insertion throws, the newly staged metadata is erased before the failure is reported. `F` stores its MPID in the map; the passive library itself does not have an attribution field.

The `A` and `F` insertion counters increase only for successful NVDA adds. Replacements do not increment them.

### E, C, and X: shared quantity reduction

These events use the same `reduce_order()` helper:

```text
Find reference -> validate quantity -> consume passive order -> update metadata
```

The helper first filters the locate. For NVDA it requires an active metadata entry, a matching passive-book reference, and `0 < reduction <= remaining quantity`. An unknown reference, zero reduction, or excessive reduction fails before mutation.

It then calls `book_.consume_order(reference, quantity)` and subtracts the same quantity from metadata. The library removes an order and its empty level when fully consumed. If the metadata quantity reaches zero, the helper erases that map entry too.

| Replay method | Quantity consumed | Additional rule |
|---|---|---|
| `on_order_executed()` | `executed_shares` from `E`. | Match number is decoded but not retained as a trade ledger. |
| `on_order_executed_with_price()` | `execution.executed_shares` from `C`. | `Y` and `N` both consume shares; execution price does not reprice the remaining order. |
| `on_order_cancel()` | `canceled_shares` from `X`. | The value is a subtraction, not a replacement total. |

Partial reductions preserve the order's FIFO position because they mutate the existing library order rather than removing and reinserting it.

For example:

```text
A: reference 1001, buy 100 shares
E: reference 1001, execute 40 -> 60 remain
X: reference 1001, cancel 10  -> 50 remain
C: reference 1001, execute 50, printable N -> order removed
```

Each corresponding applied-event counter increases only after a successful NVDA reduction. It counts messages, not shares.

### D: deleting the remaining order

`on_order_delete()` ignores other locates, requires an active NVDA reference, and calls `book_.cancel_order()`. It erases metadata only after the passive cancellation succeeds.

No quantity is supplied in `D`: the entire remainder is removed. A deletion for an unknown reference fails rather than being treated as an idempotent no-op. Deleting the last order at a level removes that level from the passive book.

### U: replacement and metadata preservation

`on_order_replace()` requires an existing original reference, a positive replacement quantity, and a distinct new reference that is not currently active.

It copies the original `TrackedOrder`, preserving its side and optional attribution. Then it assigns:

- `id = new_order_reference`;
- `size = shares`, which is the replacement's new total;
- `price = price` from the replacement message.

The implementation stages the new metadata and passive order **before** removing the original. This way, an allocation or insertion failure leaves the original intact. The class is single-threaded and does not publish the temporary intermediate state.

After staging succeeds, it cancels the original passive order and erases the original map key. If original cancellation unexpectedly fails, it removes the staged replacement and reports failure. Insertion can rehash the unordered map, so the old entry is erased by its key rather than through an iterator saved before insertion.

Because the replacement is inserted as a new order, it joins the back of its destination price-level queue. Even a same-price replacement receives fresh FIFO priority. The active order count is unchanged by a successful replacement.

Subsequent updates must use the new reference. An execution using the old, now-inactive reference is rejected.

### Application wiring and summary

`parser.cpp` forwards every successfully decoded `A/F/E/C/X/D/U` message to its corresponding `on_...()` method. An unrelated-symbol event returns success without changing NVDA state. A failed NVDA update stops the scan and adds the input record number to the diagnostic.

The final output separates global decoder totals from NVDA applied-event counts. It also prints the number of currently active NVDA references. A full-session book can be empty after the session's order removals; an empty final book does not mean no orders were tracked during the day.

The verified full replay of the local `S101819-v50.txt` file reported:

```text
NVDA stock locate: 5691
NVDA A insertions: 214914
NVDA F insertions: 2117
NVDA E executions: 21027
NVDA C executions: 80
NVDA X cancellations: 100
NVDA D deletions: 201542
NVDA U replacements: 72115
NVDA active orders: 0
```

The book reached zero through the applied events. Neither `S/C` nor the BinaryFILE terminator clears it automatically, so an input ending earlier can legitimately retain active orders. These observed event counts are specific to this historical session.

The focused tests check both representations: reference presence, exact remaining quantity, level depth, best order, and FIFO priority. Replacement tests include partially filled attributed orders, same-price priority loss, active-ID collisions, zero quantities, and later updates to the new reference.

### Boundaries and further work

Replay reconstructs displayed order state from the events it receives. It does not generate matches, maintain an execution tape, calculate trade statistics, or model hidden liquidity. The current code still skips trading-status and other undecoded message types, and it does not implement a complete session-state machine or an independent all-day reference-history validator.

Owning book snapshots and a live terminal depth display are now implemented. Useful next additions are saved snapshots at selected timestamps, a trading-status decoder, and broader invariants or comparison against an independent replay implementation. Additional symbols should use separately routed state rather than mixing their price levels into the same book.

## 15. Reading order and glossary

For a first pass, read these files in order:

1. [messages.hpp](../lib/parser/messages.hpp): understand what values each decoder produces.
2. [framer.hpp](../lib/parser/framer.hpp), then [framer.cpp](../src/parser/framer.cpp): understand the record envelope and four outcomes.
3. [decoder.hpp](../lib/parser/decoder.hpp), then [decoder.cpp](../src/parser/decoder.cpp): follow the endian helper and one decoder at a time.
4. [parser.cpp](../src/parser/parser.cpp): connect framing, dispatch, counters, and session handling.
5. [printer.cpp](../src/terminal/printer.cpp): inspect how decoded values become display text.

| Term | Meaning here |
|---|---|
| Binary mode | Read bytes without text-specific translation. |
| BinaryFILE | The historical file envelope with two-byte length prefixes. |
| Record | One length prefix and its payload. |
| Payload | Message bytes after the prefix, starting with the type byte. |
| Framing | Finding and extracting complete payloads. |
| Decoding | Converting payload fields into C++ values. |
| Dispatch | Choosing a decoder based on the message type. |
| Big-endian | Encoding an integer with its most significant byte first. |
| Offset | A zero-based position; decoder offsets are relative to the payload. |
| Reference parameter | A function parameter that refers to an existing caller-owned object. |
| Composition | Building a structure by containing another structure. |
| Fixed-point price | An integer with an implied scale, here 10,000 for four decimals. |
| Capacity | The vector's allocated storage, which can exceed its current size. |
| EOF | Physical end of the input stream; not automatically a complete session. |
| Replay | Applying historical events in sequence to reconstruct state. |

Protocol references:

- [Nasdaq TotalView-ITCH 5.0 specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHSpecification_5.0.pdf)
- [Nasdaq BinaryFILE specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/binaryfile.pdf)

The source files are the authority for current behavior. Keep this guide synchronized as new message types, validation, tests, or replay components are added.


## 16. Terminal display and playback

The terminal display is optional. The original filename-only invocation and parser/replay behavior remain available without it. To watch the full file at maximum processing speed:

```powershell
cmake --build build-ninja --target itch_parser
.\build-ninja\itch_parser.exe --display .\data\S101819-v50.txt
```

To watch the regular-market period at an accelerated pace:

```powershell
.\build-ninja\itch_parser.exe --display --speed 100 --start 09:30:00 .\data\S101819-v50.txt
```

`--start` is a playback starting point, not a file seek or event filter. Every earlier record is still parsed and applied at full speed so the book is correct when paced playback begins. Times refer to the feed's nanoseconds-since-midnight timestamps, not the computer's current clock.

### Options and controls

| Option | Meaning |
|---|---|
| `--display` | Enable the terminal dashboard. |
| `--speed N` | `0` means unpaced maximum speed; positive multipliers range from `0.01` to `1000000`. Default: `0`. |
| `--start HH:MM:SS` | Replay earlier timestamps fast, then start the playback clock at the first eligible timing checkpoint. |
| `--levels N` | Request 1-20 price levels per side. Default: 5. |
| `--refresh N` | Limit interactive redraws to 1-30 per second. Default: 10. |
| `--help` | Print usage. |

Supplying a display setting also enables the dashboard, so `--speed 50` implies `--display`. Options can appear before or after the filename. Use `--` before a filename that begins with a dash.

| Key | Action |
|---|---|
| Space | Pause or resume parsing and playback. |
| `+` / `=` | Double paced speed; switch from FAST to 1x. |
| `-` | Halve paced speed; switch from FAST to 1x. |
| `f` | Return to unpaced maximum speed. |
| `q` | Stop early, preserving the final partial book display. |
| Ctrl+C | Request the same graceful stop in display mode. |

A user stop is labelled `STOPPED BY USER`, not `COMPLETE`, and returns zero. It does not require reaching a session terminator. Parsing/replay errors still return a nonzero exit code. In an interactive terminal the cursor and modified terminal modes are restored on completion, user stop, or an ordinary error return.

### What the screen shows

The dashboard replaces per-message previews with a compact book view:

```text
NVDA ORDER BOOK  |  RUNNING
Time 09:30:01.250000000 | locate 5691 | 100x
Records ... | ... msg/s | elapsed ...s
[####----------------] ...% | .../... MiB
Active orders: ... | Spread: ...
Last feed: ... | Last NVDA: ... | System event: ...
---------------------------------------------------------------------------
             BID (buy)               |              ASK (sell)
      PRICE    SHARES ORDERS DEPTH    |       PRICE    SHARES ORDERS DEPTH
   185.4200       600     3 ######## |    185.4300       350     2 ####
...
```

The prices and quantities in this illustration are examples, not observations from the local archive.

Each row aggregates all remaining orders at that price. `SHARES` is level quantity and `ORDERS` is the number of active references at the level. Bids are sorted highest first and asks lowest first. Relative share bars make size differences visible. Full-side share totals include levels outside the requested display depth.

The spread is best ask minus best bid in the same fixed-point units used by replay. One-sided or empty books show `--` for the spread; zero and negative spreads are labelled `LOCKED` and `CROSSED`. These labels describe displayed order state, not a validated market/trading status. A trading-status decoder is still outside the current implementation.

Progress is the fraction of file bytes whose records have been processed. The next prefetched record is not counted until it is applied. A zero-length terminator contributes its two bytes. Small files use byte units; larger files use MiB. Average messages/second includes pacing, pauses, snapshot construction, and display overhead, so it is not an isolated parser benchmark.

The last feed type can concern any security, while the last NVDA event is a supported update for the selected book. The system-event field shows the last decoded `S` event code. An ending code `C` is distinct from type `C` execution updates.

### BookSnapshot: owning level data

[book_snapshot.hpp](../lib/replay/book_snapshot.hpp) defines `PriceLevelSnapshot` and `BookSnapshot`. The latter contains ordered bid/ask level vectors, total bid/ask shares, the active-order count, the selected locate, and full bid/ask price-level counts measured before the requested-depth limit.

`BookReplay::snapshot(levels)` is const. It iterates the active-reference map, groups remaining quantities by side and price, counts orders, sorts the price levels, and copies the requested depth into the result. It does not modify the passive book or replay metadata. The passive library has no public level iterator, so the display derives its levels from the already-maintained reference map rather than changing that external library.

A snapshot owns its values. It stays unchanged if the underlying orders are later filled, deleted, or replaced. This allows the formatter to work independently from live mutation. Snapshot construction allocates temporary price maps and result vectors and costs work proportional to active state; it happens only when a frame is actually rendered, not for each input record.

### ReplayProgress and the committed-state boundary

`ReplayProgress` holds processed records and bytes, file size, the last committed timestamp, skipped-message count, and recent type codes. It is display metadata and does not replace the parser's event counters or book state.

The display integration has three steps:

```text
Read a frame and inspect its timestamp
    -> before_message(): handle controls and wait if this event is in the future
    -> decode and apply the event
    -> update ReplayProgress and optionally redraw
```

Waiting occurs before mutation. While awaiting a future timestamp, the screen therefore continues to show the previous committed book rather than displaying an execution or add before its playback time.

The timestamp helper reads the common six-byte timestamp for display timing, including otherwise skipped message types. For a payload shorter than the common header, it retains the previous display timestamp; the supported decoder still performs its normal validation. Using a timestamp for pacing does not mean an unsupported message body has been validated.

### ReplayClock and pacing

`ReplayClock`, declared in [replay_clock.hpp](../lib/replay/replay_clock.hpp) and implemented in [replay_clock.cpp](../src/replay/replay_clock.cpp), maps feed time to `std::chrono::steady_clock`, whose passage is independent of changes to the system wall clock. The terminal and graphical producer share this implementation. It starts at the first eligible timestamp and computes how long a future event should wait at the selected multiplier. Earlier or backwards timestamps are processed without a negative delay; the parser never sorts or reorders messages.

A pause freezes the playback clock. Resuming moves its wall-time anchor so paused wall time does not advance market playback. A speed change preserves the current playback position. Switching from FAST to a paced speed anchors at the current committed timestamp, avoiding a wait based on a stale timestamp from the beginning of the file.

Timing/control checks occur in batches of up to 4,096 records and across market-time gaps of at least 20 ms. While waiting or paused, the loop sleeps in short 20 ms intervals and continues handling keys and refreshing the old state. This is approximate, batched visual playback, not a precise event-delivery scheduler or a guarantee that processing can sustain the requested multiplier.

### TerminalDisplay and formatting

`TerminalDisplay` owns a private `Impl` through a `std::unique_ptr`. This keeps Windows/POSIX terminal handles, keyboard configuration, signal handling, and restoration logic out of its public header and out of `parser.cpp`.

`format_terminal_view()` is a separate pure function that turns an owning `TerminalView` into plain text. It contains no cursor-control sequences and can be tested using synthetic snapshots. It uses explicit fixed-point formatting for prices and sanitizes non-printable type bytes before displaying them.

For a supported interactive terminal, `TerminalDisplay` enables cursor-control support, hides the cursor, and redraws the same screen area at the requested maximum refresh rate. Terminals at least 58 columns wide use side-by-side levels; share bars are included from 78 columns. Narrower terminals stack the two sides vertically. When height is tight, a compact layout hides auxiliary statistics first so requested depth takes priority. Only then is the row count reduced to fit.

The footer distinguishes displayed depth from actual book depth. For example, `Levels 5/5 | book 18/21` means five rows are shown out of five requested, while the full book contains 18 bid prices and 21 ask prices. `[height limit]` indicates that the terminal is hiding some of the requested snapshot rows. If the book itself has only two prices on each side, the footer instead reports `book 2/2`. Increasing `--levels` changes the snapshot depth limit; enlarging the terminal gives the renderer more physical space. Neither action manufactures price levels that are absent from the book.

The keyboard is polled without waiting for Enter. Windows uses console support and the CRT keyboard functions; POSIX terminals use noncanonical, no-echo input with their original settings restored afterward. No external terminal library is required.

If standard output is redirected or terminal control is unavailable, the program emits only initial and final plain-text snapshots with no escape sequences. In that mode keyboard controls are unavailable; explicit pacing options still apply, and Ctrl+C can stop the process gracefully. Use the ordinary filename-only invocation when you want the original detailed text previews and counts.

### Display checks

`terminal_display_tests` is registered with CTest as `terminal_display`. Its checks cover:

- Aggregation, ordering, depth limits, total shares, and snapshots remaining unchanged after later updates.
- Snapshot quantities agreeing with passive-book depth.
- Catch-up, speed changes, pause/resume, backwards timestamps, and invalid speeds, using injected time points rather than real sleeps.
- Command-line defaults, valid options, and rejected values.
- Empty, locked, and crossed books; explicit timestamp/price formatting; narrow layouts; and plain output without escape injection.

Build and run the local suites with:

```powershell
cmake --build build-ninja --target itch_parser book_replay_tests book_replay_updates_tests terminal_display_tests
ctest --test-dir build-ninja --output-on-failure -R '^(nvda_insertions|nvda_order_updates|terminal_display)$' --no-tests=error
```

## 17. Graphical producer and consumer

The optional `itch_viewer` executable uses a background **producer** and a main-thread
**consumer**. The producer owns the file stream, `BookReplay`, and playback clock.
It reads records, decodes supported messages, and applies NVDA updates in file order.
The consumer owns the window, processes controls, and draws the most recent snapshot.

`ReplayWorker` in [replay_worker.hpp](../lib/replay/replay_worker.hpp) exposes
`start()`, `set_paused()`, `set_speed()`, `request_stop()`, and `latest()`. Its
implementation in [replay_worker.cpp](../src/replay/replay_worker.cpp) reuses the
existing framing, decoding, and order-update components. The two application entry
points have separate dispatch loops because their control and output lifecycles
differ; the binary layouts and book mutation rules stay in shared modules.

After applying events, the worker periodically builds a full-depth owning snapshot.
It publishes a `std::shared_ptr<const WorkerSnapshot>` through a mutex-protected
latest pointer. The window briefly locks to copy that pointer, then renders without
holding the lock. Published objects are immutable, so the consumer cannot observe
a half-applied update or access an invalidated live-book reference. The channel
keeps the latest frame rather than accumulating an unlimited queue.

Every input event still reaches the producer. A slow consumer can skip intermediate
display snapshots without losing order updates. The default publication rate is
10 Hz, independently of the window's rendering rate. Memory depends on active
orders and current snapshots, rather than the size of the input file.

[viewer.cpp](../src/viewer/viewer.cpp) owns GLFW, Dear ImGui, ImPlot, and the OpenGL
context on the main thread. [order_book_chart.cpp](../src/viewer/order_book_chart.cpp)
draws green bid bars to the left and red ask bars to the right, with price on the
vertical axis and remaining shares on the horizontal axis. Every populated price
level is included. The centered view shows the area near the best prices; **Fit
entire book**, zoom, and pan expose other regions.

Pause and speed requests use a separate control mutex and wake the producer's
condition variable. Stop is cooperative through a `std::jthread` stop token.
Restart and window shutdown stop and join the worker before releasing its state.
Failures publish an error snapshot while preserving the last committed book.

Enable the graphical build with `-DBUILD_VIEWER=ON` and build the `itch_viewer`
target. That option fetches pinned graphics dependencies; ordinary parser and
worker builds can leave it off. See [visualizer.md](visualizer.md) for complete
build/run commands, controls, threading details, and verification instructions.

The `replay_worker` CTest suite checks order lifecycle updates, immutable snapshots,
pause/resume, stopping, errors, and multiple concurrent consumers. Together with
the two NVDA suites, terminal suite, pressure suite, and pressure-history suite,
seven automated project suites (including order flow) cover replay, publication,
presentation, and analytics.

### Consumer order-book pressure

[order_book_pressure.hpp](../lib/analytics/order_book_pressure.hpp) declares the pure
`calculate_order_book_pressure(snapshot, levels)` function. Its default depth is
five populated prices on each side. The implementation in
[order_book_pressure.cpp](../src/analytics/order_book_pressure.cpp) sums their
remaining shares and returns `(bid - ask) / (bid + ask)`, selected totals, and actual
level counts. An empty book returns no imbalance value; a nonempty one-sided book
returns `+1` for bids or `-1` for asks. The function reads already-sorted snapshot
vectors and never accesses or modifies the producer's live book.

[pressure_display.cpp](../src/viewer/pressure_display.cpp) calls this function from
the main-thread consumer and draws its signed bar, score, and totals above the
depth chart. The score describes displayed liquidity at the selected prices,
rather than executions or a history of order flow. A five-level limit excludes
deeper levels but can still include distant prices when few nearer levels exist.
See [the pressure guide](visualizer.md#order-book-pressure) for the precise behavior
and edge cases. The focused test suite verifies depth selection, distant sixth
levels, numeric limits, and changing pressure after real replay updates.

The consumer also feeds these results into [PressureHistory](../lib/analytics/pressure_history.hpp),
a fixed-capacity 3,600-sample ring. Samples own replay timestamps, committed record
counts, and optional pressure values. Only advancing record counts add samples;
paused/status-only publications do not fill the buffer. The chart in
[pressure_history_chart.cpp](../src/viewer/pressure_history_chart.cpp) plots the
retained values against replay time, with gaps for unavailable pressure. Restart
clears history. This sampled scalar history does not retain old books or reconstruct
every event. See [the history guide](visualizer.md#pressure-history) for controls,
sampling limits, and timestamp behavior.

### Producer order flow

[OrderFlow](../lib/analytics/order_flow.hpp) accumulates every successfully applied
NVDA A/F/E/C/X/D/U update in the producer. Dispatch captures the resting side and
remaining quantity before deletions/replacements invalidate the old reference;
rejected updates do not contribute. The accumulator tracks added, cancelled,
executed, replacement-added, and replacement-removed shares per side over an exact
rolling 10-second replay-time window, plus cumulative totals. Other committed
messages advance the window so old activity expires even when NVDA is quiet.

The producer copies these totals into `WorkerSnapshot::order_flow`. The consumer
table reads the immutable copy, so skipped render frames cannot drop underlying
flow events. Ask executions contribute positively to the displayed execution
imbalance; bid executions contribute negatively. This describes displayed share
consumption and excludes non-displayed trades. It is distinct from the pressure
indicator and its sampled history. See [order-flow measurements](visualizer.md#order-flow-measurements)
for event semantics, interval boundaries, backward timestamps, and limitations.
