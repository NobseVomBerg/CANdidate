/* Named values of CANdidate's command objects, for the panels of CANopen Bench:
 * the plugin ties these tables to the objects (plugin.py, object_fields), so a panel
 * offers "stop" or "load" instead of a number. Not part of the firmware build. */

/// Program control 0x1F51:01 (CiA 302-3)
typedef enum eProgramControl {
    stop = 0,   //!< in the FW: restart into the bootloader
    start = 1,  //!< in the bootloader: start the installed firmware
    reset = 2,  //!< restart the running app
    clear = 3,  //!< in the bootloader: erase the firmware
} eProgramControl;

/// Store parameters 0x1010:01 (CiA 301)
typedef enum eStoreParameters {
    save = 0x65766173,  //!< "save": store the parameters of this app
} eStoreParameters;

/// Restore default parameters 0x1011:01 (CiA 301)
typedef enum eRestoreParameters {
    load = 0x64616F6C,  //!< "load": defaults from the next reset on
} eRestoreParameters;

/// Display page 0x2400:01 (module display, docs/modules/display.md)
typedef enum eDisplayPage {
    status_page = 0,  //!< the status of the node
    text_page = 1,    //!< the four lines 0x2400:02 to :05
} eDisplayPage;

/// Display status 0x2400:07
typedef enum eDisplayStatus {
    answered = 0,      //!< the panel answered at the start
    no_answer = 1,     //!< no answer, or not yet: the panel is read about 0.3 s after the start
    start_failed = 2,  //!< the module could not start
} eDisplayStatus;
