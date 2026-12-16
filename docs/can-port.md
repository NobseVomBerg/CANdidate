# CAN port (`components/co_port_esp32`)

Section 5 of [architecture.md](architecture.md) in full. The design of the
port with its task and locking model is in
[milestones/M1-port-design.md](milestones/M1-port-design.md).

- One driver file implements CANopenNode's `CO_driver` interface on `esp_twai`.
- RX: the driver callback only copies the frame into a queue; a task
  dispatches to CANopenNode. Reason: `CONFIG_TWAI_ISR_CACHE_SAFE` keeps
  reception alive during flash writes, and then callback code and data must be
  in internal RAM.
- Driver calls (checked against the v6.1.1 headers): `twai_new_node_onchip`,
  `twai_node_register_event_callbacks` (`on_rx_done`, `on_state_change`,
  `on_error`, `on_tx_done`), `twai_node_receive_from_isr` (only inside
  `on_rx_done`), `twai_node_transmit`, `twai_node_recover`,
  `twai_node_reconfig_timing`.
- `twai_node_transmit` queues the frame by pointer: frame and data must stay
  valid until `on_tx_done`, which is also called for a failed frame.
- Measured in M1: no frame is lost while NVS is written (200 of 200).
- Tasks: mainline (`CO_process`, 1 ms tick source), realtime 1 ms
  (SYNC/RPDO/TPDO), RX dispatch, all on core `CONFIG_CANDIDATE_CO_CORE`: 1 in
  the FW (M7), no affinity in the BL, which keeps its image. The mainline task
  creates the TWAI node in every communication reset, so the TWAI interrupt
  runs on that core too (asserted in `CO_CANmodule_init`).
- Until FW 1.2.1 and BL 1.0.0 the mainline passes `CO_process` the time
  since its last call in microseconds (`esp_timer`). CANopenNode restarts the
  heartbeat timer at its full period when it sends, so when 1000 ticks
  measure a microsecond less than a second the heartbeat leaves a tick late:
  1001 ms instead of 1000 ms, in some starts in every period (M8, setup
  `tft`; the reference FW showed 1000 ms). Fix planned: whole ticks
  (FW 1.2.2, BL 1.0.1).
- Bus-off: the driver starts the recovery at once. The stack is told about
  the bus-off only when the node is active again, because no frame can leave
  before: EMCY 0x8140, then EMCY 0x0000. The communication error switches the
  node to pre-operational; the master starts it again. Verified with a
  provoked bus-off (0x2100:04) in the self test and on a real bus (TC9163).
- TX overflow is cleared as in the fork's fix (not only when an error counter
  changes).
- Pins, bitrate and node-ID never come from constants in code: pins from the
  board profile ([hardware.md](hardware.md)), bitrate and node-ID from
  persistence.
