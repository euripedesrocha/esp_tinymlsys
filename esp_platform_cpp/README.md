# esp_platform_cpp

C++ resource wrappers for ESP-IDF applications. The component owns native driver
handles and exposes their configuration, operations, and error codes through C++
interfaces. It can be used directly from a FreeRTOS application.

The component provides `esp::platform::gptimer`, a wrapper for ESP-IDF's
general-purpose hardware timer driver; `esp::platform::i2c` wrappers for native
I2C master buses and devices; `esp::platform::event_loop` for native event-loop
ownership; and `esp::platform::event_registration` for handler-registration
ownership. GPTimer supports counter access, alarms, native interrupt callbacks, and
native timer resource ownership. I2C provides
synchronous byte-span transfers.

## Requirements

- ESP-IDF 6.0 or newer and a target supporting the peripherals used.
- A C++26 compiler supporting `-fcontracts` and `-freflection`. The component
  enables both flags.
- The `esp_freertos_cpp` component.
- `CONFIG_GPTIMER_ISR_CACHE_SAFE` disabled when using the GPTimer wrapper.
- `CONFIG_COMPILER_CXX_EXCEPTIONS=y` is required because resource acquisition
  reports IDF failures by throwing `std::system_error`.
- The event wrappers depend on ESP-IDF's `esp_event` component.

## Add to an application

For a local checkout, add these dependencies to your application's
`main/idf_component.yml`, replacing the paths with your checkout location:

```yaml
dependencies:
  esp_platform_cpp:
    version: "*"
    override_path: /path/to/esp_tinymlsys/esp_platform_cpp
  esp_freertos_cpp:
    version: "*"
    override_path: /path/to/esp_tinymlsys/esp_freertos_cpp
```

Declare the dependency in `main/CMakeLists.txt`:

```cmake
idf_component_register(SRCS "main.cpp" REQUIRES esp_platform_cpp)
```

Include `esp_platform_cpp/gptimer.hpp` to use the timer. Build with
`idf.py build`; the component supplies its C++26, contract, and reflection
compiler flags.
`esp_contracts` provides a default `handle_contract_violation` (configurable via `CONFIG_ESP_CONTRACTS_DEFAULT_HANDLER`).
See [native GPTimer tests](test_apps/catch2/main/test_gptimer.cpp) for wrapper
usage and the [test-app README](test_apps/catch2/README.md) for build and run
commands.

## Timer operations

Pass a `gptimer_config_t` to the constructor to select the clock source, counting
direction, resolution, interrupt priority, and native driver flags. Without a
configuration, the timer uses the default clock source and counts up at 1 MHz.

| Operation                                             | Purpose                                                                                |
| ----------------------------------------------------- | -------------------------------------------------------------------------------------- |
| `start()`, `stop()`                                   | Start or stop counting.                                                                |
| `count()`, `set_count(value)`                         | Read or set the counter.                                                               |
| `resolution_hz()`, `max_count()`                      | Query the tick rate and counter limit.                                                 |
| `ticks_for(duration)`                                 | Convert a nonnegative duration to ticks, rounding up. The result must fit the counter. |
| `set_alarm(config)`, `clear_alarm()`                  | Configure or disable an alarm.                                                         |

Argument ranges are preconditions. Callback signatures are checked at compile
time; ISR safety and callback-state lifetime remain the caller's responsibility.

Driver operations return `std::expected` with an `esp_err_t` error. Check the
result before using its value or assuming the operation succeeded. Timer
creation and setup failures throw `std::system_error` with the IDF error code;
if setup fails after acquiring the handle, construction unwinds and releases
it. GPTimer operations still require the application's contract-violation
handler for contract failures. Destruction follows the native stop, disable,
and delete sequence. Cleanup errors are logged, and the remaining cleanup
operations still run.

## Ownership and callback lifetime

The timer owns its driver handle and releases it on destruction. It is
noncopyable and nonmovable. Construct and destroy timers from task context.

Pass an optional native `gptimer_alarm_cb_t` callback and `void*` user context
as the constructor's second and third arguments. They are registered directly
with IDF. A null callback selects counter-only use without interrupt callback
registration; a null context is valid if the callback does not need one.

The callback receives the native timer handle, alarm event, and the supplied
context. It runs in ISR context, must be ISR-safe and nonthrowing, and returns
whether an ISR yield is needed. The caller is responsible for the context's
lifetime and ISR-safe access to its state. The same callback handles one-shot
and auto-reloading alarms, selected through `set_alarm()`.

`stop()` stops counting; an existing callback may still be executing when it
returns. Keep callback state alive through native timer destruction. Declare
that state before the timer so it outlives the complete stop, disable, and
delete sequence. Stop producers and serialize lifecycle operations before
resource destruction.

## I2C operations

Include `esp_platform_cpp/i2c.hpp`. Construct `esp::platform::i2c::master_bus`
from an `i2c_master_bus_config_t`, then construct a `device` from that bus and
an `i2c_device_config_t`. `device::write`, `read`, and `transmit_receive` take
`std::span` buffers and a `std::chrono::milliseconds` timeout. The combined
operation uses a repeated START without an intervening STOP. A timeout must be
nonnegative and fit in `int` milliseconds. Transfers return
`std::expected<void, esp_err_t>`; check the result for native driver errors.

Bus construction throws `std::system_error` if ESP-IDF cannot create the native
bus. Device construction requires `configuration.scl_speed_hz > 0`; violating
this precondition is a contract failure. If ESP-IDF cannot allocate the native
device, construction throws `std::system_error`. These exceptions carry an
`std::error_code` using `esp::platform::idf_category()`;
`make_error_code(esp_err_t)` creates codes in the same category. The category's
messages use `esp_err_to_name`.

The bus and device wrappers are noncopyable but movable. Moving transfers the
same native handle and leaves the source wrapper empty; references to the C++
wrapper remain bound to the source object. Keep the bus alive longer than all
devices created from it. Construct and destroy resources and perform
synchronous transfers from task context.

Native resource deletion errors are logged with `ESP_LOGE`; destruction
continues after the error.

Synchronous transfer spans must remain valid for the call. The constrained
`invoke` member forwards an action and its arguments to the native handle when
the action is invocable for that handle type. The action follows ESP-IDF's
execution-context and buffer-lifetime requirements. Use synchronous driver
configuration for blocking transfers. Native asynchronous operations borrow
their buffers until completion.

See [I2C wrapper tests](test_apps/catch2/main/test_i2c.cpp) for native-call and
transfer examples. The test app README describes its emulator and hardware
profiles.

## Event loops and registration

Include `esp_platform_cpp/event.hpp` for custom event-loop ownership and handler
registration. To own a native custom event loop, pass an
`esp_event_loop_args_t` to configure its queue and dispatch task; `queue_size`
must be positive. Construct and destroy the loop from task context. Set `task_name`
to `nullptr` for manual dispatch, or provide a task name, priority, stack size,
and core ID for a dedicated task. IDF borrows the configuration's `task_name`
pointer, so its storage must outlive the loop. The noncopyable, movable loop
owns its native handle and dispatch resources; moving it transfers the same
native handle and leaves the source empty. The loop must outlive all
registrations and other users of that handle. Its constrained `invoke` forwards
an action and arguments to the native handle, which remains borrowed by the
action. Follow the action's execution-context and argument-lifetime requirements.

Loop creation throws `std::system_error` on an IDF error, using the component's
`esp::platform::idf_category()` error category. Native loop deletion errors are
logged, and cleanup continues. The wrapper does not change ownership of
ESP-IDF's default event loop.

Register a handler for an exact event base and ID on the default event loop or a
borrowed custom loop. The registration owns the native handler instance; the loop, base, and callback
state are borrowed and must remain valid through callback execution. Construct
and destroy registrations from task context. Destroy registrations outside
their callback when releasing callback state, so native unregistration can join
running callbacks. Registrations are noncopyable but movable; moving transfers
the owned registration. Registration construction throws `std::system_error`
if IDF registration fails. Unregistration errors are logged, and cleanup
continues.

See [event registration tests](test_apps/catch2/main/test_event_registration.cpp)
for default and custom loop usage.

## Reflected resource ownership

Include `esp_platform_cpp/resource.hpp` to define an owning
`esp::platform::resource<Create, Destroy>`, passing the native functions
directly as template arguments. Their native function signatures must be
inspectable, and the create and destroy calls must be valid for the creation
arguments and inferred handle. The destroyer must take one pointer handle and
return `void` or `esp_err_t`. The creator must either return that handle or
return `esp_err_t` and have one intended matching handle output parameter,
which may appear among its inputs. For a status-returning creator, supply the
other inputs in declaration order with the output omitted. Reflection inspects
the signatures to infer the handle and adapt the calls. Choose a suitable
create/destroy pair; for native functions with other signatures, write a
custom RAII wrapper.

The wrapper is noncopyable but movable, owns the handle, and treats a null
handle from a direct-return creator as empty. Moving transfers the same native
handle and leaves the source wrapper empty. Creator status failures throw
`std::system_error` with the creator name and `idf_category()`; cleanup errors
are logged and destruction continues. `operator bool` reports handle validity.
`invoke` requires a valid resource and calls a constrained action with a
borrowed handle and forwarded arguments. The action must preserve resource
ownership and follow the native API's execution-context and lifetime rules.
The I2C and event-loop wrappers use this facility for native handle ownership.
See [resource tests](test_apps/host/main/test_resource.cpp) for creator forms
and invocation examples.
