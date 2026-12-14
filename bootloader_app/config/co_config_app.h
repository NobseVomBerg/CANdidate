#pragma once

/* Stack switches of the BL app, included by CO_driver_target.h: no PDO, no emergency history. */

#define CO_CONFIG_PDO (0)

#define CO_CONFIG_EM (CO_CONFIG_EM_PRODUCER | CO_CONFIG_GLOBAL_FLAG_CALLBACK_PRE | CO_CONFIG_GLOBAL_FLAG_TIMERNEXT)