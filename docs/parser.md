# How the ITCH parser works

This guide explains the current C++ parser file by file, then follows a record from its bytes on disk to a decoded message. It is intended to be read alongside the source as the project develops.

The application reads an **already decompressed Nasdaq historical BinaryFILE**. It frames each record, decodes the supported ITCH message types into C++ structs, prints a limited preview, and reports counts. The first replay stage now retains NVIDIA (`NVDA`) `A` and `F` insertions in the passive `clob::order_book`. Executions, cancellations, deletions, and replacements are decoded but are not applied to that book yet. Its stored quantities therefore do not represent current remaining liquidity.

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

## 1. The files and their responsibilities

```text
lib/
??? messages.hpp    Decoded message structures
??? book_replay.hpp NVDA selection and insertion-replay interface
??? framer.hpp      Record-reading interface and result enum
??? decoder.hpp     Public decoding function declarations
??? printer.hpp     Preview-printing function declarations

src/
??? book_replay.cpp NVDA A/F insertions into the passive clob order book
??? framer.cpp      BinaryFILE length-prefix and payload reading
??? decoder.cpp     Layout validation and field extraction
??? printer.cpp     Human-readable output formatting
??? parser.cpp      main(), dispatch, counters, and session handling
```

Headers live in the root `lib/` directory; implementations live in `src/`.
CMake exposes `lib/` as a public include directory on `book_replay`, so the parser
and replay tests inherit that search path. Includes such as `#include "decoder.hpp"`
continue to work without adding relative directory paths to the source code.

| File | Main question it answers |
|---|---|
| [messages.hpp](../lib/messages.hpp) | What C++ values represent a decoded message? |
| [book_replay.hpp](../lib/book_replay.hpp), [book_replay.cpp](../src/book_replay.cpp) | Which decoded adds belong to NVDA, and how are they inserted? |
| [framer.hpp](../lib/framer.hpp), [framer.cpp](../src/framer.cpp) | Which bytes belong to the next message? |
| [decoder.hpp](../lib/decoder.hpp), [decoder.cpp](../src/decoder.cpp) | What do those payload bytes mean? |
| [printer.hpp](../lib/printer.hpp), [printer.cpp](../src/printer.cpp) | How should the decoded values appear in the terminal? |
| [parser.cpp](../src/parser.cpp) | Which component should run next, and when is the session complete? |

### Why separate headers and source files?

A header declares the interface other files can use. For example, `decoder.hpp` declares:

```cpp
bool decode_add_order(const std::vector<char>& payload, AddOrder& order);
```

The function body lives in `decoder.cpp`. `parser.cpp` includes the header so the compiler knows the function's parameters and return type. The linker later connects the call to its compiled implementation.

Each `.cpp` is compiled separately. CMake links the resulting object files into one executable. There is still only one application entry point: `main()` in `parser.cpp`.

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
add_executable(itch_parser
    src/parser.cpp
    src/framer.cpp
    src/decoder.cpp
    src/printer.cpp
)
target_compile_features(itch_parser PRIVATE cxx_std_20)
```

Headers are included by these source files; they do not need separate executable targets. `CMAKE_EXPORT_COMPILE_COMMANDS` also produces a compilation database for editor tooling when using Ninja. The executable additionally links the `book_replay` library, which links `clob` from the sibling `../clob-engine` checkout. Set `CLOB_ENGINE_SOURCE_DIR` during CMake configuration for another checkout location. Upstream benchmarks and their dependency download are disabled. The current target has no zlib dependency.

Build and run the focused C++ replay test with:

```powershell
cmake --build build-ninja --target book_replay_tests
ctest --test-dir build-ninja --output-on-failure -R '^nvda_insertions$' --no-tests=error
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
Increment the relevant counter and optionally print a preview
        │
        └── Repeat until an accepted session ending or an error
```

**Framing** identifies the message boundaries. **Decoding** interprets fields inside those boundaries. **Dispatch** selects the right decoder. A future **replay consumer** will use the decoded fields to update an order book.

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

An order reference identifies an order; a match number identifies an execution. Several executions can refer to the same order. This message does not carry an explicit execution-price field, so interpreting its price during replay requires the order's stored state.

### C: Order Executed with Price, 36 bytes

`C` shares the `E` fields through offset 30 and adds:

| Offset | Bytes | Struct field |
|---|---|---|
| 31 | 1 | `printable`: `Y` or `N`. |
| 32 | 4 | `execution_price` |

`decode_order_executed_with_price()` validates the size and printable flag, fills `event.execution` using the shared execution helper, then reads the extra fields.

The printable flag concerns trade reporting and volume displays. A non-printable execution is still decoded and counted. When replay is added, its executed quantity still needs to reduce the order's remaining shares.

### X: Order Cancel, 23 bytes

| Offset | Bytes | Struct field |
|---|---|---|
| 11 | 8 | `order_reference` |
| 19 | 4 | `canceled_shares` |

The canceled quantity is a reduction, not the new remaining quantity. A future book consumer will subtract it from the referenced order. The current decoder only extracts it.

### D: Order Delete, 19 bytes

The only message-specific field is the eight-byte `order_reference` at offset 11. It identifies an order whose remaining displayed quantity should be removed during replay. There is no quantity field to decode.

### U: Order Replace, 35 bytes

| Offset | Bytes | Struct field |
|---|---|---|
| 11 | 8 | `original_order_reference` |
| 19 | 8 | `new_order_reference` |
| 27 | 4 | `shares` |
| 31 | 4 | `price` |

The replacement's shares are its new total displayed quantity. The new reference is used by subsequent updates. Side, symbol, and attribution are not repeated; a future replay component must retain those from the original order.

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

`argc` must be two: the executable name and one input filename. `argv[1]` supplies that filename.

```cpp
std::ifstream input(argv[1], std::ios::binary);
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

After successful `R`, `A`, or `F` decoding, the application forwards the object to `BookReplay`. A directory with the padded symbol `NVDA    ` selects its locate dynamically. Only matching adds enter the book; other securities still contribute to the global decoder counts. Replay failures also stop the scan with a record-number diagnostic.

### Counts and preview limits

The counters use `std::uint64_t`, which comfortably handles a large historical session. `preview_limit` is currently three.

- Every successfully decoded `S` is printed.
- For `A` and `F`, the first three NVDA insertions of each type are printed. Other securities are decoded and counted but do not receive add previews.
- Other supported non-system types retain their first-three-message previews. The selected NVDA directory is additionally printed when discovered.
- All supported records are decoded and counted, including those beyond the preview limit.
- An unsupported type increments `skipped` after its full payload has been read.

Changing the preview limit changes output volume, not the scan length. Skipping a type currently means skipping its field decoding, not seeking past unread bytes. The next prefix is already at the stream's current position.

Unsupported payloads receive no type-specific checks, and their common headers are not decoded either. The framer only establishes that their length-prefixed bytes were present.

### Completion and output

After an accepted ending, the application prints global decoder totals and NVDA insertion totals if the symbol was found. The latter are historical insertions, not current active-order counts. A successful run returns zero; invalid arguments, file-open failure, framing failure, decoding failure, replay failure, or unexpected EOF return one.

The current parser is single-threaded and processes records as quickly as it can. It does not sleep according to timestamps, display continuous progress, report throughput, or save decoded events to another file.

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

The printer displays those values. The record and deletion counters both become one. This is a decoding example only: no actual order is looked up or deleted.

### Second call to read_frame()

The final prefix is zero. The framer verifies that there is no trailing byte and returns `session_end`. The application exits the loop and prints its summary.

The file contains one message record plus a terminator, so `Records read` is one, not two.

## 11. Ownership, lifetime, and memory use

| Object | Owner | Lifetime |
|---|---|---|
| Input stream | `main()` | Until the application returns. |
| Payload vector | `main()` | Reused for the full scan. |
| Passive NVDA book | `BookReplay`, owned by `main()` | Retains inserted NVDA orders for the scan. |
| Decoded event struct | Its dispatch branch | Until that branch finishes. |
| Fixed-size text arrays | Their decoded struct | Until the struct is destroyed. |
| Printing string views | Temporary printing expressions | While the referenced struct is alive. |

The framer fills the caller's vector. It does not return a borrowed span or retain its own payload buffer. The decoder copies numeric values and fixed-width text into owning structs. A decoded event therefore does not depend on the payload remaining unchanged.

The next `read_frame()` may resize and overwrite `payload`. Any pointer into that vector must not be retained across reads. If a future consumer needs to queue events, it should store owning event values or otherwise provide a suitable lifetime.

There is no custom 4 MiB reader buffer in this version. The code requests one prefix and one payload at a time through the stream, which may buffer file I/O internally. Vector capacity is reused and may grow when a larger message appears.

The two-byte prefix can represent payload lengths up to 65,535 bytes. The vector's logical payload size is bounded by that value, although its allocated capacity can be larger because of the container's growth strategy. The code never stores the entire multi-gigabyte file or the complete event history.

Current decoded structs use integers and fixed arrays rather than dynamically allocated strings. Decoding does not intentionally allocate a new event object on the heap for every record. The passive book does allocate order and index storage for retained NVDA insertions. Because reduction and removal events are not applied yet, this initial replay stage grows with the total NVDA adds, including orders that have subsequently left the historical market.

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
| A type has no decoder | Application | Count as skipped; its body is not validated. |

Layout validation is not complete protocol or book validation. The decoder does not check every flag, timestamp range, price bound, quantity, reference relationship, or session transition. The initial NVDA replay additionally checks symbol/locate consistency, positive add quantities, valid sides, and duplicate insertions. It cannot yet validate execution relationships because it does not apply execution events.

The parser accepts uncompressed historical BinaryFILE input. It does not detect or decompress gzip, handle PCAP/network framing, calculate checksums, or verify archive integrity. Supplying a `.gz` file directly will not work.

Before adding NVDA tracking, the parser refactor was checked against 38 small cases and a full-file output comparison for identical behavior. Those temporary checks are not a permanent parser test harness. A focused C++ test is now registered with CTest as `nvda_insertions`; [its source](../tests/book_replay_tests.cpp) checks routing, insertion fields, price-level depth, FIFO, duplicate rejection, and invalid replay input.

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

These are reference observations for this dataset, not expected counts for every ITCH file. Successful decoding and framing do not prove full validity of skipped message bodies or correctness of a future reconstructed book.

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

### Current NVDA insertion stage

[BookReplay](../lib/book_replay.hpp) is the first stateful consumer. Its methods return success or failure, including success when an unrelated security was intentionally ignored:

- `on_stock_directory()` compares the full padded symbol against `NVDA    ` and remembers the directory's nonzero locate. It rejects conflicting mappings within the session.
- `on_add_order()` checks the symbol and locate, converts the side to `clob::Side`, and calls `book_.add_order()` with the existing fixed-point price, reference, and quantity.
- `on_attributed_add_order()` inserts its nested `AddOrder` through the same path. MPID is still decoded and previewed, but is not retained by the passive library's order structure.
- `book()` exposes a const reference for inspecting the inserted state. The focused test checks best orders, level quantities, and same-price FIFO through that interface.

An NVDA add before its directory, a symbol/locate mismatch, or a duplicate insertion fails rather than silently changing the book. This class handles one selected symbol and one session. It does not call `MatchingEngine` or generate trades.

The summary deliberately labels the mode and totals as **insertions only**. It does not present the resulting bid/ask state as the historical current market. Do not use it as a reconstructed book until reduction, deletion, and replacement handling has been added.

### Remaining state updates

The current supported order events are the core inputs for reconstructing displayed orders:

| Type | Future state update |
|---|---|
| `A`, `F` | Insert a new displayed order. |
| `E`, `C` | Subtract executed shares; remove an empty order. |
| `X` | Subtract canceled shares. |
| `D` | Remove the remaining order. |
| `U` | Remove the old reference and insert the replacement with retained metadata. |

`R` currently selects NVDA's locate; a broader symbol registry can be added later. `S` supplies session context. Other types, such as trading-status messages, can add useful market context even though they are not currently decoded.

The next replay methods should accept decoded execution, cancellation, deletion, and replacement structs. They will need order-reference lookup, remaining quantities, and consistency checks. Replay must preserve event order and retain the fields needed for later updates.

Historical events describe outcomes that have already happened at the exchange. If a matching engine is integrated later, use a passive update path for reconstruction rather than generating fresh matches from historical adds and then also applying the reported executions.

Decoded structs remain local to dispatch branches. Matching NVDA `A/F` values are copied into the passive book before those structs are discarded; other events currently affect only decoding, counters, and previews. Adding the remaining replay handlers is a separate step from implementing their already-existing decoders.

## 15. Reading order and glossary

For a first pass, read these files in order:

1. [messages.hpp](../lib/messages.hpp): understand what values each decoder produces.
2. [framer.hpp](../lib/framer.hpp), then [framer.cpp](../src/framer.cpp): understand the record envelope and four outcomes.
3. [decoder.hpp](../lib/decoder.hpp), then [decoder.cpp](../src/decoder.cpp): follow the endian helper and one decoder at a time.
4. [parser.cpp](../src/parser.cpp): connect framing, dispatch, counters, and session handling.
5. [printer.cpp](../src/printer.cpp): inspect how decoded values become display text.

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
