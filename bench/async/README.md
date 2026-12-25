# `bench/async/` — nanobench scenarios for `oran-async`

## What this bucket benchmarks

`oran-async` owns the executor and backpressure primitives that every higher layer
sits on. This scenario measures the cost of bounded channel handoff against a
direct coroutine-local loop as a baseline for mailbox and orchestration paths.

## Scenarios

| File | A vs. B |
| --- | --- |
| [`scenarios/channel_ping_pong.cpp`](scenarios/channel_ping_pong.cpp) | Direct coroutine post loop *vs.* `Channel<int>` ping-pong with capacity 1. |

## Running

```sh
xmake build bench-async
xmake run bench-async
```

Output is nanobench's Markdown table on stdout.
