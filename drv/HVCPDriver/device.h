#pragma once
#include "initguid.h"
#include "serial.h"
#include "shared.h"

DEFINE_GUID(GUID_DEVINTERFACE_MODEM,0x2c7089aa, 0x2e0e,0x11d1,0xb1, 0x14, 0x00, 0xc0, 0x4f, 0xc2, 0xaa, 0xe4);

#define SYMBOLIC_LINK_NAME_PREFIX   L"\\DosDevices\\Global\\"


class CMyDevice :public CUnknown,public IObjectCleanup,public IFileCallbackCleanup
{
    friend class CMyHub;

private:

    IWDFDevice *m_FxDevice;

    ULONG m_BaudRate;

    ULONG m_MCR;

    ULONG m_FCR;

    ULONG m_LCR;

    UCHAR m_ValidDataMask;

    SERIAL_TIMEOUTS m_Timeouts;

    SERIAL_CHARS m_Chars;

    SERIAL_HANDFLOW m_HandFlow;

    BOOL m_CreatedLegacyHardwareKey;

    IWDFNamedPropertyStore2 * m_LegacyHardwarePropertyStore;

    PWCHAR m_PdoName;

    ULONG m_Group;

    BOOL m_MultipleOpen;

    BOOL m_RegisteredInHub;

    ULONG m_PortSlot;

    ULONGLONG m_PortGeneration;

    HANDLE m_hPortEvent;

    HANDLE m_hStopEvent;

    HANDLE m_hWorkerThread;

private:

    CMyDevice(VOID) :
        m_FxDevice(NULL),
        m_BaudRate(0),
        m_MCR(0),
        m_FCR(0),
        m_LCR(0),
        m_ValidDataMask(0),
        m_CreatedLegacyHardwareKey(FALSE),
        m_LegacyHardwarePropertyStore(NULL),
        m_PdoName(NULL),
        m_Group(0),
        m_MultipleOpen(TRUE),
        m_RegisteredInHub(FALSE),
        m_PortSlot(0),
        m_PortGeneration(0),
        m_hPortEvent(NULL),
        m_hStopEvent(NULL),
        m_hWorkerThread(NULL)
    {
        ZeroMemory(&m_Timeouts, sizeof(SERIAL_TIMEOUTS));
        ZeroMemory(&m_Chars, sizeof(SERIAL_CHARS));
        m_Chars.XonChar = 0x11;
        m_Chars.XoffChar = 0x13;
        ZeroMemory(&m_HandFlow, sizeof(SERIAL_HANDFLOW));
        m_HandFlow.ControlHandShake = SERIAL_DTR_CONTROL;
        m_HandFlow.FlowReplace = SERIAL_RTS_CONTROL;
        m_HandFlow.XonLimit = HVCP_SHARED_RING_SIZE / 2;
        m_HandFlow.XoffLimit = HVCP_SHARED_RING_SIZE / 8;
    }

    HRESULT Initialize(__in IWDFDriver *FxDriver,__in IWDFDeviceInitialize *FxDeviceInit);

    HRESULT CMyDevice::GetPdoName(__out WCHAR **PdoName);

    HRESULT StartWorker(VOID);

    VOID StopWorker(VOID);

    static DWORD WINAPI WorkerThreadProc(__in PVOID pContext);
public:

    static HRESULT CreateInstance(__in IWDFDriver *FxDriver,__in IWDFDeviceInitialize *FxDeviceInit,__out PCMyDevice *Device);

    HRESULT Configure(VOID);

public:
    virtual ULONG STDMETHODCALLTYPE AddRef(VOID)
    {
        return __super::AddRef();
    }

    __drv_arg(this, __drv_freesMem(object))
    virtual ULONG STDMETHODCALLTYPE  Release(VOID)
    {
        return __super::Release();
    }

    virtual HRESULT STDMETHODCALLTYPE QueryInterface(__in REFIID InterfaceId,__out PVOID *Object);

    IObjectCleanup * QueryIObjectCleanup(VOID)
    {
        AddRef();
        return static_cast<IObjectCleanup *>(this);
    }

    IFileCallbackCleanup * QueryIFileCallbackCleanup(VOID)
    {
        AddRef();
        return static_cast<IFileCallbackCleanup *>(this);
    }

    virtual void STDMETHODCALLTYPE OnCleanup(IWDFObject*  pWdfObject);

    virtual VOID STDMETHODCALLTYPE OnCleanupFile(__in IWDFFile *pWdfFileObject);


    ULONG GetBaudRate(VOID)
    {
        return m_BaudRate;
    }

    void SetBaudRate(__in ULONG BaudRate)
    {
        m_BaudRate = BaudRate;
        return;
    }

    ULONG * GetModemControlRegisterPtr(VOID)
    {
        return &m_MCR;
    }

    ULONG * GetFifoControlRegisterPtr(VOID)
    {
        return &m_FCR;
    }

    ULONG * GetLineControlRegisterPtr(VOID)
    {
        return &m_LCR;
    }

    VOID SetValidDataMask(__in UCHAR Mask)
    {
        m_ValidDataMask = Mask;
    }

    VOID SetTimeouts(__in SERIAL_TIMEOUTS Timeouts)
    {
        m_Timeouts = Timeouts;
    }

    VOID GetTimeouts(__out SERIAL_TIMEOUTS *Timeouts)
    {
        *Timeouts = m_Timeouts;;
    }

    VOID GetChars(__out SERIAL_CHARS *Chars)
    {
        *Chars = m_Chars;
    }

    VOID SetChars(__in SERIAL_CHARS Chars)
    {
        m_Chars = Chars;
    }

    VOID GetHandFlow(__out SERIAL_HANDFLOW *HandFlow)
    {
        *HandFlow = m_HandFlow;
    }

    VOID SetHandFlow(__in SERIAL_HANDFLOW HandFlow)
    {
        m_HandFlow = HandFlow;
    }

    IWDFDevice * GetFxDevice(VOID)
    {
        return m_FxDevice;
    }

    //
    // Group/multiple-open properties are accessed only while holding CMyHub's lock.
    //
    ULONG GetGroup(VOID)
    {
        return m_Group;
    }

    VOID SetGroup(__in ULONG Group)
    {
        m_Group = Group;
    }

    BOOL IsMultipleOpen(VOID)
    {
        return m_MultipleOpen;
    }

    VOID SetMultipleOpen(__in BOOL MultipleOpen)
    {
        m_MultipleOpen = MultipleOpen;
    }

};
