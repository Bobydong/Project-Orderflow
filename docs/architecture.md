# Understanding Project-Orderflow

A guide to the repository, the ITCH parsing pipeline, and the design choices that let it process large historical files with bounded memory.

The repository currently contains two applications: an integration check for the external `clob-engine` library, and a streaming Nasdaq ITCH scanner. The scanner reads raw or gzip-compressed historical data, extracts records, decodes selected message types, and reports statistics. Connecting those events to an order book is a future step.

## Contents

- [Quick start](#quick-start)
- [Repository map](#repository-map)
- [Build targets and dependencies](#build-targets-and-dependencies)
- [The parsing pipeline](#the-parsing-pipeline)
- [Input and decompression](#input-and-decompression)
- [Framing: finding message boundaries](#framing-finding-message-boundaries)
- [Buffering and memory ownership](#buffering-and-memory-ownership)
- [Decoding: interpreting the payload](#decoding-interpreting-the-payload)
- [A message from bytes to C++](#a-message-from-bytes-to-c)
- [Scanning and output](#scanning-and-output)
- [End of file and error handling](#end-of-file-and-error-handling)
- [Tests and their limits](#tests-and-their-limits)
- [How clob-engine fits into replay](#how-clob-engine-fits-into-replay)
- [Adding another message type](#adding-another-message-type)
- [Performance and next steps](#performance-and-next-steps)
- [Glossary and references](#glossary-and-references)

## Quick start

Run these commands from the repository root in PowerShell. The current setup uses CMake, Ninja, GCC, C++20, and zlib development files. The sibling `../clob-engine` checkout must also exist: the top-level CMake configuration requires it even when you only want to build the scanner.

```powershell
cmake -S . -B build-ninja -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release
cmake --build build-ninja --target my_app itch_scan itch_tests itch_input_tests
ctest --test-dir build-ninja --output-on-failure -R '^(clob_integration|itch_parser_tests|itch_input_tests)$' --no-tests=error
```

Once configured, your normal edit/build/run cycle can be just:

```powershell
cmake --build build-ninja --target itch_scan
.\build-ninja\itch_scan.exe --allow-missing-terminator .\data\S101819-v50.txt.gz
```

The compatibility flag is needed for this particular archive; [end-of-file handling](#end-of-file-and-error-handling) explains why. A standard BinaryFILE session containing its terminator can be scanned without the flag.

For a tiny synthetic example:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\make_sample.ps1
.\build-ninja\itch_scan.exe .\data\sample.itch
```

That script produces a 54-byte file containing one Add Order, one System Event, and the BinaryFILE terminator. It is generated test data, not exchange data.

The `.ps1` files are optional automation. Your applications are ordinary compiled `.exe` files. `scripts/test.ps1` combines configuration, building, and testing; it is not required to launch the scanner. The process-only execution-policy override above does not change the machine's persistent PowerShell policy.

## Repository map

```text
projects/
├── clob-engine/                  External library checkout
└── Project-Orderflow/
    ├── CMakeLists.txt            Build definitions and dependencies
    ├── README.md                 Commands and project overview
    ├── main.cpp                  clob-engine integration check
    ├── apps/
    │   └── itch_scan.cpp          Scanner application entry point
    ├── include/itch/
    │   ├── input.hpp             Raw/gzip input interface
    │   ├── frame_reader.hpp      Frames, buffering, and EOF policy
    │   ├── endian.hpp            Big-endian integer reader
    │   ├── messages.hpp          Owning decoded message types
    │   └── decoder.hpp           Frame-to-message interface
    ├── src/itch/
    │   ├── input.cpp             File detection and zlib adapter
    │   ├── frame_reader.cpp      BinaryFILE record extraction
    │   └── decoder.cpp           ITCH layout checks and field reads
    ├── tests/
    │   ├── itch_tests.cpp         Framing and decoding tests
    │   └── itch_input_tests.cpp   Raw/gzip input and corruption tests
    ├── scripts/
    │   ├── test.ps1              Configure, build, and run local tests
    │   └── make_sample.ps1       Generate a small synthetic session
    ├── data/                     Local datasets; README is tracked
    ├── docs/                     Architecture and development guides
    ├── .vscode/                  Shared editor configuration
    └── build-ninja/              Generated files and executables
```

Headers in `include/itch/` describe interfaces and data structures. Most implementation code lives in `src/itch/`; the small templated endian reader is defined in its header so callers can instantiate it. Application orchestration belongs in `apps/`, separate from reusable parsing code.

The root `main.cpp` and `apps/itch_scan.cpp` both contain a `main()` function, but CMake assigns them to separate executable targets. They are never linked into the same application.

Dataset contents under `data/` and root directories matching `build*` are ignored by Git. The shared `.vscode/c_cpp_properties.json` is tracked. CMake exports `build-ninja/compile_commands.json`, which lets the editor use the compiler's actual include paths and flags. That generated database contains machine-specific absolute paths and stays inside the ignored build directory.

## Build targets and dependencies

A CMake **target** is a named build product, such as a library or executable. A CTest test name is a separate registration telling the test runner which program to execute.

| CMake target | Kind | Purpose |
|---|---|---|
| `clob` | External library | Order book and matching engine from the sibling checkout. |
| `my_app` | Executable | Builds root `main.cpp` and checks the `clob` integration. |
| `itch_parser` | Library | Framing and ITCH decoding; does not depend on zlib or `clob`. |
| `itch_io` | Library | Raw/gzip input; uses `ZLIB::ZLIB`. |
| `itch_scan` | Executable | Links `itch_parser` and `itch_io` to run the pipeline. |
| `itch_tests` | Executable | Registered with CTest as `itch_parser_tests`. |
| `itch_input_tests` | Executable | Registered with CTest as `itch_input_tests`. |

The `my_app` executable is registered with CTest as `clob_integration`.

```text
clob ────────────────> my_app

itch_parser ─────┬───> itch_scan
                ├───> itch_tests
                └───> itch_input_tests

zlib ──> itch_io ┬───> itch_scan
                └───> itch_input_tests
```

The input tests also link zlib directly to generate compressed fixtures. Keeping `itch_io` separate means a different application can use the decoder with bytes from another source without depending on gzip support.

CMake reads the build description and generates Ninja instructions. Ninja runs the compiler and linker commands, rebuilding affected targets when their inputs change. GCC compiles the C++ source. CTest runs the registered tests.

The external checkout is added with `EXCLUDE_FROM_ALL`, and its benchmarks are disabled before configuration. The normal local build therefore avoids the benchmark dependency download. The test command filters this repository's tests because upstream test executables are not built by the helper script.

## The parsing pipeline

The word **parser** here covers several smaller jobs:

```text
File on disk
    │
    │ open_input(path)
    ▼
Raw byte stream, or gzip stream decompressed by zlib
    │
    │ FrameReader::next()
    ▼
One complete BinaryFILE payload, plus source position
    │
    │ itch::decode(frame)
    ▼
SystemEvent, AddOrder, or Unsupported
    │
    │ Scanner loop
    ▼
Counts, timestamp checksum, and throughput summary
```

Each layer answers a different question:

| Layer | Question |
|---|---|
| Input | How do I obtain the next uncompressed bytes? |
| Framing | Which bytes belong to the next message? |
| Decoding | What fields and values does that message contain? |
| Consumer | What should the application do with those values? |

For example, gzip decompression cannot tell you which bytes represent a share quantity. Framing can identify a complete payload without understanding orders. Decoding can produce an order without knowing anything about a live order book.

## Input and decompression

Source: [input.hpp](../include/itch/input.hpp) and [input.cpp](../src/itch/input.cpp).

```cpp
auto input = itch::open_input(path);
```

`open_input()` returns `std::unique_ptr<std::istream>`. The pointer owns the stream, so destroying it releases the input resources. Keep it alive for as long as the frame reader uses it.

The function reads the first two bytes. If they are `1F 8B`, it creates the gzip stream adapter; otherwise, it rewinds and returns an ordinary binary `std::ifstream`. Detection uses the file contents, not its extension. The parser is intended for raw historical BinaryFILE or gzip containing that format, not arbitrary `.txt` or network capture files.

Both input forms expose `std::istream`. The frame reader can call `read()` without knowing whether the bytes came directly from disk or were decompressed first.

The gzip implementation has two internal classes:

| Class | Responsibility |
|---|---|
| `GzipBuffer` | Adapts zlib reads to the C++ stream-buffer interface. |
| `GzipInput` | Attaches that buffer to an `std::istream` and preserves read exceptions. |

`GzipBuffer::xsgetn()` handles bulk reads. It normally decompresses directly into the frame reader's buffer. `underflow()` supplies data for operations such as `peek()` or reading individual characters; it uses a separate 64 KiB array. Zlib's own input buffering is configured with `gzbuffer(..., 256 * 1024)` before reading.

`gzread()` produces bytes, and `gzerror()` checks its status. Checking only for a negative read result is insufficient: a truncated gzip stream can return some data while also reporting `Z_BUF_ERROR`. The adapter treats that as an error.

Gzip integrity is verified as the stream is consumed. If a caller stops early, it has not verified the unread tail. Concatenated gzip members are supported. One zlib behavior to be aware of is that `gzread()` ignores non-gzip garbage after valid compressed members; this adapter does not add a stricter compressed-container check.

No decompressed copy is written to disk. Input and parsing proceed incrementally.

## Framing: finding message boundaries

Source: [frame_reader.hpp](../include/itch/frame_reader.hpp) and [frame_reader.cpp](../src/itch/frame_reader.cpp).

**Framing** is the process of dividing a stream of bytes into separate records. The file does not use newline characters to separate messages. Instead, Nasdaq's historical BinaryFILE envelope places a two-byte length before each payload:

```text
Record 1                 Record 2
┌────────┬─────────────┐  ┌────────┬─────────────┐
│ length │ payload     │  │ length │ payload     │ ...
│ 2 bytes│ N bytes     │  │ 2 bytes│ M bytes     │
└────────┴─────────────┘  └────────┴─────────────┘
```

The length is big-endian and counts only the payload bytes. It does not include its own two bytes.

Consider this hexadecimal prefix:

```text
00 24 | 41 ... 35 additional payload bytes ...
─────   ──────────────────────────────────────
length  one complete ITCH message
```

`0x0024` equals decimal 36, so the record occupies 38 bytes: a two-byte prefix and a 36-byte payload. `0x41` is ASCII `A`, the Add Order type. The frame reader only needs the length to extract the record; interpreting `A` belongs to the decoder.

`FrameReader::next()` does the following:

1. Obtains two bytes for the prefix.
2. Reads the payload length.
3. Handles length zero as the BinaryFILE session terminator.
4. Obtains the specified number of payload bytes.
5. Returns a `Frame` and advances its position.

```cpp
struct Frame {
    std::uint64_t offset;
    std::uint64_t index;
    std::span<const std::byte> payload;
};
```

`offset` is the zero-based position of the length prefix in the **uncompressed stream**. It is not a compressed-file seek offset. `index` is the one-based message number. `payload` excludes the length prefix. The zero-length terminator is consumed but is not returned as a message or counted as a record.

The return type is `std::optional<Frame>`: a value means another frame is available, and `std::nullopt` means an accepted end of input. Malformed input throws an exception rather than looking like ordinary completion.

## Buffering and memory ownership

The frame reader normally allocates a reusable 4 MiB byte buffer. The buffer holds part of the file, not the whole dataset.

Inside it, `begin_` identifies the first unconsumed byte, while `end_` identifies the position just after the available data. The available byte count is `end_ - begin_`.

A file read can stop anywhere, including inside a length prefix or payload:

```text
Buffer before refill:
[already consumed][complete record][beginning of another record]

After consuming the complete record:
[already consumed.................][unfinished record bytes]

After compaction and refill:
[unfinished record bytes][remaining bytes][more records.........]
```

`ensure(count)` returns immediately when enough bytes are available. Otherwise, it moves the remaining bytes to the beginning with `std::memmove()`, reads more bytes after them, and checks whether the request can be satisfied. If a deliberately small test buffer cannot fit the required payload, it grows to fit. With the default buffer, all payload lengths representable by the two-byte prefix already fit.

### A frame borrows its bytes

`std::span` is a pointer-and-length view. Returning a frame does not allocate a new payload buffer or copy all its bytes.

The span's contract is deliberately short: use it **before the next call to `next()`**. That call may move or overwrite the underlying bytes.

```cpp
while (auto frame = reader.next()) {
    auto message = itch::decode(*frame);
    // Use the owning decoded message here.
}
```

Do not store frames or their spans in a collection for later processing. If you introduce queued work, queue owning decoded events or explicitly managed byte buffers whose lifetime covers the work.

### Decoded messages own their fields

`SystemEvent`, `AddOrder`, and `Unsupported` contain value fields. `AddOrder` owns fixed-size arrays for its symbol and attribution. Their contents do not point into the reader's buffer and can outlive it.

The scanner retains counters and the current event, not a vector of every event. Its normal parsing path has no allocation per message. Reader and decompressor storage remain bounded independently of file size. Future consumers can change that: a reconstructed book needs storage proportional to active orders, while retaining every decoded event would consume memory proportional to the dataset.

## Decoding: interpreting the payload

Source: [decoder.cpp](../src/itch/decoder.cpp), [messages.hpp](../include/itch/messages.hpp), and [endian.hpp](../include/itch/endian.hpp).

Once framing supplies a complete payload, `itch::decode(frame)` interprets it according to its message type. The decoder receives a frame so it can include the source offset and record number in errors.

### The common header

The decoder first requires at least 11 payload bytes and reads:

| Payload offset | Bytes | Field | Meaning |
|---|---|---|---|
| 0 | 1 | Message type | Selects the message layout. |
| 1 | 2 | Stock locate | Numeric security identifier used by the feed. |
| 3 | 2 | Tracking number | Feed tracking field; not the order reference. |
| 5 | 6 | Timestamp | Nanoseconds since midnight. |

All offsets in this guide's layout tables begin at the payload's message-type byte. Do not add the BinaryFILE prefix to the decoder's field offsets.

The header's six-byte timestamp is stored in a normal `std::uint64_t`. A Stock Directory decoder and a mapping from locate codes to symbols are not implemented yet.

### Supported layouts

| Type | Payload bytes | Returned type | Current handling |
|---|---|---|---|
| `S` | 12 | `SystemEvent` | Common header and event code. |
| `A` | 36 | `AddOrder` | Unattributed displayed order. |
| `F` | 40 | `AddOrder` | Displayed order with four-byte attribution. |
| All others | At least 11 to read the common header | `Unsupported` | Header only; type-specific payload is skipped. |

Supported layouts receive exact-size checks before their remaining fields are read. Adds also require side `B` or `S`. The decoder does not yet enforce all protocol semantics: for example, it does not validate every event code, price range, quantity, or session transition.

`Unsupported` includes both known-but-unimplemented types and unknown type bytes. Its presence does not by itself mean corruption. However, an unsupported payload is not fully validated, so a successful scan is not proof that every message body follows its specification.

### Big-endian numbers

Big-endian encoding places the most significant byte first:

```text
00 00 00 64 → 100
00 00 01 00 → 256
```

`read_be<N>()` assembles `N` bytes by shifting the accumulated value left by eight bits and adding the next byte. It supports one through eight bytes and returns `std::uint64_t`; callers convert to narrower field types where appropriate.

This avoids relying on the host's byte order, pointer alignment, or C++ struct padding. The helper itself has no bounds checks: the caller must first establish that the bytes exist. The decoder's length checks provide that guarantee for the fields it reads.

### Fixed-width text and prices

Symbols occupy eight bytes and retain their space padding. They are not guaranteed to have a terminating null byte. For example, `AAPL` is stored as `AAPL    `. When making a string, use an explicit length:

```cpp
std::string symbol(order.stock.data(), order.stock.size());
```

Trim trailing spaces only when the consumer needs a display string. Keeping fixed-size arrays avoids allocating strings during decoding.

Prices are fixed-point integers with four decimal places. A stored value of `1151200` represents `115.1200`. Retaining that integer representation keeps parsing and book updates free from floating-point rounding. For type `A`, the attribution array stays zero-initialized; it is populated only for type `F`.

### Why std::variant?

```cpp
using Message = std::variant<SystemEvent, AddOrder, Unsupported>;
```

A variant owns exactly one of its alternatives at a time. It allows the decoder to return one public type while preserving the actual message structure. It stores these alternatives within the variant object rather than allocating each event on the heap.

`std::visit()` runs code against whichever alternative is present. `std::get_if<SystemEvent>()` returns a pointer when the active alternative is `SystemEvent`, or null otherwise. The scanner uses both operations.

## A message from bytes to C++

The synthetic fixture contains this Add Order payload, preceded by its length:

```text
00 24
41 12 34 AB CD 01 02 03 04 05 06
11 22 33 44 55 66 77 88 42 00 00 00 64
41 41 50 4C 20 20 20 20 00 12 D6 87
```

The input layer supplies these uncompressed bytes. The frame reader interprets `00 24` as length 36 and returns a span beginning at `41`. The decoder then reads the payload fields:

| Offset | Bytes | Result |
|---|---|---|
| 0 | `41` | Type `A`. |
| 1 | `12 34` | Locate `0x1234`. |
| 3 | `AB CD` | Tracking number `0xABCD`. |
| 5 | `01 02 03 04 05 06` | Timestamp `0x010203040506`. |
| 11 | `11 22 33 44 55 66 77 88` | Order reference `0x1122334455667788`. |
| 19 | `42` | Side `B`, meaning buy. |
| 20 | `00 00 00 64` | 100 shares. |
| 24 | `41 41 50 4C 20 20 20 20` | Symbol `AAPL    `. |
| 32 | `00 12 D6 87` | Integer price 1,234,567, representing 123.4567. |

The result is an owning `AddOrder` inside a `Message` variant. In the current scanner, this increments the `A` counter and contributes its timestamp to the checksum. It does not place an order in a book.

## Scanning and output

Source: [itch_scan.cpp](../apps/itch_scan.cpp).

The application creates the input and frame reader, then repeatedly frames and decodes records:

```cpp
while (auto frame = reader.next()) {
    const auto message = itch::decode(*frame);
    // Count the type, update the checksum, and inspect the final-event marker.
}
```

The TODO in this loop is the starting point for a statistics consumer or replay adapter. Keep those consumers separate from the byte decoder.

| Output | Meaning |
|---|---|
| `Records` | Number of returned, decoded frames, including unsupported types. |
| `Unsupported` | Number whose message bodies lack a typed decoder. |
| `Uncompressed bytes` | Bytes consumed by framing, including length prefixes and a terminator if present. |
| `Checksum` | Sum of header timestamps in an unsigned 64-bit accumulator. |
| `Seconds` | Elapsed scan time after input/reader setup and before summary printing. |
| `Messages/s` | Record count divided by elapsed seconds. |
| `MiB/s` | Uncompressed bytes divided by 1,048,576 and elapsed seconds. |
| `Type ...` | Per-type totals, with the byte's numeric value and character. |

The timestamp checksum wraps modulo 2^64 and is only a lightweight comparison aid. It is not a content hash, a proof of correct decoding, or gzip's CRC integrity check.

The scanner is single-threaded. It processes messages as quickly as it can and prints its summary after finishing. It does not reproduce delays between historical timestamps or provide live progress output.

## End of file and error handling

There are three different concepts to keep separate:

| Signal | Layer | Meaning |
|---|---|---|
| Gzip member ends successfully | Compression | The compressed member passed its integrity checks. |
| Zero-length BinaryFILE record (`00 00`) | Framing | The file envelope declares the session complete. |
| Type `S`, event code `C` | ITCH | The feed declares End of Messages. |

An `S/C` event means a message of type `S` carrying code `C`. It is distinct from the separate ITCH message type `C` used for an execution with price.

By default, `FrameReader` requires the zero-length terminator and rejects decompressed data following it. EOF in a prefix or payload is always an error.

The local `S101819-v50.txt.gz` archive ends after a complete `S/C` event without a BinaryFILE terminator. To support it explicitly:

```powershell
.\build-ninja\itch_scan.exe --allow-missing-terminator .\data\S101819-v50.txt.gz
```

The flag enables two cooperating checks:

1. The reader uses `EofPolicy::allow_record_boundary`, accepting EOF only between complete records.
2. If there was no BinaryFILE terminator, the scanner requires the final decoded message to be `S/C` and prints a warning when accepting it.

The library policy alone does not verify an ITCH session's completeness. Another application using that policy must perform its own final-event check. Neither mode checks the complete sequence of system events throughout the session.

Errors include file-open failures, gzip truncation or CRC failure, incomplete records, and invalid supported layouts. Framing and decoding diagnostics include record positions where available. The CLI reports failures on standard error and returns a nonzero exit status. Success returns zero; invalid argument counts or an unrecognized flag in the optional-flag position return the usage status, two.

## Tests and their limits

The persistent CTest suite contains three tests:

| CTest name | Source | Coverage |
|---|---|---|
| `clob_integration` | [main.cpp](../main.cpp) | Linking and using the external matching engine; matching, FIFO, partial fills, cancellation, and duplicate rejection. |
| `itch_parser_tests` | [itch_tests.cpp](../tests/itch_tests.cpp) | Header and field decoding, `S/A/F`, unsupported types, invalid lengths/sides, integer limits, framing across buffer sizes, truncation, EOF policies, and read errors. |
| `itch_input_tests` | [itch_input_tests.cpp](../tests/itch_input_tests.cpp) | Raw/gzip parity, bulk and character reads, mixed access, empty files, concatenated members, missing trailers, damaged CRCs, and compressed ITCH framing/decoding. |

The decoder fixtures use independently written wire bytes with explicit expected values. They are not produced by running decoded messages back through a matching encoder. Checks throw on failure and remain active in Release builds.

These tests do not yet prove full ITCH conformance, correctness for unimplemented layouts, or reconstructed order-book accuracy. The input tests generate only small compressed fixtures; they do not load the multi-gigabyte archive during ordinary test runs. The CLI's final-`S/C` compatibility check has also been manually exercised with small positive and negative fixtures, but is not a separate registered CLI regression test.

During development, the local archive was scanned successfully with the compatibility flag:

| Measurement | Observed value |
|---|---|
| Compressed file size | 3,951,201,663 bytes |
| Uncompressed bytes consumed | 9,271,490,178 |
| Records | 302,347,067 |
| Unsupported records | 168,470,865 |
| Elapsed scan time | About 44.9 seconds |

This was one local run, following an earlier full scan. Cache state, hardware, compiler settings, and decompression affect timing. Treat it as a development observation rather than a portable performance guarantee. The successful scan verifies the implemented checks and complete gzip consumption, not every unsupported message's body.

## How clob-engine fits into replay

The existing [main.cpp](../main.cpp) demonstrates that linking against `clob` supplies the dependency's public headers and C++20 requirement. It is separate from the ITCH pipeline.

Book reconstruction needs a consumer that applies the exchange's reported outcomes to passive state:

| Event | Future replay responsibility |
|---|---|
| `R` | Establish the symbol associated with a stock-locate code. |
| `A`, `F` | Add a displayed order. |
| `E`, `C` | Reduce the executed quantity of a displayed order. |
| `X` | Reduce canceled quantity. |
| `D` | Remove the remaining order. |
| `U` | Replace the old reference with a new reference, size, and price while retaining the required order metadata. |

`clob::order_book` is a closer starting point for that adapter than `MatchingEngine::add_order()`. The matching engine generates executions in response to new orders. Historical replay already receives executions from Nasdaq, so independently matching the incoming adds would produce a different process and could consume quantities twice when execution events arrive.

The adapter will need symbol routing, reference lookup, replacement handling, and consistency checks such as preventing reductions beyond remaining quantity. Trade reports also need their own semantics: a type `P` trade report is not an instruction to add a displayed order.

Decoding turns bytes into events. Replay applies events to state. A later backtest can use that state, but neither book replay nor a backtest is currently implemented.

## Adding another message type

Start with Stock Directory (`R`), then executions and order updates. For each type:

1. **Confirm the wire layout.** Record its exact payload size, offsets, widths, and meaning from the applicable specification.
2. **Add an owning event structure** in [messages.hpp](../include/itch/messages.hpp). Prefer fixed-width integers and fixed-size arrays for wire fields.
3. **Add the structure to `Message`.** The variant is the decoder's public return type.
4. **Add a switch branch** in [decoder.cpp](../src/itch/decoder.cpp). Validate its exact size before reading fields, then decode with explicit offsets and endian helpers.
5. **Add independent test bytes** in [itch_tests.cpp](../tests/itch_tests.cpp). Check expected fields, too-short and too-long payloads, and relevant semantic constraints.
6. **Update the consumer.** The scanner's generic header counters work if the new event has a `header` member. Add event-specific behavior in a consumer rather than changing framing or decompression.
7. **Update the supported-layout table** in this guide and the project overview.

An event consumer can distinguish alternatives without copying the entire pipeline:

```cpp
// Inside the existing scanner loop, after decode():
if (const auto* order = std::get_if<itch::AddOrder>(&message)) {
    // Pass *order to your consumer. It owns its decoded fields.
}
```

Avoid printing every order while measuring throughput. Accumulate the information you need and print a summary after the scan.

## Performance and next steps

The current design reduces repeated work by reading large blocks, reusing storage, returning borrowed payload views, and decoding into small owning value types. It avoids per-record logging and does not retain the full input or decoded history.

It is not a completely copy-free pipeline: gzip must produce uncompressed bytes, refill can move unfinished records, and the decoder copies fixed-width text into owned arrays. Those choices make ownership clear and keep memory bounded without demanding a more complicated lifetime system.

Before changing the implementation, measure separate workloads:

| Workload | What it helps isolate |
|---|---|
| Framing and counting | File input, decompression when enabled, and record traversal. |
| Decoding and a comparison checksum | Additional cost of interpreting fields. |
| Decoding plus book updates | Cost of state management and allocations in replay. |

For comparisons, use the same file, Release settings, matching counts/checksums, and clearly identified cache conditions. Distinguish compressed input size from uncompressed processing rate. The scanner's printed MiB/s always uses uncompressed bytes. Tiny synthetic files are correctness examples, not representative performance benchmarks.

Only introduce concurrency after measuring a useful boundary. Arbitrary byte offsets can land inside a prefix, payload, or gzip member. Stateful replay must also preserve event order for each symbol. If work is queued between threads, borrowed frame spans cannot outlive the reader's next refill.

Suggested development order:

1. Add Stock Directory and the remaining displayed-book event decoders.
2. Add a passive replay consumer and small deterministic state-transition tests.
3. Check larger sessions for missing references and inconsistent quantities.
4. Separate reader, decoder, and replay benchmarks.
5. Optimize the measured bottleneck while keeping event counts and results equivalent.

Current boundaries remain: no PCAP/network envelope parser, no full protocol/session validation, no book reconstruction, and no historical timing simulation.

## Glossary and references

| Term | Meaning in this repository |
|---|---|
| Byte stream | Bytes presented in order, without an inherent message boundary. |
| BinaryFILE | The historical file envelope containing length-prefixed payloads. |
| Record | A BinaryFILE length prefix and its payload. |
| Payload | Message bytes after the length prefix. |
| Framing | Determining each payload's boundaries. |
| Decoding | Reading payload fields into typed C++ values. |
| Buffer | Reusable memory holding a portion of the input. |
| Span | A non-owning view of contiguous bytes. |
| Offset | A byte position; frame offsets here refer to uncompressed input. |
| EOF | End of the input stream, which is not automatically a complete session. |
| Fixed point | An integer with an implied scale, such as a price scaled by 10,000. |
| Consumer | Application logic that acts on decoded messages. |
| Replay | Applying historical events in sequence to reconstruct state. |
| RAII | Owning resources in objects so destruction releases them automatically. |

For a short implementation reference, see [the parser development guide](parser.md). For a first code-reading pass, follow [messages.hpp](../include/itch/messages.hpp), [decoder.cpp](../src/itch/decoder.cpp), [frame_reader.cpp](../src/itch/frame_reader.cpp), [itch_scan.cpp](../apps/itch_scan.cpp), then [input.cpp](../src/itch/input.cpp).

Protocol references:

- [Nasdaq TotalView-ITCH 5.0 specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHSpecification_5.0.pdf)
- [Nasdaq BinaryFILE specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/binaryfile.pdf)
- Installed `zlib.h`: contracts and error behavior for `gzread()`, `gzbuffer()`, and `gzerror()`.

Confirm the protocol revision and file envelope supplied with any new dataset. This guide describes the code currently in this repository; future extensions should update it alongside their implementation.
