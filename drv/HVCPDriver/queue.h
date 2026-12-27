#pragma once

#include "internal.h"

#define DATA_BUFFER_SIZE 1024


//
// Cleanup context stored on each opened file object (not used as I/O identity).
// I/O callbacks use RequestorProcessId; cleanup uses this PID to decrement the open count.
//
typedef struct _HVCP_FILE_CONTEXT
{
    ULONG ProcessId;
} HVCP_FILE_CONTEXT, *PHVCP_FILE_CONTEXT;


//
// Member: one (CMyDevice*, PID) pair. Multiple open handles of the same process on the
// same serial port share one member object (one read queue and one shared receive ring).
// The receive ring lives in the cross-process mapping (see shared.h); this object owns
// the local manual read queue and the shared-slot identity.
//
class CMyQueueHandle : public CUnknown
{
public:

    LIST_ENTRY  m_ListEntry;

    ULONG       m_ProcessId;

    ULONG       m_OpenCount;

    ULONG       m_SharedSlot;

    ULONGLONG   m_SharedGeneration;

    CMyDevice   *m_Device;

    IWDFIoQueue *m_FxReadQueue;

    IWDFIoQueue *m_FxWaitQueue;

    ULONG       m_WaitMask;

    ULONG       m_HistoryMask;

    BOOL        m_Removed;

    CMyQueueHandle(__in CMyDevice *pDevice,__in ULONG ProcessId,__in IWDFIoQueue *pReadQueue,__in IWDFIoQueue *pWaitQueue);

    virtual ~CMyQueueHandle(VOID);

    HRESULT Initialize(VOID)
    {
        return S_OK;
    }
};


class CMyQueue :
    public IQueueCallbackCreate,
    public IQueueCallbackDeviceIoControl,
    public IQueueCallbackRead,
    public IQueueCallbackWrite,
    public CUnknown
{

    IWDFIoQueue    *m_FxQueue;

    PCMyDevice     m_Device;

    CMyQueue(CMyDevice *pDevice) :
        m_FxQueue(NULL)
    {
        WUDF_TEST_DRIVER_ASSERT(pDevice);
        pDevice->AddRef();
        m_Device = pDevice;
    }

    virtual ~CMyQueue();

    HRESULT Initialize(__in IWDFDevice *FxDevice);

public:

    static HRESULT CreateInstance(__in  CMyDevice *pDevice,__in IWDFDevice *FxDevice, __out PCMyQueue *Queue);

    HRESULT Configure(VOID)
    {
        return S_OK;
    }


    IQueueCallbackCreate * QueryIQueueCallbackCreate(VOID)
    {
        AddRef();
        return static_cast<IQueueCallbackCreate *>(this);
    }

    IQueueCallbackDeviceIoControl * QueryIQueueCallbackDeviceIoControl(VOID)
    {
        AddRef();
        return static_cast<IQueueCallbackDeviceIoControl *>(this);
    }

    IQueueCallbackRead * QueryIQueueCallbackRead(VOID)
    {
        AddRef();
        return static_cast<IQueueCallbackRead *>(this);
    }

    IQueueCallbackWrite * QueryIQueueCallbackWrite(VOID)
    {
        AddRef();
        return static_cast<IQueueCallbackWrite *>(this);
    }


    virtual ULONG STDMETHODCALLTYPE AddRef(VOID)
    {
        return CUnknown::AddRef();
    }

    __drv_arg(this, __drv_freesMem(object))
    virtual ULONG STDMETHODCALLTYPE Release(VOID)
    {
        return CUnknown::Release();
    }



    virtual HRESULT STDMETHODCALLTYPE QueryInterface(__in REFIID InterfaceId,__out PVOID *Object);
    virtual VOID STDMETHODCALLTYPE OnCreateFile( __in IWDFIoQueue   *pWdfQueue,__in IWDFIoRequest *pWDFRequest,__in IWDFFile      *pWdfFileObject);
    virtual VOID STDMETHODCALLTYPE OnDeviceIoControl(__in IWDFIoQueue *pWdfQueue,__in IWDFIoRequest *pWdfRequest,__in ULONG ControlCode,__in SIZE_T InputBufferSizeInBytes,__in SIZE_T OutputBufferSizeInBytes);
    virtual VOID STDMETHODCALLTYPE OnWrite(__in IWDFIoQueue *pWdfQueue,__in IWDFIoRequest *pWdfRequest,__in SIZE_T NumOfBytesToWrite);
    virtual VOID STDMETHODCALLTYPE OnRead(__in IWDFIoQueue *pWdfQueue,__in IWDFIoRequest *pWdfRequest,__in SIZE_T NumOfBytesToRead);
};
