#include "internal.h"
#include <sddl.h>


#define HVCP_SHARED_OBJECT_SDDL    L"D:P(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;NS)(A;;GA;;;BA)"
#define HVCP_SHARED_MUTEX_NAME     L"HVCP_SharedMutex_v3"
#define HVCP_SHARED_MAPPING_NAME   L"HVCP_SharedState_v3"


static CRITICAL_SECTION g_HubInitLock;
static CMyHub * volatile g_pHub = NULL;


//
// User-mode headers do not provide the kernel LIST_ENTRY helpers.
//
static VOID HubListInitialize(__out PLIST_ENTRY pHead)
{
    pHead->Flink = pHead;
    pHead->Blink = pHead;
}

static BOOL HubListIsEmpty(__in PLIST_ENTRY pHead)
{
    return (pHead->Flink == pHead) ? TRUE : FALSE;
}

static VOID HubListInsertTail(__in PLIST_ENTRY pHead,__in PLIST_ENTRY pEntry)
{
    pEntry->Flink = pHead;
    pEntry->Blink = pHead->Blink;
    pHead->Blink->Flink = pEntry;
    pHead->Blink = pEntry;
}

static VOID HubListRemove(__in PLIST_ENTRY pEntry)
{
    pEntry->Blink->Flink = pEntry->Flink;
    pEntry->Flink->Blink = pEntry->Blink;
    pEntry->Flink = pEntry;
    pEntry->Blink = pEntry;
}

static PLIST_ENTRY HubListRemoveHead(__in PLIST_ENTRY pHead)
{
    PLIST_ENTRY pEntry = pHead->Flink;

    HubListRemove(pEntry);

    return pEntry;
}

static VOID HubPurgeMemberQueues(__in CMyQueueHandle *pMember)
{
    if (pMember == NULL)
    {
        return;
    }

    if (pMember->m_FxWaitQueue != NULL)
    {
        pMember->m_FxWaitQueue->PurgeSynchronously();
    }

    if (pMember->m_FxReadQueue != NULL)
    {
        pMember->m_FxReadQueue->PurgeSynchronously();
    }
}


//
// Shared ring buffer helpers. Offsets (not pointers) are stored so every host
// can use the same memory. Callers must hold CMyHub's lock.
//
static VOID SharedRingInitialize(__in PHVCP_SHARED_RING pRing)
{
    pRing->Size = HVCP_SHARED_RING_SIZE;
    pRing->Head = 0;
    pRing->Tail = 0;
    pRing->Reserved = 0;
    ZeroMemory(pRing->Data, sizeof(pRing->Data));
}

static ULONG SharedRingUsed(__in PHVCP_SHARED_RING pRing)
{
    if (pRing->Size != HVCP_SHARED_RING_SIZE)
    {
        return 0;
    }

    if (pRing->Tail >= pRing->Head)
    {
        return pRing->Tail - pRing->Head;
    }

    return pRing->Size - pRing->Head + pRing->Tail;
}

static ULONG SharedRingWrite(__in PHVCP_SHARED_RING pRing,
                             __in_bcount(Length) const BYTE *pData,
                             __in SIZE_T Length)
{
    ULONG used;
    ULONG space;
    ULONG requested;
    ULONG copied = 0;
    ULONG chunk;

    if ((pRing->Size != HVCP_SHARED_RING_SIZE) || (Length == 0) || (pData == NULL))
    {
        return 0;
    }

    used = SharedRingUsed(pRing);

    if (used >= (pRing->Size - 1))
    {
        return 0;
    }

    //
    // Leave one byte unused to distinguish empty from full, as in CRingBuffer.
    //
    space = (pRing->Size - 1) - used;
    requested = (Length > (SIZE_T)space) ? space : (ULONG)Length;

    while (copied < requested)
    {
        chunk = requested - copied;

        if (chunk > (pRing->Size - pRing->Tail))
        {
            chunk = pRing->Size - pRing->Tail;
        }

        CopyMemory(&pRing->Data[pRing->Tail], pData + copied, chunk);
        pRing->Tail += chunk;
        copied += chunk;

        if (pRing->Tail == pRing->Size)
        {
            pRing->Tail = 0;
        }
    }

    return copied;
}

static VOID SharedRingRead(__in PHVCP_SHARED_RING pRing,
                           __out_bcount(Requested) BYTE *pData,
                           __in ULONG Requested,
                           __out PULONG pCopied)
{
    ULONG available;
    ULONG toCopy;
    ULONG copied = 0;
    ULONG chunk;

    *pCopied = 0;

    if ((pRing->Size != HVCP_SHARED_RING_SIZE) || (Requested == 0) || (pData == NULL))
    {
        return;
    }

    available = SharedRingUsed(pRing);
    toCopy = (Requested > available) ? available : Requested;

    while (copied < toCopy)
    {
        chunk = toCopy - copied;

        if (chunk > (pRing->Size - pRing->Head))
        {
            chunk = pRing->Size - pRing->Head;
        }

        CopyMemory(pData + copied, &pRing->Data[pRing->Head], chunk);
        pRing->Head += chunk;
        copied += chunk;

        if (pRing->Head == pRing->Size)
        {
            pRing->Head = 0;
        }
    }

    *pCopied = copied;
}


VOID CMyHub::ProcessAttach(VOID)
{
    InitializeCriticalSection(&g_HubInitLock);
    g_pHub = NULL;
}

VOID CMyHub::ProcessDetach(VOID)
{
    //
    // DllMain runs under the loader lock. On a normal driver unload every
    // device has already gone through OnCleanup -> StopWorker -> Unregister,
    // so no port/member is published. On an abnormal detach a worker thread
    // may still be running; deleting CMyHub, unmapping the view or closing
    // named-object handles here would risk use-after-free and must not wait
    // for a mutex/thread inside DllMain.
    //
    // An unregister/free operation is intentionally deferred to process
    // teardown (the OS closes all handles and reclaims the mapping/hub memory).
    // Normal device cleanup remains responsible for stopping workers and
    // removing ports/members from the shared table.
    //
}

CMyHub * CMyHub::Instance(VOID)
{
    CMyHub *pHub = g_pHub;

    if (pHub == NULL)
    {
        EnterCriticalSection(&g_HubInitLock);

        if (g_pHub == NULL)
        {
            CMyHub *pNew = new CMyHub();

            if (pNew != NULL)
            {
                pNew->InitializeShared();
            }

            g_pHub = pNew;
        }

        pHub = g_pHub;
        LeaveCriticalSection(&g_HubInitLock);
    }

    return pHub;
}

CMyHub::CMyHub(VOID)
{
    m_hMutex = NULL;
    m_hMapping = NULL;
    m_pShared = NULL;
    m_bSharedReady = FALSE;
    m_pSD = NULL;

    InitializeCriticalSection(&m_LocalLock);
    HubListInitialize(&m_MemberList);
}

CMyHub::~CMyHub(VOID)
{
    if (m_pShared != NULL)
    {
        UnmapViewOfFile(m_pShared);
        m_pShared = NULL;
    }

    if (m_hMapping != NULL)
    {
        ::CloseHandle(m_hMapping);
        m_hMapping = NULL;
    }

    if (m_hMutex != NULL)
    {
        ::CloseHandle(m_hMutex);
        m_hMutex = NULL;
    }

    if (m_pSD != NULL)
    {
        LocalFree(m_pSD);
        m_pSD = NULL;
    }

    DeleteCriticalSection(&m_LocalLock);
}

HRESULT CMyHub::InitializeShared(VOID)
{
    HRESULT hr = S_OK;
    SECURITY_ATTRIBUTES sa;
    SECURITY_ATTRIBUTES *pSA = NULL;
    DWORD wait = WAIT_FAILED;
    DWORD mappingError = 0;
    BOOL bMutexAcquired = FALSE;
    BOOL bInitialized = FALSE;

    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(HVCP_SHARED_OBJECT_SDDL,
            SDDL_REVISION_1,
            &m_pSD,
            NULL) != FALSE)
    {
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = m_pSD;
        sa.bInheritHandle = FALSE;
        pSA = &sa;
    }
    else
    {
        //
        // Fall back to the default DACL. WUDFHost instances of this driver
        // normally run under the same service account, so this is sufficient.
        //
        m_pSD = NULL;
    }

    m_hMutex = CreateMutexW(pSA, FALSE, HVCP_SHARED_MUTEX_NAME);

    if (m_hMutex == NULL)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto Exit;
    }

    wait = WaitForSingleObject(m_hMutex, INFINITE);

    if ((wait != WAIT_OBJECT_0) && (wait != WAIT_ABANDONED))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto Exit;
    }

    bMutexAcquired = TRUE;

    m_hMapping = CreateFileMappingW(INVALID_HANDLE_VALUE,
                                    pSA,
                                    PAGE_READWRITE,
                                    0,
                                    sizeof(HVCP_SHARED_STATE),
                                    HVCP_SHARED_MAPPING_NAME);
    mappingError = GetLastError();

    if (m_hMapping == NULL)
    {
        hr = HRESULT_FROM_WIN32(mappingError);
        goto Exit;
    }

    m_pShared = (PHVCP_SHARED_STATE)MapViewOfFile(m_hMapping,
                FILE_MAP_ALL_ACCESS,
                0,
                0,
                sizeof(HVCP_SHARED_STATE));

    if (m_pShared == NULL)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto Exit;
    }

    if (m_pShared->Initialized == 0)
    {
        //
        // New mapping, or a creator died between mapping creation and
        // initialization. Refuse to overwrite a live state with a foreign
        // format (impossible under our ACL, but keep the check cheap).
        //
        if ((m_pShared->Magic != 0) && (m_pShared->Magic != HVCP_SHARED_STATE_MAGIC))
        {
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            goto Exit;
        }

        if ((m_pShared->Version != 0) && (m_pShared->Version != HVCP_SHARED_STATE_VERSION))
        {
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            goto Exit;
        }

        ZeroMemory(m_pShared, sizeof(HVCP_SHARED_STATE));

        m_pShared->Magic = HVCP_SHARED_STATE_MAGIC;
        m_pShared->Version = HVCP_SHARED_STATE_VERSION;
        m_pShared->Size = sizeof(HVCP_SHARED_STATE);
        m_pShared->NextPortGeneration = 1;
        m_pShared->NextMemberGeneration = 1;
        m_pShared->Initialized = 1;
        bInitialized = TRUE;
    }
    else if ((m_pShared->Magic != HVCP_SHARED_STATE_MAGIC) ||
             (m_pShared->Version != HVCP_SHARED_STATE_VERSION) ||
             (m_pShared->Size != sizeof(HVCP_SHARED_STATE)))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        goto Exit;
    }
    else
    {
        bInitialized = TRUE;
    }

    UNREFERENCED_PARAMETER(mappingError);
    UNREFERENCED_PARAMETER(bInitialized);

    m_bSharedReady = TRUE;

Exit:

    if (bMutexAcquired != FALSE)
    {
        ReleaseMutex(m_hMutex);
    }

    if (FAILED(hr))
    {
        if (m_pShared != NULL)
        {
            UnmapViewOfFile(m_pShared);
            m_pShared = NULL;
        }

        if (m_hMapping != NULL)
        {
            ::CloseHandle(m_hMapping);
            m_hMapping = NULL;
        }

        if (m_hMutex != NULL)
        {
            ::CloseHandle(m_hMutex);
            m_hMutex = NULL;
        }

        if (m_pSD != NULL)
        {
            LocalFree(m_pSD);
            m_pSD = NULL;
        }

        m_bSharedReady = FALSE;
    }

    return hr;
}

BOOL CMyHub::FindFreePortSlotLocked(__out PULONG pSlot)
{
    ULONG i;

    for (i = 0; i < HVCP_SHARED_MAX_PORTS; i++)
    {
        if (m_pShared->Ports[i].InUse == 0)
        {
            *pSlot = i;
            return TRUE;
        }
    }

    return FALSE;
}

BOOL CMyHub::FindFreeMemberSlotLocked(__out PULONG pSlot)
{
    ULONG i;

    for (i = 0; i < HVCP_SHARED_MAX_MEMBERS; i++)
    {
        if (m_pShared->Members[i].InUse == 0)
        {
            *pSlot = i;
            return TRUE;
        }
    }

    return FALSE;
}

BOOL CMyHub::IsOwnPortCurrentLocked(__in CMyDevice *pDevice)
{
    PHVCP_SHARED_PORT pPort;

    if ((m_bSharedReady == FALSE) || (pDevice == NULL) ||
            (pDevice->m_RegisteredInHub == FALSE) ||
            (pDevice->m_PortSlot >= HVCP_SHARED_MAX_PORTS))
    {
        return FALSE;
    }

    pPort = &m_pShared->Ports[pDevice->m_PortSlot];

    return ((pPort->InUse != 0) &&
            (pPort->Generation == pDevice->m_PortGeneration) &&
            (pPort->OwnerProcessId == GetCurrentProcessId()) &&
            (pPort->EventName[0] != 0)) ? TRUE : FALSE;
}

PHVCP_SHARED_PORT CMyHub::GetOwnPortLocked(__in CMyDevice *pDevice)
{
    if (IsOwnPortCurrentLocked(pDevice) == FALSE)
    {
        return NULL;
    }

    return &m_pShared->Ports[pDevice->m_PortSlot];
}

VOID CMyHub::ClearSharedMemberLocked(__in ULONG MemberSlot)
{
    if ((m_bSharedReady != FALSE) && (MemberSlot < HVCP_SHARED_MAX_MEMBERS))
    {
        ZeroMemory(&m_pShared->Members[MemberSlot], sizeof(HVCP_SHARED_MEMBER));
    }
}

VOID CMyHub::ClearSharedPortLocked(__in ULONG PortSlot)
{
    ULONG i;

    if ((m_bSharedReady == FALSE) || (PortSlot >= HVCP_SHARED_MAX_PORTS))
    {
        return;
    }

    //
    // Members first, port last. If the process dies in between, the port is
    // still marked in-use and the reaper clears both.
    //
    for (i = 0; i < HVCP_SHARED_MAX_MEMBERS; i++)
    {
        if ((m_pShared->Members[i].InUse != 0) &&
                (m_pShared->Members[i].PortSlot == PortSlot))
        {
            ZeroMemory(&m_pShared->Members[i], sizeof(HVCP_SHARED_MEMBER));
        }
    }

    ZeroMemory(&m_pShared->Ports[PortSlot], sizeof(HVCP_SHARED_PORT));
}

VOID CMyHub::ReapDeadPortsLocked(VOID)
{
    ULONG i;

    if (m_bSharedReady == FALSE)
    {
        return;
    }

    for (i = 0; i < HVCP_SHARED_MAX_PORTS; i++)
    {
        PHVCP_SHARED_PORT pPort = &m_pShared->Ports[i];

        if (pPort->InUse == 0)
        {
            continue;
        }

        if (pPort->EventName[0] != 0)
        {
            HANDLE hEvent = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE,
                                       FALSE,
                                       pPort->EventName);

            if (hEvent != NULL)
            {
                //
                // The owning host still holds a handle to this event: alive.
                //
                ::CloseHandle(hEvent);
                continue;
            }

            if ((GetLastError() != ERROR_FILE_NOT_FOUND) &&
                    (GetLastError() != ERROR_INVALID_NAME))
            {
                //
                // Access denied/other transient failure: do not delete a
                // possibly live port.
                //
                continue;
            }
        }

        //
        // Event object is gone (owning process exited, or port was never fully
        // published). Safe to reclaim the slot.
        //
        ClearSharedPortLocked(i);
    }

    //
    // Clear orphan members left by a crash between slot allocation and port
    // publication, or by a partial removal.
    //
    for (i = 0; i < HVCP_SHARED_MAX_MEMBERS; i++)
    {
        PHVCP_SHARED_MEMBER pMember = &m_pShared->Members[i];

        if (pMember->InUse == 0)
        {
            continue;
        }

        if ((pMember->PortSlot >= HVCP_SHARED_MAX_PORTS) ||
                (m_pShared->Ports[pMember->PortSlot].InUse == 0))
        {
            ZeroMemory(pMember, sizeof(HVCP_SHARED_MEMBER));
        }
    }
}

HRESULT CMyHub::MakePortEvent(__in ULONG PortSlot,
                              __in ULONGLONG Generation,
                              __out HANDLE *ppEvent,
                              __out WCHAR *pName)
{
    HRESULT hr = S_OK;
    SECURITY_ATTRIBUTES sa;
    SECURITY_ATTRIBUTES *pSA = NULL;
    HANDLE hEvent = NULL;

    *ppEvent = NULL;

    if (m_pSD != NULL)
    {
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = m_pSD;
        sa.bInheritHandle = FALSE;
        pSA = &sa;
    }

    hr = StringCchPrintfW(pName,
                          HVCP_SHARED_EVENT_NAME_CCH,
                          L"HVCP_v3_Port_%lu_%08lX%08lX",
                          PortSlot,
                          (ULONG)(Generation >> 32),
                          (ULONG)Generation);

    if (FAILED(hr))
    {
        return hr;
    }

    hEvent = CreateEventW(pSA, FALSE, FALSE, pName);

    if (hEvent == NULL)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        return hr;
    }

    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        ::CloseHandle(hEvent);
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }

    *ppEvent = hEvent;

    return S_OK;
}

HRESULT CMyHub::RegisterDevice(__in CMyDevice *pDevice)
{
    HRESULT hr = S_OK;
    HANDLE hEvent = NULL;
    WCHAR name[HVCP_SHARED_EVENT_NAME_CCH];
    ULONG slot = 0;
    ULONG attempt = 0;
    ULONGLONG generation = 0;

    if ((pDevice == NULL) || (m_bSharedReady == FALSE))
    {
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);
    }

    Lock();
    ReapDeadPortsLocked();

    if (IsDeviceRegisteredLocked(pDevice) != FALSE)
    {
        Unlock();
        return S_OK;
    }

    if (FindFreePortSlotLocked(&slot) == FALSE)
    {
        hr = HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES);
    }
    else
    {
        //
        // Generation is unique for the lifetime of the mapping and is part of
        // the event name, so a slot reused later cannot collide with a stale
        // event object.
        //
        for (attempt = 0; attempt < 8; attempt++)
        {
            generation = m_pShared->NextPortGeneration;
            m_pShared->NextPortGeneration = generation + 1;

            hr = MakePortEvent(slot, generation, &hEvent, name);

            if (SUCCEEDED(hr))
            {
                break;
            }

            if (hr != HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))
            {
                break;
            }
        }

        if (SUCCEEDED(hr) && (hEvent != NULL))
        {
            PHVCP_SHARED_PORT pPort = &m_pShared->Ports[slot];

            ZeroMemory(pPort, sizeof(HVCP_SHARED_PORT));
            pPort->OwnerProcessId = GetCurrentProcessId();
            pPort->Group = pDevice->GetGroup();
            pPort->Generation = generation;
            StringCchCopyW(pPort->EventName, HVCP_SHARED_EVENT_NAME_CCH, name);
            pPort->InUse = 1;

            pDevice->m_PortSlot = slot;
            pDevice->m_PortGeneration = generation;
            pDevice->m_hPortEvent = hEvent;
            pDevice->m_RegisteredInHub = TRUE;
            hEvent = NULL;
        }
        else if (SUCCEEDED(hr))
        {
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
    }

    Unlock();

    if (hEvent != NULL)
    {
        ::CloseHandle(hEvent);
    }

    return hr;
}

VOID CMyHub::UnregisterDevice(__in CMyDevice *pDevice)
{
    LIST_ENTRY removedMembers;
    PLIST_ENTRY pEntry;
    HANDLE hPortEvent = NULL;
    BOOL bRegistered = FALSE;

    if (pDevice == NULL)
    {
        return;
    }

    HubListInitialize(&removedMembers);

    Lock();

    if (m_bSharedReady != FALSE)
    {
        if (IsOwnPortCurrentLocked(pDevice) != FALSE)
        {
            ClearSharedPortLocked(pDevice->m_PortSlot);
            bRegistered = TRUE;
        }
        //
        // If the port entry is no longer current (already reclaimed by the
        // reaper), do not touch that slot: it may have been reused by another
        // live host. Local members are still removed below.
        //
    }

    if (pDevice->m_RegisteredInHub != FALSE)
    {
        bRegistered = TRUE;
    }

    //
    // Remove every local member of this device. Shared member slots were
    // cleared above (or do not exist when shared state is unavailable).
    //
    pEntry = m_MemberList.Flink;

    while (pEntry != &m_MemberList)
    {
        CMyQueueHandle *pMember = CONTAINING_RECORD(pEntry, CMyQueueHandle, m_ListEntry);

        pEntry = pEntry->Flink;

        if (pMember->m_Device == pDevice)
        {
            HubListRemove(&pMember->m_ListEntry);
            pMember->m_Removed = TRUE;
            pMember->m_OpenCount = 0;
            HubListInsertTail(&removedMembers, &pMember->m_ListEntry);
        }
    }

    pDevice->m_RegisteredInHub = FALSE;
    pDevice->m_PortSlot = 0;
    pDevice->m_PortGeneration = 0;
    hPortEvent = pDevice->m_hPortEvent;
    pDevice->m_hPortEvent = NULL;

    Unlock();

    if (bRegistered != FALSE)
    {
        UNREFERENCED_PARAMETER(bRegistered);
    }

    while (!HubListIsEmpty(&removedMembers))
    {
        PLIST_ENTRY pRemoved = HubListRemoveHead(&removedMembers);
        CMyQueueHandle *pMember = CONTAINING_RECORD(pRemoved, CMyQueueHandle, m_ListEntry);

        HubPurgeMemberQueues(pMember);
        pMember->Release();
    }

    if (hPortEvent != NULL)
    {
        ::CloseHandle(hPortEvent);
    }
}

CMyQueueHandle * CMyHub::FindMemberLocked(__in CMyDevice *pDevice,__in ULONG ProcessId)
{
    PLIST_ENTRY pEntry = m_MemberList.Flink;

    while (pEntry != &m_MemberList)
    {
        CMyQueueHandle *pMember = CONTAINING_RECORD(pEntry, CMyQueueHandle, m_ListEntry);

        pEntry = pEntry->Flink;

        if ((pMember->m_Removed == FALSE) &&
                (pMember->m_Device == pDevice) &&
                (pMember->m_ProcessId == ProcessId))
        {
            return pMember;
        }
    }

    return NULL;
}

ULONG CMyHub::CountOpenHandlesLocked(__in CMyDevice *pDevice)
{
    ULONG count = 0;
    PLIST_ENTRY pEntry = m_MemberList.Flink;

    while (pEntry != &m_MemberList)
    {
        CMyQueueHandle *pMember = CONTAINING_RECORD(pEntry, CMyQueueHandle, m_ListEntry);

        pEntry = pEntry->Flink;

        if (pMember->m_Device == pDevice)
        {
            count += pMember->m_OpenCount;
        }
    }

    return count;
}

PHVCP_SHARED_MEMBER CMyHub::GetSharedMemberLocked(__in CMyQueueHandle *pMember)
{
    PHVCP_SHARED_MEMBER pSharedMember = NULL;

    if ((m_bSharedReady == FALSE) || (pMember == NULL) || (pMember->m_Removed != FALSE))
    {
        return NULL;
    }

    if (IsOwnPortCurrentLocked(pMember->m_Device) == FALSE)
    {
        return NULL;
    }

    if (pMember->m_SharedSlot >= HVCP_SHARED_MAX_MEMBERS)
    {
        return NULL;
    }

    pSharedMember = &m_pShared->Members[pMember->m_SharedSlot];

    if ((pSharedMember->InUse == 0) ||
            (pSharedMember->Generation != pMember->m_SharedGeneration) ||
            (pSharedMember->PortSlot != pMember->m_Device->m_PortSlot))
    {
        return NULL;
    }

    return pSharedMember;
}

HRESULT CMyHub::OpenHandle(__in CMyDevice *pDevice,__in ULONG ProcessId,__out CMyQueueHandle **ppMember)
{
    HRESULT hr = S_OK;
    CMyQueueHandle *pMember = NULL;
    CMyQueueHandle *pFailedMember = NULL;
    IWDFIoQueue *pReadQueue = NULL;
    IWDFIoQueue *pWaitQueue = NULL;
    ULONG sharedSlot = 0;
    ULONGLONG generation = 0;
    PHVCP_SHARED_MEMBER pSharedMember = NULL;

    if (ppMember == NULL)
    {
        return E_POINTER;
    }

    *ppMember = NULL;

    Lock();

    if ((m_bSharedReady == FALSE) || (IsOwnPortCurrentLocked(pDevice) == FALSE))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    ReapDeadPortsLocked();

    //
    // In exclusive mode any existing open handle (including one of the same
    // process) blocks a new open. All handles of this port are in this host.
    //
    if ((pDevice->IsMultipleOpen() == FALSE) &&
            (CountOpenHandlesLocked(pDevice) > 0))
    {
        hr = HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION);
        goto Exit;
    }

    pMember = FindMemberLocked(pDevice, ProcessId);

    if (pMember != NULL)
    {
        //
        // A process may hold only one open instance of the same virtual serial
        // port. This applies even when multiple-process opening is enabled.
        //
        hr = HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION);
        goto Exit;
    }

    if (FindFreeMemberSlotLocked(&sharedSlot) == FALSE)
    {
        hr = HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    if (pDevice->GetFxDevice() == NULL)
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    hr = pDevice->GetFxDevice()->CreateIoQueue(NULL,
            FALSE,
            WdfIoQueueDispatchManual,
            TRUE,
            FALSE,
            &pReadQueue);

    if (FAILED(hr))
    {
        pReadQueue = NULL;
        goto Exit;
    }

    hr = pDevice->GetFxDevice()->CreateIoQueue(NULL,
            FALSE,
            WdfIoQueueDispatchManual,
            TRUE,
            FALSE,
            &pWaitQueue);

    if (FAILED(hr))
    {
        pWaitQueue = NULL;
        goto Exit;
    }

    pMember = new CMyQueueHandle(pDevice, ProcessId, pReadQueue, pWaitQueue);

    if (pMember == NULL)
    {
        hr = E_OUTOFMEMORY;
        goto Exit;
    }

    //
    // The read and wait queue references are now owned by pMember.
    //
    pReadQueue = NULL;
    pWaitQueue = NULL;

    hr = pMember->Initialize();

    if (FAILED(hr))
    {
        pFailedMember = pMember;
        pMember = NULL;
        goto Exit;
    }

    generation = m_pShared->NextMemberGeneration;
    m_pShared->NextMemberGeneration = generation + 1;

    pSharedMember = &m_pShared->Members[sharedSlot];
    ZeroMemory(pSharedMember, sizeof(HVCP_SHARED_MEMBER));
    pSharedMember->PortSlot = pDevice->m_PortSlot;
    pSharedMember->ProcessId = ProcessId;
    pSharedMember->Generation = generation;
    SharedRingInitialize(&pSharedMember->Ring);
    pSharedMember->InUse = 1;

    pMember->m_SharedSlot = sharedSlot;
    pMember->m_SharedGeneration = generation;
    pMember->m_OpenCount = 1;
    HubListInsertTail(&m_MemberList, &pMember->m_ListEntry);

    //
    // The member list keeps the creation reference; the caller gets another one.
    //
    pMember->AddRef();
    *ppMember = pMember;

Exit:

    Unlock();

    if (pFailedMember != NULL)
    {
        pFailedMember->Release();
        pFailedMember = NULL;
    }

    if (pReadQueue != NULL)
    {
        pReadQueue->Release();
    }

    if (pWaitQueue != NULL)
    {
        pWaitQueue->Release();
    }

    return hr;
}

VOID CMyHub::CloseHandle(__in CMyDevice *pDevice,__in ULONG ProcessId)
{
    CMyQueueHandle *pMember = NULL;
    BOOL bRemove = FALSE;

    Lock();

    pMember = FindMemberLocked(pDevice, ProcessId);

    if ((pMember != NULL) && (pMember->m_OpenCount > 0))
    {
        pMember->m_OpenCount--;

        if (pMember->m_OpenCount == 0)
        {
            if ((m_bSharedReady != FALSE) &&
                    (pMember->m_SharedSlot < HVCP_SHARED_MAX_MEMBERS) &&
                    (m_pShared->Members[pMember->m_SharedSlot].Generation == pMember->m_SharedGeneration))
            {
                ClearSharedMemberLocked(pMember->m_SharedSlot);
            }

            HubListRemove(&pMember->m_ListEntry);
            pMember->m_Removed = TRUE;
            bRemove = TRUE;
        }
    }

    Unlock();

    if (bRemove != FALSE)
    {
        //
        // Cancel queued wait/read requests outside the hub lock, then release
        // the member-list ref; in-flight refs keep the object alive.
        //
        HubPurgeMemberQueues(pMember);
        pMember->Release();
    }
}

CMyQueueHandle * CMyHub::FindMember(__in CMyDevice *pDevice,__in ULONG ProcessId)
{
    CMyQueueHandle *pMember = NULL;

    Lock();

    pMember = FindMemberLocked(pDevice, ProcessId);

    if (pMember != NULL)
    {
        pMember->AddRef();
    }

    Unlock();

    return pMember;
}

HRESULT CMyHub::RouteWrite(__in CMyQueueHandle *pSender,__in_bcount(Length) const PBYTE pData,__in SIZE_T Length)
{
    HRESULT hr = S_OK;
    PHVCP_SHARED_PORT pSenderPort = NULL;
    PHVCP_SHARED_MEMBER pSenderShared = NULL;
    ULONG group = 0;
    ULONG notifiedSlots[HVCP_SHARED_MAX_PORTS];
    HANDLE notifiedEvents[HVCP_SHARED_MAX_PORTS];
    ULONG notifiedCount = 0;
    ULONG i;
    ULONG j;
    PHVCP_SHARED_MEMBER pSharedMember;
    PHVCP_SHARED_PORT pPort;
    BOOL bAlreadyNotified;

    if (pSender == NULL)
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }

    Lock();

    ReapDeadPortsLocked();

    if ((m_bSharedReady == FALSE) || (pSender->m_Removed != FALSE))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    pSenderPort = GetOwnPortLocked(pSender->m_Device);
    pSenderShared = GetSharedMemberLocked(pSender);

    if ((pSenderPort == NULL) || (pSenderShared == NULL))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    if ((Length > 0) && (pData == NULL))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        goto Exit;
    }

    if (Length == 0)
    {
        goto Exit;
    }

    group = pSenderPort->Group;

    for (i = 0; i < HVCP_SHARED_MAX_PORTS; i++)
    {
        notifiedEvents[i] = NULL;
    }

    for (i = 0; i < HVCP_SHARED_MAX_MEMBERS; i++)
    {
        pSharedMember = &m_pShared->Members[i];

        if (pSharedMember->InUse == 0)
        {
            continue;
        }

        //
        // The sending member itself is excluded (all handles of that process
        // on this serial port share this member).
        //
        if ((i == pSender->m_SharedSlot) &&
                (pSharedMember->Generation == pSender->m_SharedGeneration))
        {
            continue;
        }

        if (pSharedMember->PortSlot >= HVCP_SHARED_MAX_PORTS)
        {
            continue;
        }

        pPort = &m_pShared->Ports[pSharedMember->PortSlot];

        if (pPort->InUse == 0)
        {
            continue;
        }

        if (group == 0)
        {
            //
            // Default public group: only within the same serial port instance.
            //
            if (pSharedMember->PortSlot != pSender->m_Device->m_PortSlot)
            {
                continue;
            }
        }
        else
        {
            //
            // Non-default group: all serial ports whose current group matches.
            //
            if (pPort->Group != group)
            {
                continue;
            }
        }

        //
        // Append this write to the recipient's shared ring. CRingBuffer-style
        // policy: overflow for this recipient is dropped, other recipients are
        // unaffected.
        //
        SharedRingWrite(&pSharedMember->Ring, pData, Length);

        //
        // Remember the recipient port so its worker wakes once for this write.
        //
        bAlreadyNotified = FALSE;

        for (j = 0; j < notifiedCount; j++)
        {
            if (notifiedSlots[j] == pSharedMember->PortSlot)
            {
                bAlreadyNotified = TRUE;
                break;
            }
        }

        if (bAlreadyNotified == FALSE)
        {
            notifiedSlots[notifiedCount] = pSharedMember->PortSlot;
            notifiedEvents[notifiedCount] = OpenEventW(EVENT_MODIFY_STATE,
                    FALSE,
                    pPort->EventName);
            notifiedCount++;
        }
    }

Exit:

    Unlock();

    if (SUCCEEDED(hr))
    {
        for (i = 0; i < notifiedCount; i++)
        {
            if (notifiedEvents[i] != NULL)
            {
                SetEvent(notifiedEvents[i]);
            }
        }
    }

    for (i = 0; i < notifiedCount; i++)
    {
        if (notifiedEvents[i] != NULL)
        {
            ::CloseHandle(notifiedEvents[i]);
        }
    }

    return hr;
}

VOID CMyHub::QueueRead(__in CMyQueueHandle *pMember,__in IWDFIoRequest *pRequest)
{
    HRESULT hr = S_OK;
    HANDLE hPortEvent = NULL;

    if (pRequest == NULL)
    {
        return;
    }

    Lock();

    if ((pMember == NULL) || (pMember->m_Removed != FALSE) ||
            (GetSharedMemberLocked(pMember) == NULL))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }
    else
    {
        hr = pRequest->ForwardToIoQueue(pMember->m_FxReadQueue);

        if (SUCCEEDED(hr))
        {
            hPortEvent = pMember->m_Device->m_hPortEvent;

            //
            // Signal while holding the lock so device cleanup cannot close the
            // event handle underneath this call.
            //
            if (hPortEvent != NULL)
            {
                SetEvent(hPortEvent);
            }
        }
    }

    Unlock();

    if (FAILED(hr))
    {
        pRequest->Complete(hr);
    }
}

VOID CMyHub::DeliverForDevice(__in CMyDevice *pDevice)
{
    CMyQueueHandle *pMembers[HVCP_SHARED_MAX_MEMBERS];
    ULONG memberCount = 0;
    ULONG i;
    PLIST_ENTRY pEntry;

    if (pDevice == NULL)
    {
        return;
    }

    Lock();

    pEntry = m_MemberList.Flink;

    while (pEntry != &m_MemberList)
    {
        CMyQueueHandle *pMember = CONTAINING_RECORD(pEntry, CMyQueueHandle, m_ListEntry);

        pEntry = pEntry->Flink;

        if ((pMember->m_Device == pDevice) &&
                (pMember->m_Removed == FALSE) &&
                (pMember->m_OpenCount > 0) &&
                (memberCount < HVCP_SHARED_MAX_MEMBERS))
        {
            pMember->AddRef();
            pMembers[memberCount] = pMember;
            memberCount++;
        }
    }

    Unlock();

    //
    // The snapshot holds AddRef references. Outside the hub lock, process each
    // member with DeliverForHandle, which uses its own short lock/unlock per
    // request and completes the request after releasing that lock.
    //
    for (i = 0; i < memberCount; i++)
    {
        if ((pDevice->m_hStopEvent != NULL) &&
                (WaitForSingleObject(pDevice->m_hStopEvent, 0) == WAIT_OBJECT_0))
        {
            break;
        }

        DeliverForHandle(pMembers[i]);
    }

    for (i = 0; i < memberCount; i++)
    {
        pMembers[i]->Release();
    }
}

VOID CMyHub::DeliverForHandle(__in CMyQueueHandle *pMember)
{
    if (pMember == NULL)
    {
        return;
    }

    for (;;)
    {
        IWDFIoRequest *pWaitRequest = NULL;
        IWDFIoRequest *pReadRequest = NULL;
        IWDFMemory *pMemory = NULL;
        PHVCP_SHARED_MEMBER pSharedMember = NULL;
        ULONG availableData = 0;
        ULONG waitEvents = 0;
        SIZE_T requestSize = 0;
        ULONG bytesRead = 0;
        HRESULT hr = S_OK;
        HRESULT hrQueue = S_OK;
        PBYTE pBuffer = NULL;

        //
        // A stop requested while draining must take effect after at most the
        // current request. The worker also checks its stop event before
        // waiting again; this check bounds a large backlog.
        //
        if ((pMember->m_Device != NULL) &&
                (pMember->m_Device->m_hStopEvent != NULL) &&
                (WaitForSingleObject(pMember->m_Device->m_hStopEvent, 0) == WAIT_OBJECT_0))
        {
            break;
        }

        Lock();

        if (pMember->m_Removed != FALSE)
        {
            Unlock();
            break;
        }

        pSharedMember = GetSharedMemberLocked(pMember);

        if (pSharedMember == NULL)
        {
            Unlock();
            break;
        }

        availableData = SharedRingUsed(&pSharedMember->Ring);

        //
        // Record RXCHAR before delivering reads so the event is not lost if
        // the data is consumed in the same pass.
        //
        if ((availableData > 0) &&
                ((pMember->m_WaitMask & SERIAL_EV_RXCHAR) != 0))
        {
            pMember->m_HistoryMask |= SERIAL_EV_RXCHAR;
        }

        waitEvents = pMember->m_HistoryMask & pMember->m_WaitMask;

        if (waitEvents != 0)
        {
            hrQueue = pMember->m_FxWaitQueue->RetrieveNextRequest(&pWaitRequest);

            if (FAILED(hrQueue) || (pWaitRequest == NULL))
            {
                if (pWaitRequest != NULL)
                {
                    Unlock();
                    pWaitRequest->Release();
                    pWaitRequest = NULL;
                    continue;
                }
            }
            else
            {
                pMember->m_HistoryMask = 0;
            }
        }

        if (pWaitRequest != NULL)
        {
            Unlock();
            CompleteWaitRequest(pWaitRequest, waitEvents);
            continue;
        }

        if (availableData == 0)
        {
            Unlock();
            break;
        }

        hrQueue = pMember->m_FxReadQueue->RetrieveNextRequest(&pReadRequest);

        if (FAILED(hrQueue) || (pReadRequest == NULL))
        {
            Unlock();

            if (pReadRequest != NULL)
            {
                pReadRequest->Release();
            }

            break;
        }

        pReadRequest->GetReadParameters(&requestSize, NULL, NULL);

        if (requestSize == 0)
        {
            Unlock();
            pReadRequest->CompleteWithInformation(S_OK, 0);
            pReadRequest->Release();
            continue;
        }

        pReadRequest->GetOutputMemory(&pMemory);

        if (pMemory == NULL)
        {
            Unlock();
            pReadRequest->CompleteWithInformation(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), 0);
            pReadRequest->Release();
            continue;
        }

        if (requestSize > (SIZE_T)availableData)
        {
            requestSize = (SIZE_T)availableData;
        }

        pBuffer = (PBYTE)pMemory->GetDataBuffer(NULL);

        if (pBuffer == NULL)
        {
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
        else
        {
            SharedRingRead(&pSharedMember->Ring, pBuffer, (ULONG)requestSize, &bytesRead);

            if (SharedRingUsed(&pSharedMember->Ring) == 0)
            {
                pMember->m_HistoryMask &= ~SERIAL_EV_RXCHAR;
            }
        }

        Unlock();

        pMemory->Release();
        pReadRequest->CompleteWithInformation(hr, (SIZE_T)bytesRead);
        pReadRequest->Release();
    }
}

VOID CMyHub::CompleteWaitRequest(__in IWDFIoRequest *pRequest,__in ULONG Events)
{
    IWDFMemory *pMemory = NULL;
    HRESULT hr = S_OK;

    if (pRequest == NULL)
    {
        return;
    }

    pRequest->GetOutputMemory(&pMemory);

    if (pMemory == NULL)
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    else
    {
        hr = pMemory->CopyFromBuffer(0,
                                     (void *) &Events,
                                     sizeof(ULONG));
        pMemory->Release();
        pMemory = NULL;
    }

    if (SUCCEEDED(hr))
    {
        pRequest->CompleteWithInformation(S_OK, sizeof(ULONG));
    }
    else
    {
        pRequest->CompleteWithInformation(hr, 0);
    }

    pRequest->Release();
}

HRESULT CMyHub::QueueWaitRequest(__in CMyQueueHandle *pMember,
                                 __in IWDFIoRequest *pRequest,
                                 __out PULONG pEvents,
                                 __out PBOOL pPending)
{
    HRESULT hr = S_OK;
    PHVCP_SHARED_MEMBER pSharedMember = NULL;
    ULONG queueCount = 0;
    ULONG driverCount = 0;
    ULONG events = 0;

    if (pEvents == NULL)
    {
        return E_POINTER;
    }

    if (pPending == NULL)
    {
        return E_POINTER;
    }

    *pEvents = 0;
    *pPending = FALSE;

    if ((pMember == NULL) || (pRequest == NULL))
    {
        return E_POINTER;
    }

    Lock();

    pSharedMember = GetSharedMemberLocked(pMember);

    if ((pMember->m_Removed != FALSE) || (pSharedMember == NULL) ||
            (pMember->m_FxWaitQueue == NULL))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }
    else if (pMember->m_WaitMask == 0)
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    }
    else
    {
        pMember->m_FxWaitQueue->GetState(&queueCount, &driverCount);

        if ((queueCount != 0) || (driverCount != 0))
        {
            //
            // Only one pending WaitCommEvent per member, matching serial.sys.
            //
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
        }
        else
        {
            events = pMember->m_HistoryMask & pMember->m_WaitMask;

            if (((pMember->m_WaitMask & SERIAL_EV_RXCHAR) != 0) &&
                    (SharedRingUsed(&pSharedMember->Ring) > 0))
            {
                //
                // Data is already queued: include RXCHAR with any history.
                //
                events |= SERIAL_EV_RXCHAR;
            }

            if (events != 0)
            {
                pMember->m_HistoryMask = 0;
                *pEvents = events;
                *pPending = FALSE;
            }
            else
            {
                hr = pRequest->ForwardToIoQueue(pMember->m_FxWaitQueue);

                if (SUCCEEDED(hr))
                {
                    *pPending = TRUE;
                }
            }
        }
    }

    Unlock();

    return hr;
}

HRESULT CMyHub::SetSerialWaitMask(__in CMyQueueHandle *pMember,
                                  __in ULONG NewMask,
                                  __out IWDFIoRequest **ppOldWait)
{
    HRESULT hr = S_OK;
    HRESULT hrRetrieve = S_OK;
    PHVCP_SHARED_MEMBER pSharedMember = NULL;
    IWDFIoRequest *pDiscard = NULL;

    if (ppOldWait == NULL)
    {
        return E_POINTER;
    }

    *ppOldWait = NULL;

    if ((NewMask & ~HVCP_SERIAL_VALID_WAIT_MASK) != 0)
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    }

    if (pMember == NULL)
    {
        return E_POINTER;
    }

    Lock();

    pSharedMember = GetSharedMemberLocked(pMember);

    if ((pMember->m_Removed != FALSE) || (pSharedMember == NULL) ||
            (pMember->m_FxWaitQueue == NULL))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }
    else
    {
        //
        // Complete any pending wait with event 0 after the caller releases
        // the hub lock.
        //
        hrRetrieve = pMember->m_FxWaitQueue->RetrieveNextRequest(ppOldWait);

        if (FAILED(hrRetrieve) || (*ppOldWait == NULL))
        {
            if (*ppOldWait != NULL)
            {
                pDiscard = *ppOldWait;
                *ppOldWait = NULL;
            }
        }

        pMember->m_WaitMask = NewMask;
        pMember->m_HistoryMask &= NewMask;
    }

    Unlock();

    if (pDiscard != NULL)
    {
        pDiscard->Release();
    }

    return hr;
}

HRESULT CMyHub::GetSerialWaitMask(__in CMyQueueHandle *pMember,
                                  __out PULONG pMask)
{
    HRESULT hr = S_OK;
    PHVCP_SHARED_MEMBER pSharedMember = NULL;

    if (pMask == NULL)
    {
        return E_POINTER;
    }

    *pMask = 0;

    if (pMember == NULL)
    {
        return E_POINTER;
    }

    Lock();

    pSharedMember = GetSharedMemberLocked(pMember);

    if ((pMember->m_Removed != FALSE) || (pSharedMember == NULL))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }
    else
    {
        *pMask = pMember->m_WaitMask;
    }

    Unlock();

    return hr;
}

HRESULT CMyHub::QueryCommStatus(__in CMyQueueHandle *pMember,
                                __out PSERIAL_STATUS pStatus)
{
    HRESULT hr = S_OK;
    PHVCP_SHARED_MEMBER pSharedMember = NULL;

    if (pStatus == NULL)
    {
        return E_POINTER;
    }

    ZeroMemory(pStatus, sizeof(SERIAL_STATUS));

    if (pMember == NULL)
    {
        return E_POINTER;
    }

    Lock();

    pSharedMember = GetSharedMemberLocked(pMember);

    if ((pMember->m_Removed != FALSE) || (pSharedMember == NULL))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }
    else
    {
        pStatus->Errors = 0;
        pStatus->HoldReasons = 0;
        pStatus->AmountInInQueue = SharedRingUsed(&pSharedMember->Ring);
        pStatus->AmountInOutQueue = 0;
        pStatus->EofReceived = FALSE;
        pStatus->WaitForImmediate = FALSE;
    }

    Unlock();

    return hr;
}

HRESULT CMyHub::PurgeMember(__in CMyQueueHandle *pMember,
                            __in ULONG Mask)
{
    HRESULT hr = S_OK;
    PHVCP_SHARED_MEMBER pSharedMember = NULL;

    if (pMember == NULL)
    {
        return E_POINTER;
    }

    Lock();

    pSharedMember = GetSharedMemberLocked(pMember);

    if ((pMember->m_Removed != FALSE) || (pSharedMember == NULL))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }
    else
    {
        if ((Mask & SERIAL_PURGE_RXCLEAR) != 0)
        {
            //
            // Clear only this member's receive ring; other members and ports
            // keep their data.
            //
            pSharedMember->Ring.Head = pSharedMember->Ring.Tail;
            pMember->m_HistoryMask &= ~SERIAL_EV_RXCHAR;
        }
    }

    Unlock();

    return hr;
}

VOID CMyHub::AbortReads(__in CMyQueueHandle *pMember)
{
    IWDFIoRequest *pRequest = NULL;
    HRESULT hr = S_OK;

    if (pMember == NULL)
    {
        return;
    }

    for (;;)
    {
        pRequest = NULL;

        if ((pMember->m_Device != NULL) &&
                (pMember->m_Device->m_hStopEvent != NULL) &&
                (WaitForSingleObject(pMember->m_Device->m_hStopEvent, 0) == WAIT_OBJECT_0))
        {
            break;
        }

        Lock();

        if ((pMember->m_Removed != FALSE) || (pMember->m_FxReadQueue == NULL))
        {
            Unlock();
            break;
        }

        hr = pMember->m_FxReadQueue->RetrieveNextRequest(&pRequest);

        Unlock();

        if (FAILED(hr) || (pRequest == NULL))
        {
            if (pRequest != NULL)
            {
                pRequest->Release();
            }

            break;
        }

        pRequest->CompleteWithInformation(HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED), 0);
        pRequest->Release();
    }
}

VOID CMyHub::NotifyTxEmpty(__in CMyQueueHandle *pSender)
{
    HANDLE hPortEvent = NULL;

    if (pSender == NULL)
    {
        return;
    }

    Lock();

    if ((pSender->m_Removed == FALSE) &&
            (GetSharedMemberLocked(pSender) != NULL) &&
            ((pSender->m_WaitMask & SERIAL_EV_TXEMPTY) != 0))
    {
        pSender->m_HistoryMask |= SERIAL_EV_TXEMPTY;

        if (pSender->m_Device != NULL)
        {
            hPortEvent = pSender->m_Device->m_hPortEvent;
        }

        if (hPortEvent != NULL)
        {
            //
            // Signal while holding the lock so device cleanup cannot close the
            // event handle underneath this call.
            //
            SetEvent(hPortEvent);
        }
    }

    Unlock();
}

HRESULT CMyHub::GetConfig(__in CMyDevice *pDevice,__out PULONG pGroup,__out PBOOL pMultipleOpen)
{
    HRESULT hr = S_OK;

    Lock();

    if ((pDevice == NULL) || (IsDeviceRegisteredLocked(pDevice) == FALSE))
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }
    else
    {
        if (pGroup != NULL)
        {
            *pGroup = pDevice->GetGroup();
        }

        if (pMultipleOpen != NULL)
        {
            *pMultipleOpen = pDevice->IsMultipleOpen();
        }
    }

    Unlock();

    return hr;
}

HRESULT CMyHub::SetConfig(__in CMyDevice *pDevice,__in ULONG Flags,__in ULONG Group,__in BOOL MultipleOpen)
{
    HRESULT hr = S_OK;
    PHVCP_SHARED_PORT pPort = NULL;

    Lock();

    pPort = GetOwnPortLocked(pDevice);

    if (pPort == NULL)
    {
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }
    else
    {
        if ((Flags & HVCP_CONFIG_SET_GROUP) != 0)
        {
            pDevice->SetGroup(Group);
            pPort->Group = Group;
        }

        if ((Flags & HVCP_CONFIG_SET_MULTIPLE_OPEN) != 0)
        {
            pDevice->SetMultipleOpen(MultipleOpen);
        }
    }

    Unlock();

    return hr;
}
