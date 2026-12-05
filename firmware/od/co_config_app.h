#pragma once

/* Stack switches of the FW app, included by CO_driver_target.h (the OD of this app has all of them). */

#define CO_CONFIG_PDO                                                                                                  \
    (CO_CONFIG_RPDO_ENABLE | CO_CONFIG_TPDO_ENABLE | CO_CONFIG_RPDO_TIMERS_ENABLE | CO_CONFIG_TPDO_TIMERS_ENABLE       \
     | CO_CONFIG_PDO_OD_IO_ACCESS | CO_CONFIG_GLOBAL_RT_FLAG_CALLBACK_PRE | CO_CONFIG_GLOBAL_FLAG_TIMERNEXT          \
     | CO_CONFIG_GLOBAL_FLAG_OD_DYNAMIC)

/* Emergency producer with the error history 0x1003 */
#define CO_CONFIG_EM                                                                                                   \
    (CO_CONFIG_EM_PRODUCER | CO_CONFIG_EM_HISTORY | CO_CONFIG_GLOBAL_FLAG_CALLBACK_PRE                                 \
     | CO_CONFIG_GLOBAL_FLAG_TIMERNEXT)
