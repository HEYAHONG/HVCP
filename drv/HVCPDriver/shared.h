#pragma once

#include <windows.h>


//
// Cross-WUDFHost shared state (UMDF 1.9 creates one WUDFHost per device stack).
//
// All fields are fixed-width and pointer-free so the file mapping can be used
// from every host process. Every access is serialized by the named mutex in
// CMyHub. Ring updates publish data before advancing Tail (and advance Head
// after copying data out), so an abandoned mutex left by a crashed host can
// only lose an in-progress record, not corrupt an already published one.
//
#define HVCP_SHARED_STATE_MAGIC      0x50435648UL   // 'HVCP' in little endian
#define HVCP_SHARED_STATE_VERSION    3UL
#define HVCP_SHARED_MAX_PORTS        128
#define HVCP_SHARED_MAX_MEMBERS      1024
#define HVCP_SHARED_RING_SIZE        1024
#define HVCP_SHARED_EVENT_NAME_CCH   96


typedef struct _HVCP_SHARED_RING
{
    ULONG Size;
    ULONG Head;
    ULONG Tail;
    ULONG Reserved;

    BYTE Data[HVCP_SHARED_RING_SIZE];
} HVCP_SHARED_RING, *PHVCP_SHARED_RING;


typedef struct _HVCP_SHARED_PORT
{
    ULONG InUse;
    ULONG Group;
    ULONG OwnerProcessId;
    ULONG Reserved0;

    ULONGLONG Generation;

    WCHAR EventName[HVCP_SHARED_EVENT_NAME_CCH];

    ULONG Reserved[8];
} HVCP_SHARED_PORT, *PHVCP_SHARED_PORT;


typedef struct _HVCP_SHARED_MEMBER
{
    ULONG InUse;
    ULONG PortSlot;
    ULONG ProcessId;
    ULONG Reserved0;

    ULONGLONG Generation;

    HVCP_SHARED_RING Ring;
} HVCP_SHARED_MEMBER, *PHVCP_SHARED_MEMBER;


typedef struct _HVCP_SHARED_STATE
{
    ULONG Magic;
    ULONG Version;
    ULONG Size;
    volatile ULONG Initialized;

    ULONGLONG NextPortGeneration;
    ULONGLONG NextMemberGeneration;

    ULONG Reserved[8];

    HVCP_SHARED_PORT Ports[HVCP_SHARED_MAX_PORTS];
    HVCP_SHARED_MEMBER Members[HVCP_SHARED_MAX_MEMBERS];
} HVCP_SHARED_STATE, *PHVCP_SHARED_STATE;
