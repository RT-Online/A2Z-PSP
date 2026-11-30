#include <pspimport.s>

    .set noreorder

/* Optional SystemCtrlForUser import for the launch's storage mapping. */
    IMPORT_START "SystemCtrlForUser", 0x40090000
    IMPORT_FUNC "SystemCtrlForUser", 0xad9849fe, sctrlKernelMsIsEf
