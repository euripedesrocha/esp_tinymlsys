# esp-execution

`esp-execution` is a small, portable C++26 teaching component for learning the sender → receiver → operation-state
lifecycle on both the ESP-IDF Linux target and embedded targets. It is not a conforming implementation of the C++
Execution control library.

The vocabulary follows the N5054 working draft, including the current `sender_tag`, `receiver_tag`, and
`operation_state_tag` names. The standard-derived sender/receiver vocabulary and adaptors are defined in namespace
`esp::execution`. Project-owned portable extensions are in `esp::execution::ext`; platform
resources remain in their explicit `idf` and `freertos` namespaces.

> [!WARNING]
> This implementation is incomplete. Do not treat it as a substitute for `std::execution` or
> a production execution library.

## Requirements

- ESP-IDF 6.0 or newer
- A C++26 compiler supporting `-fcontracts` and `-freflection`; the component enables these flags.

The sender/receiver vocabulary and generic adaptors are defined in headers. The ESP-IDF component also builds a
FreeRTOS task scheduling resource and depends on [`esp_freertos_cpp`](../esp_freertos_cpp/README.md) and FreeRTOS.
On non-Linux targets it also depends on [`esp_platform_cpp`](../esp_platform_cpp/README.md) and ESP-IDF system
facilities. The GPTimer scheduling resource is built when the target supports GPTimer and
`CONFIG_GPTIMER_ISR_CACHE_SAFE` is disabled.

## Header Organization

Include `esp_execution.hpp` for the standard-derived vocabulary and adaptors:

```cpp
#include "esp_execution.hpp"
```

The umbrella header exports only the standard-derived vocabulary and adaptors. Project-owned portable
extensions require explicit includes under [`include/esp_execution/ext`](include/esp_execution/ext):
`repeat*` adaptors (`ext/repeat.hpp`), byte I/O (`ext/io/primitives.hpp` and
`ext/io/operations.hpp`), and enum flags
(`ext/enum_flags.hpp`). These are project extension APIs, not standard execution APIs. Platform scheduling
resources also require explicit headers: [`freertos/task_context.hpp`](include/esp_execution/freertos/task_context.hpp)
and [`idf/gptimer_sender.hpp`](include/esp_execution/idf/gptimer_sender.hpp).

## Lifecycle

The generic process has three distinct stages:

```mermaid
flowchart LR
    construct[Construct sender] --> connect["connect(sender, receiver)"]
    connect -->|returns| operation[Operation state]
    operation --> start["start(operation)"]
    start --> completion{Exactly one completion}
    completion --> value["set_value(...)"]
    completion --> error["set_error(...)"]
    completion --> stopped["set_stopped()"]
```

1. Constructing a sender describes work and its possible completion signatures without running anything.
2. `connect` binds the sender to a receiver and returns an operation state. The operation state owns everything required
   to execute the operation independently of the original sender and receiver objects.
3. `start` begins the operation and may be called at most once. Once started, exactly one of `set_value`, `set_error`,
   or `set_stopped` completes it. After that completion executes, the operation state is invalid and must not be
   accessed or started again.

For `just(40)`, sender construction stores `40`, and connection transfers it together with the receiver into the
operation state. Starting that operation delivers the stored value directly to the receiver:

```mermaid
flowchart LR
    start["start(operation)"] --> just_start["just operation.start()"]
    just_start --> complete["set_value(receiver, 40)"]
    complete --> receive["receiver.set_value(40)"]
```

Adding `then` changes the receiver connected to `just`. It does not create an additional operation-state layer. During
connection, `then` wraps the final receiver with its callable and connects that adapted receiver to `just`:

```cpp
using namespace esp::execution;

auto work = just(40) | then([](int value) noexcept { return value + 2; });
auto operation = connect(std::move(work), teaching_receiver{&result});
start(operation);
```

When the operation is started, the complete synchronous call chain is:

```mermaid
flowchart LR
    start["start(operation)"] --> just_start["just operation.start()"]
    just_start --> upstream_value["set_value(then receiver adaptor, 40)"]
    upstream_value --> invoke[Invoke callable with 40]
    invoke --> result[Callable returns 42]
    result --> downstream_value["set_value(teaching_receiver, 42)"]
    downstream_value --> receive["teaching_receiver.set_value(42)"]
```

The `just`, `just_error`, and `just_stopped` factories complete synchronously on the thread or FreeRTOS task that calls
`start`. `then` invokes its callable inline on whichever execution context delivers the upstream value completion.
Scheduling senders can complete asynchronously on a worker task or in an ISR.

Operation states supplied by this component are immovable and noncopyable. Completion functions and `start` are required
to be `noexcept`.

A `freertos::task_context` owns one worker with separate bounded queues for work and ISR rejections.
Scheduler handles and started operations borrow the context. Task submissions report admission failures
inline. If the work queue is full during ISR submission, the worker reports `schedule_error::queue_full`
through the rejection queue. Each queue has the configured capacity. Exhausting the rejection queue
terminates the application.

Stop producers and wait for submissions to return before calling `finish()` or destroying the context.
The worker finishes in-flight work and completes queued operations in both queues with `set_stopped()`
before exiting. See the [task context header](include/esp_execution/freertos/task_context.hpp) for
admission policies and lifecycle details.

[`idf::gptimer_source`](include/esp_execution/idf/gptimer_sender.hpp) owns a count-up GPTimer
and borrows a `freertos::task_context`. Construction configures the timer, and native setup
failures throw `std::system_error`. Starting `source.after(delay)` schedules the request on the
worker. The worker resets, configures, and starts the timer. Its ISR posts an alarm notification
to the worker's existing queue. The worker stops the timer and completes the sender.

Keep the source and its worker alive through every operation, and finish pending alarms before
stopping the worker. An overlapping wait reports `idf::gptimer_alarm_error::busy`.
Unrepresentable delays report `deadline_out_of_range`, native failures report `esp_err_t`, and
nonpositive delays are treated as zero. Use `idf::schedule_after(source, delay, destination)` to
continue on another scheduler after the alarm.

The [basic example](examples/basic) demonstrates an explicit receiver. The
[GPTimer blink](examples/gptimer_blink) and [ping-pong](examples/gptimer_ping_pong) examples demonstrate timer-to-task
handoffs.

## References

- [N5054 working draft snapshot](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/n5054.pdf)
- [Evolving Execution chapter](https://eel.is/c++draft/exec)
- [Evolving sender concepts](https://eel.is/c++draft/exec.snd.concepts)
