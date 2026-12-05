# M1 – port design

Binding details for [M1-can-port.md](M1-can-port.md). Facts about `esp_twai`
were read in the ESP-IDF v6.1.1 sources (`components/esp_driver_twai`).

## `candidate_common`

```c
/* board.h: pins and features from Kconfig, nothing else */
#define BOARD_PIN_CAN_TX   CONFIG_CANDIDATE_PIN_CAN_TX
#define BOARD_PIN_CAN_RX   /* TX pin in the self-test build, else CONFIG_CANDIDATE_PIN_CAN_RX */
void board_led_init(void);          /* no-op if CONFIG_CANDIDATE_PIN_LED < 0 */
void board_led_set(bool on);        /* applies CONFIG_CANDIDATE_LED_ACTIVE_LOW */

/* persist.h: the only NVS access in the project (architecture.md §4) */
esp_err_t persist_init(void);       /* nvs init, erase + retry if the partition is unusable, schema */
uint8_t   persist_get_node_id(void);                 esp_err_t persist_set_node_id(uint8_t id);
uint16_t  persist_get_bitrate_kbit(void);            esp_err_t persist_set_bitrate_kbit(uint16_t kbit);
uint8_t   persist_get_led_state(void);               esp_err_t persist_set_led_state(uint8_t state);
uint16_t  persist_get_hw_variant(void);  /* fctry/fct, default CONFIG_CANDIDATE_HW_VARIANT */
uint32_t  persist_get_serial(void);      /* fctry/fct, default: last 4 bytes of the base MAC, big endian */

/* version.h */
uint32_t    version_parse(const char *s);   /* "1.2.3" -> 0x00010203, 0 if malformed */
uint32_t    version_running(void);          /* from esp_app_get_description() */
const char *version_running_str(void);
```

Getters return the default when partition, namespace or key is missing. A
missing `fctry` partition is normal in M1 (default partition table).

## CANopenNode in the build

- `components/CANopenNode` has no `CMakeLists.txt` and is not a component.
  `co_port_esp32` compiles `CANopen.c`, `301/*.c`, `303/CO_LEDs.c`,
  `305/CO_LSSslave.c` and the app's `OD.c`, and exports the include paths.
- The OD folder comes from the CMake variable `CANDIDATE_OD_DIR`. It is empty
  in IDF's early requirements pass (`cmake -P`), so the component guards with
  `CMAKE_SCRIPT_MODE_FILE`; in the real configuration run it is set.
- `CO_driver_target.h`: LSS slave and SDO block transfer enabled, SDO client,
  LSS master, gateway, trace and storage disabled. `CO_CANrx_t` / `CO_CANtx_t`
  are own types (below). Locks: FreeRTOS mutexes for CAN send and OD, a
  critical section for emergency.

## Driver (`CO_driver_esp32.c`)

- **Node:** `twai_new_node_onchip` with pins from `board.h`, bitrate from the
  `CO_CANmodule_init` argument, `fail_retry_cnt = -1`, `tx_queue_depth` = number
  of CANopenNode TX buffers. Self-test build: `enable_self_test` and
  `enable_loopback`. No hardware filter; matching is done in software.
- **TX:** the driver queues the frame **pointer**, so every `CO_CANtx_t`
  embeds its own `twai_frame_t` whose `buffer` points at the buffer's data.
  `CO_CANsend`: if `bufferFull` is still set → report `CO_CAN_ERRTX_OVERFLOW`;
  else set `bufferFull`, count it in `CANtxCount`, `twai_node_transmit` with
  timeout 0. `on_tx_done` finds the buffer from `done_tx_frame`
  (container-of), clears `bufferFull`, decrements `CANtxCount`.
- **RX:** `on_rx_done` calls `twai_node_receive_from_isr` and puts
  id/flags/dlc/data into a FreeRTOS queue (32 entries; full →
  `CO_CAN_ERRRX_OVERFLOW`). The dispatch task matches `rxArray`
  (`((id ^ ident) & mask) == 0`) and calls the object's callback.
- **Callbacks** are `IRAM_ATTR` and use only internal-RAM data
  (`CONFIG_TWAI_ISR_CACHE_SAFE=y`; the driver rejects callbacks outside IRAM).
- **Errors:** `CO_CANmodule_process` maps `twai_node_get_info` (state, TEC,
  REC) to the `CO_CAN_ERR*` bits and handles `CO_CAN_ERRTX_OVERFLOW` as in the
  fork's `example/CO_driver_blank.c`. `on_state_change` to bus-off posts an
  event; the dispatch task calls `twai_node_recover`.
- `CO_CANclearPendingSyncPDOs` cannot remove queued frames: it returns without
  action (SYNC is not used).
- Self-test hooks, compiled only in the self-test build:
  `co_port_set_rx_tap(cb)` (every received frame, from the dispatch task) and
  `co_port_send_raw(id, data, dlc)` (own static frames, not CANopenNode's).

## `co_app`

```c
typedef struct {
    void (*on_init)(CO_t *co);   /* after CO_CANopenInitPDO, before normal mode: OD extensions */
    void (*on_1ms)(CO_t *co);    /* from the 1 ms task, OD locked; may be NULL */
} co_app_config_t;
esp_err_t co_app_start(const co_app_config_t *cfg);
CO_t *co_app_get(void);
```

- Sequence per communication reset: read node-ID and bitrate from `persist`,
  write 0x1018:03 (`version_running`) and :04 (`persist_get_serial`) with the
  OD API, `CO_CANinit` → `CO_LSSinit` → `CO_CANopenInit` →
  `CO_CANopenInitPDO` → `on_init` → `CO_CANsetNormalMode`.
- NMT "reset communication" repeats the sequence; "reset node" calls
  `esp_restart`.
- Tasks: mainline (`CO_process`, period 1 ms, priority 5), 1 ms task
  (SYNC/RPDO/TPDO + `on_1ms`, priority 6), RX dispatch (priority 7).
  `CONFIG_FREERTOS_HZ=1000`.
- LSS store callbacks and the bitrate switch: see architecture.md section 8 (M2).
- OD extensions on objects that a PDO maps (0x6200) must be registered before
  `CO_CANopenInitPDO`, which copies the OD access; `on_init` is too late for
  them. The FW registers them in `app_main` before `co_app_start`.

## Self test (`co_selftest.c`)

Runs as a task in the self-test build and plays the bus partner through the
tap and `co_port_send_raw`. Steps are the self-test list in the acceptance of
M1-can-port.md. Each step logs `SELFTEST <n> <name>: ok` or `FAIL <reason>`;
the run ends with `SELFTEST PASS` or `SELFTEST FAIL`.

The restart steps keep their stage in an `RTC_NOINIT_ATTR` variable with a
magic value: stage 0 runs the bus steps, sets node-ID 0x11 / 250 kbit/s and
restarts; stage 1 expects boot-up on 0x711, restores 0x10 / 500 and restarts;
stage 2 expects boot-up on 0x710 and prints the final result. After that the
test stays idle until the next power cycle.

## As built

- `CANDIDATE_PIN_CAN_TX` / `_RX` default to -1; `board.h` stops the build with
  `#error` if a board profile does not set them.
- The self-test hooks and `co_port_init()` are declared in `co_app.h`.
- The self-test build adds 16 driver TX slots for the raw frames of the test.
- The stage variable is honoured only after a software reset; stage 0 first
  restores node-ID 0x10 / 500 kbit/s if an aborted run left other values.
- CANopenNode sources are compiled with `-Wno-error`; they produce no warnings.
- IDF bootloader size in this configuration: 0x6530 of 0x7000 bytes.
