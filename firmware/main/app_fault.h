#pragma once

#include "CANopen.h"

/* Fault injection, OD record 0x2100 (docs/milestones/M6-template.md block B). Never persisted. */
void app_fault_init(void);
/* co_app hooks: from the 1 ms task (OD locked) and after each communication reset */
void app_fault_on_1ms(CO_t *co);
void app_fault_on_comm_reset(CO_t *co);
