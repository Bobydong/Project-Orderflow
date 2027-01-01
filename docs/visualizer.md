# Graphical replay: producer and consumer

`itch_viewer` is a separate desktop application for the existing NVDA historical replay. A background worker reads and applies the feed in order. The window consumes immutable book snapshots and draws an interactive price-level chart. The terminal executable remains available.

## Build and run

The GUI is optional and defaults off for new build directories. Configure with Ninja/GCC and enable it explicitly:

```powershell
cmake -S . -B build-ninja -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Release -DBUILD_VIEWER=ON
cmake --build build-ninja --target itch_viewer --parallel 4
.\build-ninja\itch_viewer.exe .\data\S101819-v50.txt --speed 100 --start 09:30:00
```

The first GUI configuration downloads three pinned source archives and checks their SHA-256 hashes. They are extracted under the ignored build directory, not copied into the project's source folders. Later builds reuse that cache. Normal terminal/worker builds with `BUILD_VIEWER=OFF` require none of the GUI dependencies.

The input is the already-decompressed BinaryFILE, even when its extension is `.txt`. The default input path is `data/S101819-v50.txt`. If it exists, playback starts automatically; otherwise, enter a path in the window and click **Load / Restart**. The default speed is 100x, beginning paced playback at 09:30:00.

`--start` does not seek past earlier messages. They still rebuild the order book at maximum speed, then pacing begins at the first eligible timestamp. There is no backwards seek or retained book history: restart reconstructs state from the beginning and clears the pressure-history chart.

## What the window shows

- Green bid bars extend left; red ask bars extend right.
- The vertical axis is price, and the horizontal axis is remaining shares. Negative bid coordinates are only a drawing convention; stored quantities remain positive.
- Each bar aggregates all remaining orders at its price. Hover for the exact price, shares, and number of orders.
- Best bid/ask, spread, active references, and total populated price levels summarize the latest published book.
- Record count, file progress, elapsed time, and state describe producer progress.
- Published and displayed snapshot counts distinguish worker publication from UI consumption.
- Order-book pressure compares displayed bid/ask shares at the nearest five populated price levels per side.

All populated levels are included in each graphical snapshot. The terminal's configured depth limit does not apply. The default chart follows a readable region around the best prices. **Fit entire book** exposes the full range; mouse-wheel zoom and dragging inspect individual regions. **Center on spread** resumes following the best prices. Manual mouse interaction turns following off so it does not fight the user's view.

A very wide full-book price range can compress nearby bars. That is a scale issue, not missing book data. Zoom in, or select the centered view. An empty book at the end of the day is also valid: the producer does not clear it on completion, and bars disappear only as replay events remove orders.

## Order-book pressure

The consumer calls the independent C++ function
`calculate_order_book_pressure(const BookSnapshot&, std::size_t levels = 5)`.
It sums remaining shares at up to five populated prices on each side, then calculates:

```text
imbalance = (bid shares - ask shares) / (bid shares + ask shares)
```

For 30,000 bid shares and 10,000 ask shares, the result is `+0.500`. The range is
`[-1, +1]`: positive means more displayed bid liquidity, zero means equal totals,
and negative means more displayed ask liquidity. A nonempty bid-only book is `+1`;
an ask-only book is `-1`. When both selected totals are zero, the optional result
is absent and the widget shows **unavailable**, rather than claiming balance.

The widget above the depth chart draws a signed bar and shows the actual selected
share totals and number of levels. Its red/green sign describes liquidity balance;
it does not describe execution direction or predict the next price move.

The input vectors are already sorted best price first by the replay snapshot.
The function reads their first `levels` entries without sorting, mutating them,
reading the live book, or using full-side totals. Chart zoom and pan do not change
the calculation. If fewer levels exist, it uses the available levels and reports
their count. If the snapshot was depth-limited by another caller, it can only use
the levels present; the graphical producer supplies full depth.

Depth selection is a rank limit, **not a distance filter**. It excludes a distant
sixth level when five closer levels exist, but a thin book can still include
distant quotes among its first five levels. The verified $0.0001 bids and very
high asks are not deleted or specially filtered. A future price-distance measure
could address that separately.

The calculation performs at most ten additions at the default depth and runs in
the main-thread consumer when it draws a snapshot. It has no windowing dependency
and creates no extra producer work, locks, or worker threads. The separate chart
described below retains a bounded history of these scalar results.
Paused replay keeps the same value because the underlying snapshot stays fixed.
Each result describes the currently published book, rather than every intervening
event or order flow over a time interval.

`OrderBookPressure` owns selected per-side share totals, requested/used level counts,
and `std::optional<double> imbalance`. Integer side totals are checked for overflow;
the ratio converts to floating point before subtraction and addition. Zero depth
throws `std::invalid_argument`; an unrepresentable side total throws
`std::overflow_error`. Empty or one-sided books are normal inputs.

## Pressure history

The consumer now plots top-five pressure against **replay time**, with a fixed
vertical scale of `-1` to `+1` and a reference line at zero. The default view follows
the latest retained timestamp over a 60-second replay window. Drag **Replay
seconds** to change that window (1–3,600 seconds). Mouse-wheel zoom or dragging
turns follow off; **Follow replay** resumes it. **Fit retained** fits every retained
sample horizontally. Hover near a sample to inspect its original timestamp,
pressure, and committed record count.

`PressureHistory` is a fixed-capacity ring buffer with 3,600 entries. Appending
after it fills overwrites the oldest entry. Each entry owns only the record count,
nanosecond timestamp, and optional imbalance; no old book snapshots are retained.
Chart arrays are rebuilt when a sample is appended and remain bounded by the same
capacity. This limit is a sample count, not a guaranteed duration: replay speed,
publication frequency, and the consumer's rendering rate determine the replay-time
span available. The time-window control cannot recover overwritten samples.

The main loop observes each newly consumed generation once. The buffer accepts a
sample only when its committed record count advances. It therefore avoids repeated
points while paused, while waiting for a future event, or after completion, even
if status-only snapshots are published. Different records with the same timestamp
are retained. Original timestamps and consumption order are preserved, including
backward feed timestamps; the line can backtrack in that case. The following window
uses the maximum retained timestamp.

An unavailable pressure becomes a NaN plotting value, creating a gap instead of a
false zero reading. A single valid sample is visible as a marker. Restart clears
the buffer and chart arrays and resumes follow mode. Pause retains the chart, and
completion/stop leave it visible until restart or shutdown. Nothing is saved to disk.

This is sampled consumer history, not an event-complete order-flow series. A slow
consumer can miss intermediate publications, and fast catch-up can span large
amounts of replay time between samples. Lines connect available readings and do
not reconstruct missing events. The pressure formula and depth selection remain
the same as the current indicator. Producer-side order flow is measured separately.

## Order-flow measurements

The left sidebar shows **ORDER FLOW / LAST 10s**, with bid and ask share totals
from every committed NVDA update. This differs from pressure: pressure describes
resting liquidity now; order flow describes changes during an interval.

| ITCH message | Measurement |
|---|---|
| A / F | Add the message's displayed shares to `added` on its resting side. |
| E / C | Add the executed quantity to `executed` on the original order's resting side. |
| X | Add the cancelled quantity to `cancelled` on the original side. |
| D | Add all remaining shares of the deleted order to `cancelled`. |
| U | Add the old order's remaining shares to `replacement_removed` and the replacement's new total to `replacement_added`, preserving side. |

Replacements are one event with two legs. They are kept separate from ordinary
additions and cancellations, even when the price or quantity is unchanged. Removed
quantities use the old order's **remaining** size after earlier executions/cancels.
Prices do not weight these share volumes; all NVDA displayed levels are included.
The sidebar reports shares, not shares per second.

The execution score is:

```text
(shares executed against asks - shares executed against bids)
----------------------------------------------------------------
(shares executed against asks + shares executed against bids)
```

It ranges from `-1` to `+1`, with positive values meaning more displayed ask-side
executions. No executions in the window produces **unavailable**. E and C both
consume displayed shares; C is included even when non-printable or associated with
a cross. The metric does not reconstruct aggressor identity or total traded
volume. Non-displayed P trades, Q cross summaries, and broken-trade adjustments
are outside this displayed-order measurement. This is not a best-quote OFI model.

`OrderFlow` belongs to the producer thread. Dispatch normalizes a decoded event
while the old reference's side and remaining size are still available. Only after
the existing `BookReplay` update succeeds is that delta recorded. Other symbols,
unsupported message bodies, and rejected NVDA updates contribute no flow. The
producer advances the flow clock on all successfully committed messages, so quiet
NVDA intervals expire when other feed messages advance replay time.

The exact rolling interval is `(as_of - 10 seconds, as_of]`, with entries at the
lower boundary expired. At the beginning of a session it covers the available
history. `as_of` is the maximum committed feed timestamp. A backward timestamp is
assigned to that watermark for flow accounting; book events remain in file order.
Waiting for a future event or pausing does not age flow according to wall time.
Completion/stop retain the final committed-time window. Restart starts a new
accumulator. The C++ constructor accepts a different positive nanosecond window;
the current viewer uses the 10-second default.

Only per-event quantity deltas in the active window are retained in a deque, plus
running window and cumulative totals. Expiration subtracts old deltas without
rescanning the book. Memory therefore scales with NVDA event activity inside the
window, not the whole input, and is not a fixed sample-count cap. Arithmetic checks
reject counter overflow. Cumulative totals remain available in the published
snapshot even after rolling activity expires.

Each `WorkerSnapshot` owns a copy of both flow totals and its time/window metadata.
Publication still uses the same immutable latest-pointer channel. Skipping display
frames cannot lose flow events, unlike inferring flow from pressure history. The
consumer's widget formats those already-computed totals without access to the live
book or accumulator. It adds no producer/consumer shared mutable state.

## Controls

| Control | Behavior |
|---|---|
| Load / Restart | Stop and join the old worker, reset chart state, and start a fresh producer. |
| Start time | Set the next replay's paced starting point; click restart to apply it. |
| Pause / Resume or Space | Send an asynchronous playback command to the worker. |
| Speed slider | Change the playback multiplier without restarting the book. |
| Fast (unpaced) | Continue processing as quickly as possible. |
| Stop | Request a cooperative stop and retain the last snapshot. |
| Escape or window close | Stop/join the worker and release graphics resources. |
| Fit entire book | Fit all currently published price levels. |
| Center / Follow best prices | Keep a price window around the top of the book. |

Playback timing is approximate and batched, as in the terminal viewer. A slow machine may not sustain the selected multiplier. Pause/speed changes are picked up at worker checkpoints or during short waits; they are not a lock on each input message.

## Source layout

| File | Responsibility |
|---|---|
| [replay_worker.hpp](../lib/replay/replay_worker.hpp) | Worker settings, states, immutable publication type, and thread/control interface. |
| [replay_worker.cpp](../src/replay/replay_worker.cpp) | Producer thread, ordered dispatch, pacing, publication, and failures. |
| [replay_clock.hpp](../lib/replay/replay_clock.hpp), [replay_clock.cpp](../src/replay/replay_clock.cpp) | Playback clock shared by terminal and graphical applications. |
| [viewer.cpp](../src/viewer/viewer.cpp) | Main-thread window/event/render loop and controls. |
| [order_book_chart.hpp](../lib/viewer/order_book_chart.hpp), [order_book_chart.cpp](../src/viewer/order_book_chart.cpp) | Consumer-side chart arrays, bar plotting, zoom, follow mode, and tooltips. |
| [order_book_pressure.hpp](../lib/analytics/order_book_pressure.hpp), [order_book_pressure.cpp](../src/analytics/order_book_pressure.cpp) | Pure pressure calculation from sorted snapshot levels; independent of GUI and replay mutation. |
| [pressure_display.hpp](../lib/viewer/pressure_display.hpp), [pressure_display.cpp](../src/viewer/pressure_display.cpp) | Consumer widget, signed pressure bar, and selected-depth totals. |
| [pressure_history.hpp](../lib/analytics/pressure_history.hpp), [pressure_history.cpp](../src/analytics/pressure_history.cpp) | GUI-independent ring buffer, progress deduplication, replay timestamps, and optional pressure samples. |
| [pressure_history_chart.hpp](../lib/viewer/pressure_history_chart.hpp), [pressure_history_chart.cpp](../src/viewer/pressure_history_chart.cpp) | Consumer sampling, bounded plotting arrays, replay-time axis, follow/fit controls, and hover details. |
| [order_flow.hpp](../lib/analytics/order_flow.hpp), [order_flow.cpp](../src/analytics/order_flow.cpp) | Producer-owned rolling/cumulative flow, replay-time expiration, and displayed execution imbalance. |
| [order_flow_display.hpp](../lib/viewer/order_flow_display.hpp), [order_flow_display.cpp](../src/viewer/order_flow_display.cpp) | Read-only consumer table of bid/ask flow shares. |
| [ViewerDependencies.cmake](../cmake/ViewerDependencies.cmake) | Pinned graphics dependencies and their build targets. |
| [replay_worker_tests.cpp](../tests/replay_worker_tests.cpp) | Threaded replay, immutable snapshots, controls, stop/error behavior, and concurrent readers. |
| [order_book_pressure_tests.cpp](../tests/order_book_pressure_tests.cpp) | Depth selection, extremes, empty/one-sided books, numeric limits, and pressure after actual replay updates. |
| [pressure_history_tests.cpp](../tests/pressure_history_tests.cpp) | Ring wraparound, capacity bounds, duplicate progress, unavailable values, restart, and snapshot-derived history. |
| [order_flow_tests.cpp](../tests/order_flow_tests.cpp) | Exact window boundaries, aging, cumulative totals, execution signs, replacements, backward time, and overflow. |

`itch_core` builds the existing framer and decoder once for both applications. `replay_worker` links that core, the passive replay library, the shared clock, and standard C++ thread support. It has no windowing dependency, so its tests run without a graphics context. `itch_viewer` additionally links the GUI libraries.

The existing terminal implementation includes the clock's new replay-module header. Extracting that clock did not change its public API or the terminal controls.

## Thread ownership

```text
PRODUCER THREAD                              CONSUMER / WINDOW THREAD
---------------                              ------------------------
Read raw records                             Process mouse/keyboard input
Decode supported messages                    Obtain latest const shared pointer
Apply NVDA updates in file order              Draw controls and depth bars
Build an owning full-depth snapshot           Present the next graphics frame
                 |
                 +--- publish latest ------->|
                                             |
                  pause/speed/stop <----------+
```

The producer creates its `BookReplay` as a local object inside `run()`. No live order map, mutable book reference, stream, or borrowed payload view crosses into the UI thread. Every relevant input event is applied before the next event. Display refreshes can be skipped; order events cannot.

The window owns GLFW, Dear ImGui, ImPlot, and the OpenGL context. All graphics calls stay on that thread. It receives `std::shared_ptr<const WorkerSnapshot>`, which owns level vectors, counters, progress, status, and any failure message.

## Latest-snapshot publication

The communication channel is a single latest pointer, not an unbounded queue:

```cpp
mutable std::mutex snapshot_mutex_;
std::shared_ptr<const WorkerSnapshot> latest_;
```

The publication sequence is:

1. While exclusively owning the book, build a new snapshot outside the publication lock.
2. Aggregate **all** populated levels with `book.snapshot(maximum_size)`.
3. Fill the committed record/byte/time counters, NVDA event counts, state, and monotonically increasing generation.
4. Briefly lock and replace `latest_`.
5. Release the lock before continuing replay.

The consumer's `latest()` call briefly locks, copies the shared pointer, and unlocks. It then converts data and draws without holding the mutex. Replacing the producer's pointer cannot destroy a snapshot still held by the consumer, and `const` prevents either side from modifying a published frame through that interface.

At most a small number of current/in-flight snapshots are retained by this design. If the window is slower than publication, it naturally skips stale generations. This affects displayed animation frames, not replay correctness. It does not retain the multi-gigabyte input or a historical frame archive.

The chart rebuilds its floating-point plotting arrays only when the generation changes. Book prices stay fixed-point integers and quantities stay integers; the coordinate conversion is presentation-only.

## Commands, pause, and timing

A separate control mutex protects the requested pause flag and speed. Setters update those fields and notify a condition variable. The producer copies them at checkpoints and during waits, then updates its own `ReplayClock`.

The worker waits before applying a future event. It may publish the previous committed state while waiting or paused. A snapshot therefore never claims to show an execution that has not yet occurred in paced playback.

Waits are short and interruptible. A stop request uses the `std::jthread` stop token and wakes the condition variable. The worker publishes `STOPPED` with its last committed state. Destruction requests stop and joins the thread before destroying mutexes, publication storage, or the application's graphics context.

Restart uses a new worker instance: the old one is stopped and joined first. This avoids two producers updating or publishing into the same logical replay session.

## Completion and failure

The worker uses the same existing length-prefixed framing and message decoders as the terminal program. It supports `S/R/A/F/E/C/X/D/U`, counts unsupported types, and applies only NVDA order events.

Its session-ending rules are the same: an explicit zero-length terminator completes the input; clean EOF without that marker is accepted only immediately after a valid `S/C` event. Incomplete records remain errors.

Errors produce an immutable `ERROR` snapshot and stop production. The UI stays open so the user can inspect the message and restart with another path. Decoder/replay diagnostics also remain available on standard error; the UI includes the rejected type and record number when available.

The final book is retained in the final snapshot. A complete historical session can legitimately end with zero active references after all its removal events. Completion does not manufacture an empty state.

## Libraries and rendering

The optional build uses:

- [GLFW 3.4](https://www.glfw.org/): the native window, input events, and OpenGL context.
- [Dear ImGui 1.90.9](https://github.com/ocornut/imgui/tree/v1.90.9): controls, panels, and widget rendering.
- [ImPlot 0.16](https://github.com/epezent/implot/tree/v0.16): interactive horizontal bar plots and axes.

Exact source revisions and archive hashes are recorded in `cmake/ViewerDependencies.cmake`. The sources and license files remain under the build's `_deps/` directory. The viewer uses ImGui's OpenGL2 renderer for compatibility, with a basic OpenGL-context fallback. It requires a usable desktop windowing/OpenGL environment; the worker and its tests do not.

## Verification

Build and run the seven non-graphical project suites:

```powershell
cmake --build build-ninja --target book_replay_tests book_replay_updates_tests terminal_display_tests replay_worker_tests order_book_pressure_tests pressure_history_tests order_flow_tests
ctest --test-dir build-ninja --output-on-failure -R '^(nvda_insertions|nvda_order_updates|terminal_display|replay_worker|order_book_pressure|pressure_history|order_flow)$' --no-tests=error
```

The worker checks use small synthetic binary sessions. They cover the full order lifecycle, publication consistency, snapshots remaining unchanged after later events, pause/resume during a market-time gap, stop while paused, missing files, rejected updates, and four concurrent readers.

Flow integration checks also cover both resting sides, non-printable C, remaining
quantity on replacement/deletion, cross-symbol isolation, rejected executions,
expiration through unsupported messages, immutable snapshots, and quantities
remaining consistent while multiple consumers read. The optional full-file check
reconciles cumulative additions/removals with final live bid/ask shares and checks
that the flow event count equals the sum of applied A/F/E/C/X/D/U messages.

The order-flow implementation passed all seven project suites and a graphical
replay check. A full run of `S101819-v50.txt` processed 302,347,067 records and
counted 511,895 NVDA flow events, matching the existing applied-message counts.
Its cumulative share accounting was:

| Shares | Bid | Ask |
|---|---:|---:|
| Added | 9,510,209 | 8,920,297 |
| Cancelled/deleted | 8,859,075 | 8,410,608 |
| Executed | 651,271 | 509,825 |
| Replacement in | 2,439,044 | 4,037,325 |
| Replacement out | 2,438,907 | 4,037,189 |

For each side, `added + replacement in - cancelled - executed - replacement out`
was zero, agreeing with the empty final book. These are cumulative displayed-order
quantities, rather than the final rolling window or consolidated trade volume.

For an optional full-file producer check without a window:

```powershell
.\build-ninja\replay_worker_tests.exe .\data\S101819-v50.txt
```

For a bounded graphics smoke check in a graphics-capable environment:

```powershell
.\build-ninja\itch_viewer.exe .\build-ninja\display-demo.itch --speed 0 --start 00:00:00 --hidden --frames 60 --screenshot .\build-ninja\viewer-smoke.bmp
```

The example expects a local synthetic demo file; it is not bundled exchange data. Any suitable uncompressed fixture can be supplied. `--frames` closes after a fixed number of rendered frames. `--hidden` and `--screenshot` require that bound, and screenshots are BMP files captured from the rendered framebuffer. These checks are run explicitly rather than making ordinary CTest runs require a GPU or window server.

The architecture is independent of rendering frequency. Tests validate replay/publication semantics separately from whether the local graphics driver can create a window.

The implementation was checked with all four project suites passing, a bounded
graphical replay of a synthetic session (113 records, five levels per side), and
a full producer replay of `S101819-v50.txt`. The full replay consumed 302,347,067
records, finished with zero active NVDA orders, and matched the existing parser's
NVDA applied counts:

| A | F | E | C | X | D | U |
|---|---|---|---|---|---|---|
| 214,914 | 2,117 | 21,027 | 80 | 100 | 201,542 | 72,115 |

The window was also rendered against the real file during rebuilding. Graphics
smoke checks validate startup, snapshot consumption, chart rendering, and clean
shutdown; they do not replace manual testing of every mouse interaction.
