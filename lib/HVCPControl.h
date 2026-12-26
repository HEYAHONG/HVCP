#ifndef HVCP_CONTROL_H
#define HVCP_CONTROL_H

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

//
// HVCP serial port control interface (DeviceIoControl).
//
// IOCTL_HVCP_GET_CONFIG requires a handle with read access.
// IOCTL_HVCP_SET_CONFIG requires a handle with write access.
// The control applies to the whole serial port which owns the handle
// (all members of that port share the setting).
//

//
// This header is shared by user-mode applications and the UMDF driver.
// The driver includes the DDK device headers which already define the
// following macros; fallbacks are provided here so that user-mode code
// does not have to include <winioctl.h> (which redefines SERIAL_* macros
// on some old WinDDK versions).
//
#ifndef CTL_CODE
#define CTL_CODE( DeviceType, Function, Method, Access ) (                 \
    ((DeviceType) << 16) | ((Access) << 14) | ((Function) << 2) | (Method) \
)
#endif

#ifndef FILE_DEVICE_UNKNOWN
#define FILE_DEVICE_UNKNOWN             0x00000022
#endif

#ifndef METHOD_BUFFERED
#define METHOD_BUFFERED                 0
#endif

#ifndef FILE_READ_ACCESS
#define FILE_READ_ACCESS                (0x0001)
#endif

#ifndef FILE_WRITE_ACCESS
#define FILE_WRITE_ACCESS               (0x0002)
#endif

#define IOCTL_HVCP_GET_CONFIG   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_HVCP_SET_CONFIG   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)

//
// Flags for IOCTL_HVCP_SET_CONFIG.
// Fields whose flag is not set are ignored. Flags == 0 or unknown bits are invalid.
//

#define HVCP_CONFIG_SET_GROUP           0x00000001UL
#define HVCP_CONFIG_SET_MULTIPLE_OPEN   0x00000002UL

//
// Output structure of IOCTL_HVCP_GET_CONFIG.
//
// Size         driver returns sizeof(HVCP_CONFIG).
// Group        0 is the default public group; other values are non-default groups.
// MultipleOpen TRUE means the serial port can be opened more than once, FALSE means exclusive.
//              The default is TRUE.
//

typedef struct _HVCP_CONFIG
{
    ULONG Size;
    ULONG Group;
    BOOL  MultipleOpen;
} HVCP_CONFIG, *PHVCP_CONFIG;

//
// Input structure of IOCTL_HVCP_SET_CONFIG.
//
// Size         must equal sizeof(HVCP_CONFIG_SET).
// Flags        combination of HVCP_CONFIG_SET_GROUP / HVCP_CONFIG_SET_MULTIPLE_OPEN.
// Group        used only when Flags contains HVCP_CONFIG_SET_GROUP.
// MultipleOpen used only when Flags contains HVCP_CONFIG_SET_MULTIPLE_OPEN; must be TRUE or FALSE.
//

typedef struct _HVCP_CONFIG_SET
{
    ULONG Size;
    ULONG Flags;
    ULONG Group;
    BOOL  MultipleOpen;
} HVCP_CONFIG_SET, *PHVCP_CONFIG_SET;

#ifdef __cplusplus
}
#endif

#endif // HVCP_CONTROL_H
