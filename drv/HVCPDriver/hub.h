#pragma once

#include "internal.h"


class CMyQueueHandle;

#define HVCP_SERIAL_VALID_WAIT_MASK (SERIAL_EV_RXCHAR | SERIAL_EV_RXFLAG | \
    SERIAL_EV_TXEMPTY | SERIAL_EV_CTS | SERIAL_EV_DSR | SERIAL_EV_RLSD | \
    SERIAL_EV_BREAK | SERIAL_EV_ERR | SERIAL_EV_RING | SERIAL_EV_PERR | \
    SERIAL_EV_RX80FULL | SERIAL_EV_EVENT1 | SERIAL_EV_EVENT2)

//
// Local member/mailbox context plus the cross-WUDFHost routing table.
//
// A member is (CMyDevice*, PID). The local CMyQueueHandle owns the manual read
// queue and pending requests; its receive ring lives in a named file mapping
// shared by all WUDFHost processes. A per-port named event wakes the owning
// host's worker thread after a write or a newly queued read.
//
// UMDF 1.9 has one WUDFHost per device stack, so no state that must be seen by
// another serial port may live only in a process-local singleton. All shared
// state below is in the named mapping and protected by the named mutex.
//
class CMyHub
{
private:

    HANDLE m_hMutex;

    HANDLE m_hMapping;

    PHVCP_SHARED_STATE m_pShared;

    BOOL m_bSharedReady;

    PSECURITY_DESCRIPTOR m_pSD;

    //
    // Used only when the shared mapping cannot be created. Device startup
    // then fails (RegisterDevice returns an error) instead of silently
    // pretending that cross-port routing works.
    //
    CRITICAL_SECTION m_LocalLock;

    //
    // Local members owned by this WUDFHost process. Remote members exist only
    // in m_pShared->Members.
    //
    LIST_ENTRY m_MemberList;

    CMyHub(VOID);
    ~CMyHub(VOID);
    CMyHub(const CMyHub &);
    CMyHub & operator = (const CMyHub &);

    HRESULT InitializeShared(VOID);

    VOID ReapDeadPortsLocked(VOID);

    BOOL FindFreePortSlotLocked(__out PULONG pSlot);

    BOOL FindFreeMemberSlotLocked(__out PULONG pSlot);

    BOOL IsDeviceRegisteredLocked(__in CMyDevice *pDevice)
    {
        return (pDevice != NULL) && (pDevice->m_RegisteredInHub != FALSE);
    }

    BOOL IsOwnPortCurrentLocked(__in CMyDevice *pDevice);

    PHVCP_SHARED_PORT GetOwnPortLocked(__in CMyDevice *pDevice);

    CMyQueueHandle * FindMemberLocked(__in CMyDevice *pDevice,__in ULONG ProcessId);

    ULONG CountOpenHandlesLocked(__in CMyDevice *pDevice);

    PHVCP_SHARED_MEMBER GetSharedMemberLocked(__in CMyQueueHandle *pMember);

    VOID ClearSharedMemberLocked(__in ULONG MemberSlot);

    VOID ClearSharedPortLocked(__in ULONG PortSlot);

    HRESULT MakePortEvent(__in ULONG PortSlot,__in ULONGLONG Generation,__out HANDLE *ppEvent,__out WCHAR *pName);

    VOID DeliverForHandle(__in CMyQueueHandle *pMember);

public:

    static VOID ProcessAttach(VOID);

    static VOID ProcessDetach(VOID);

    static CMyHub * Instance(VOID);

    VOID Lock(VOID)
    {
        if ((m_bSharedReady != FALSE) && (m_hMutex != NULL))
        {
            DWORD wait = WaitForSingleObject(m_hMutex, INFINITE);

            //
            // WAIT_ABANDONED still grants ownership; shared structures are
            // written so that a crash can only drop an unfinished update.
            //
            UNREFERENCED_PARAMETER(wait);
        }
        else
        {
            EnterCriticalSection(&m_LocalLock);
        }
    }

    VOID Unlock(VOID)
    {
        if ((m_bSharedReady != FALSE) && (m_hMutex != NULL))
        {
            ReleaseMutex(m_hMutex);
        }
        else
        {
            LeaveCriticalSection(&m_LocalLock);
        }
    }

    //
    // Devices: create/remove the shared port entry (and its named event).
    //
    HRESULT RegisterDevice(__in CMyDevice *pDevice);

    VOID UnregisterDevice(__in CMyDevice *pDevice);

    //
    // Open handles of a (device,PID) member. The first open creates the local
    // member and its shared member slot; later opens only increment the local
    // open count. ppMember returns a reference (caller Release).
    //
    HRESULT OpenHandle(__in CMyDevice *pDevice,__in ULONG ProcessId,__out CMyQueueHandle **ppMember);

    //
    // Close one open handle; only the last one removes the member and its
    // shared slot.
    //
    VOID CloseHandle(__in CMyDevice *pDevice,__in ULONG ProcessId);

    CMyQueueHandle * FindMember(__in CMyDevice *pDevice,__in ULONG ProcessId);

    //
    // Route one write to the shared rings of all matching members and wake
    // each recipient port's worker thread.
    //
    HRESULT RouteWrite(__in CMyQueueHandle *pSender,__in_bcount(Length) const PBYTE pData,__in SIZE_T Length);

    //
    // Queue a read on the member's own manual queue and wake its port worker.
    //
    VOID QueueRead(__in CMyQueueHandle *pMember,__in IWDFIoRequest *pRequest);

    //
    // Called by a port's worker thread: move data from this port's shared
    // member rings into pending read requests of this WUDFHost.
    //
    VOID DeliverForDevice(__in CMyDevice *pDevice);

    HRESULT GetConfig(__in CMyDevice *pDevice,__out PULONG pGroup,__out PBOOL pMultipleOpen);

    HRESULT SetConfig(__in CMyDevice *pDevice,__in ULONG Flags,__in ULONG Group,__in BOOL MultipleOpen);

    HRESULT QueueWaitRequest(__in CMyQueueHandle *pMember,
                             __in IWDFIoRequest *pRequest,
                             __out PULONG pEvents,
                             __out PBOOL pPending);

    HRESULT SetSerialWaitMask(__in CMyQueueHandle *pMember,
                              __in ULONG NewMask,
                              __out IWDFIoRequest **ppOldWait);

    HRESULT GetSerialWaitMask(__in CMyQueueHandle *pMember,
                              __out PULONG pMask);

    HRESULT QueryCommStatus(__in CMyQueueHandle *pMember,
                            __out PSERIAL_STATUS pStatus);

    HRESULT PurgeMember(__in CMyQueueHandle *pMember,
                        __in ULONG Mask);

    VOID AbortReads(__in CMyQueueHandle *pMember);

    VOID NotifyTxEmpty(__in CMyQueueHandle *pSender);

    static VOID CompleteWaitRequest(__in IWDFIoRequest *pRequest,
                                    __in ULONG Events);
};


//
// Hold CMyHub's global lock (named cross-process mutex, recursive).
//
class CMyHubLock
{
public:

    CMyHubLock(VOID)
    {
        CMyHub::Instance()->Lock();
    }

    ~CMyHubLock(VOID)
    {
        CMyHub::Instance()->Unlock();
    }

private:

    CMyHubLock(const CMyHubLock &);
    CMyHubLock & operator = (const CMyHubLock &);
};
