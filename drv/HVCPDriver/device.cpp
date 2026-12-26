#include "internal.h"
#include "device.tmh"

HRESULT CMyDevice::CreateInstance(__in IWDFDriver *FxDriver,__in IWDFDeviceInitialize * FxDeviceInit,__out PCMyDevice *Device)
{
    PCMyDevice device;
    HRESULT hr;

    //
    // Allocate a new instance of the device class.
    //

    device = new CMyDevice();

    if (NULL == device)
    {
        return E_OUTOFMEMORY;
    }

    //
    // Initialize the instance.
    //

    hr = device->Initialize(FxDriver, FxDeviceInit);

    if (SUCCEEDED(hr))
    {
        *Device = device;
    }
    else
    {
        device->Release();
    }

    return hr;
}

HRESULT CMyDevice::Initialize(__in IWDFDriver           * FxDriver,__in IWDFDeviceInitialize * FxDeviceInit)
{
    IWDFDevice *fxDevice;
    HRESULT hr;

    //
    // Configure things like the locking model before we go to create our
    // partner device.
    //
    //
    // Use CMyHub's global lock for all shared state (including rings/read queues
    // of other devices). The framework no longer serializes callbacks per device,
    // avoiding a cross-device lock order inversion.
    //
    FxDeviceInit->SetLockingConstraint(None);

    //
    // Create a new FX device object and assign the new callback object to
    // handle any device level events that occur.
    //

    //
    // QueryIUnknown references the IUnknown interface that it returns
    // (which is the same as referencing the device).  We pass that to
    // CreateDevice, which takes its own reference if everything works.
    //

    {
        IUnknown *unknown = this->QueryIUnknown();

        hr = FxDriver->CreateDevice(FxDeviceInit, unknown, &fxDevice);

        unknown->Release();
    }

    //
    // If that succeeded then set our FxDevice member variable.
    //

    if (SUCCEEDED(hr))
    {
        m_FxDevice = fxDevice;

        //
        // Drop the reference we got from CreateDevice.  Since this object
        // is partnered with the framework object they have the same
        // lifespan - there is no need for an additional reference.
        //

        fxDevice->Release();

        //
        // Register device cleanup (IObjectCleanup) so the hub unregisters members
        // when the device is removed. The framework does not add a reference.
        //
        hr = m_FxDevice->AssignContext(this, NULL);
    }

    return hr;
}

HRESULT CMyDevice::Configure(VOID)
{
    IWDFPropertyStoreFactory *pPropertyStoreFactory = NULL;
    IWDFNamedPropertyStore2 * pHardwarePropertyStore = NULL;
    IWDFNamedPropertyStore2 * pLegacyHardwarePropertyStore = NULL;
    WDF_PROPERTY_STORE_ROOT RootSpecifier;
    PROPVARIANT comPortPV;
    WCHAR portName[] = L"PortName";
    size_t comPortSuffixCch = 0;
    WCHAR *comPortFullName = NULL;
    size_t comPortFullNameCch = 0;
    WCHAR *pdoName = NULL;
    PCMyQueue defaultQueue;

    HRESULT hr;

    PropVariantInit(&comPortPV);

    //
    // Create device interface
    //
    hr = m_FxDevice->CreateDeviceInterface((LPGUID) &GUID_DEVINTERFACE_MODEM,NULL);

    if (FAILED(hr))
    {
        goto Exit;
    }

    hr = m_FxDevice->AssignDeviceInterfaceState((LPGUID) &GUID_DEVINTERFACE_MODEM,
         NULL,
         TRUE);

    if (FAILED(hr))
    {
        goto Exit;
    }

    //
    // Create Symbolic Link
    //

    //
    // First we need to read the COM number from the registry
    //

    hr = m_FxDevice->QueryInterface(IID_PPV_ARGS(&pPropertyStoreFactory));

    if (FAILED(hr))
    {
        goto Exit;
    }

    RootSpecifier.LengthCb = sizeof(WDF_PROPERTY_STORE_ROOT);
    RootSpecifier.RootClass = WdfPropertyStoreRootClassHardwareKey;
    RootSpecifier.Qualifier.HardwareKey.ServiceName =
        WDF_PROPERTY_STORE_HARDWARE_KEY_ROOT;

    hr = pPropertyStoreFactory->RetrieveDevicePropertyStore(
             &RootSpecifier,
             WdfPropertyStoreNormal,
             KEY_QUERY_VALUE,
             NULL,
             &pHardwarePropertyStore,
             NULL
         );

    if (FAILED(hr))
    {
        goto Exit;
    }

    hr = pHardwarePropertyStore->GetNamedValue(portName, &comPortPV);

    if (FAILED(hr))
    {
        goto Exit;
    }

    //
    // Then we need to construct the COM port name
    //
    hr = StringCchLength(comPortPV.pwszVal,STRSAFE_MAX_CCH,&comPortSuffixCch);

    if (FAILED(hr))
    {
        goto Exit;
    }

    hr = SizeTAdd(ARRAYSIZE(SYMBOLIC_LINK_NAME_PREFIX),
                  comPortSuffixCch,
                  &comPortFullNameCch);

    if (FAILED(hr))
    {
        goto Exit;
    }

    comPortFullName = (WCHAR*) new WCHAR[comPortFullNameCch];

    if (NULL == comPortFullName)
    {
        hr = E_OUTOFMEMORY;
        goto Exit;
    }

    hr = StringCchPrintf(comPortFullName,
                         comPortFullNameCch,
                         L"%ws%ws",
                         SYMBOLIC_LINK_NAME_PREFIX,
                         comPortPV.pwszVal);

    if (FAILED(hr))
    {
        goto Exit;
    }

    //
    // Finally we create the symbolic link
    //
    hr = m_FxDevice->CreateSymbolicLink(comPortFullName);

    if (FAILED(hr))
    {
        goto Exit;
    }

    //
    // Write the com name to the legacy hardware key
    //
    hr = GetPdoName(&pdoName);

    if (FAILED(hr) || (pdoName == NULL))
    {
        goto Exit;
    }

    //
    // Write the name to the legacy hardware key
    //
    RootSpecifier.LengthCb = sizeof(WDF_PROPERTY_STORE_ROOT);
    RootSpecifier.RootClass = WdfPropertyStoreRootClassLegacyHardwareKey;
    RootSpecifier.Qualifier.LegacyHardwareKey.LegacyMapName = L"SERIALCOMM";

    hr = pPropertyStoreFactory->RetrieveDevicePropertyStore(
             &RootSpecifier,
             WdfPropertyStoreCreateVolatile,
             KEY_SET_VALUE,
             NULL,
             &pLegacyHardwarePropertyStore,
             NULL
         );

    if (FAILED(hr))
    {
        goto Exit;
    }

    hr = pLegacyHardwarePropertyStore->SetNamedValue(pdoName,
         &comPortPV);

    if (FAILED(hr))
    {
        goto Exit;
    }

    m_CreatedLegacyHardwareKey = TRUE;
    m_LegacyHardwarePropertyStore = pLegacyHardwarePropertyStore;
    m_PdoName = pdoName;

    //
    // Create and configure the queues
    //
    hr = CMyQueue::CreateInstance(this, m_FxDevice, &defaultQueue);

    if (FAILED(hr))
    {
        goto Exit;
    }

    defaultQueue->Release();

    //
    // Device is ready: register its port/event in the shared routing table
    // and start the worker that drains this port's shared member rings.
    //
    hr = CMyHub::Instance()->RegisterDevice(this);

    if (FAILED(hr))
    {
        goto Exit;
    }

    hr = StartWorker();

    if (FAILED(hr))
    {
        CMyHub::Instance()->UnregisterDevice(this);
        goto Exit;
    }


Exit:

    if (m_CreatedLegacyHardwareKey == FALSE)
    {
        //
        // If the legacy hardware key has been written, then the cleanup
        // will happen, when the device is unloaded
        //
        SAFE_RELEASE(pLegacyHardwarePropertyStore);
        if (pdoName != NULL)
        {
            delete[] pdoName;
        }
    }

    SAFE_RELEASE(pHardwarePropertyStore);
    SAFE_RELEASE(pPropertyStoreFactory);

    if (comPortFullName != NULL)
    {
        delete[] comPortFullName;
    }

    return hr;
}

HRESULT CMyDevice::QueryInterface(__in REFIID InterfaceId,__out PVOID *Object)
{
    HRESULT hr;

    if(IsEqualIID(InterfaceId, __uuidof(IObjectCleanup)))
    {
        *Object = QueryIObjectCleanup();
        hr = S_OK;
    }
    else if(IsEqualIID(InterfaceId, __uuidof(IFileCallbackCleanup)))
    {
        *Object = QueryIFileCallbackCleanup();
        hr = S_OK;
    }
    else
    {
        hr = CUnknown::QueryInterface(InterfaceId, Object);
    }

    return hr;
}

VOID CMyDevice::OnCleanup(IWDFObject*  pWdfObject)
{
    UNREFERENCED_PARAMETER(pWdfObject);

    //
    // Keep this object alive while unregistering from the hub.
    //
    AddRef();

    //
    // Stop the port worker first so no callback can use the shared state after
    // the port/member entries are removed.
    //
    StopWorker();

    //
    // Remove this serial port and all its members from the hub (idempotent).
    //
    CMyHub::Instance()->UnregisterDevice(this);

    if ((m_CreatedLegacyHardwareKey == TRUE) &&
            (m_LegacyHardwarePropertyStore != NULL))
    {
        m_LegacyHardwarePropertyStore->DeleteNamedValue(m_PdoName);
        SAFE_RELEASE(m_LegacyHardwarePropertyStore);
        delete[] m_PdoName;
        m_PdoName = NULL;
    }

    m_CreatedLegacyHardwareKey = FALSE;

    Release();
}

VOID STDMETHODCALLTYPE CMyDevice::OnCleanupFile(__in IWDFFile *pWdfFileObject)
{
    PVOID pContext = NULL;

    WUDF_TEST_DRIVER_ASSERT(pWdfFileObject);

    if (pWdfFileObject == NULL)
    {
        return;
    }

    //
    // IFileCallbackCleanup is registered on the device callback object handed
    // to IWDFDriver::CreateDevice (this object), not on a queue callback.
    //
    if (SUCCEEDED(pWdfFileObject->RetrieveContext(&pContext)) && (pContext != NULL))
    {
        PHVCP_FILE_CONTEXT pFileContext = (PHVCP_FILE_CONTEXT)pContext;
        ULONG ProcessId = pFileContext->ProcessId;

        //
        // Clear and free the context first so a repeated cleanup cannot decrement twice.
        //
        pWdfFileObject->AssignContext(NULL, NULL);

        delete pFileContext;

        //
        // Decrement the open count; the last handle cleanup removes the member.
        //
        CMyHub::Instance()->CloseHandle(this, ProcessId);
    }
}

DWORD WINAPI CMyDevice::WorkerThreadProc(__in PVOID pContext)
{
    CMyDevice *pDevice = (CMyDevice *)pContext;
    HANDLE waits[2];
    DWORD wait;

    //
    // Stop is index 0: WaitForMultipleObjects returns the lowest signaled
    // index, so an already-requested stop wins over a continuously signaled
    // auto-reset port event.
    //
    waits[0] = pDevice->m_hStopEvent;
    waits[1] = pDevice->m_hPortEvent;

    for (;;)
    {
        wait = WaitForMultipleObjects(2, waits, FALSE, INFINITE);

        if (wait == (WAIT_OBJECT_0 + 1))
        {
            CMyHub::Instance()->DeliverForDevice(pDevice);
        }
        else
        {
            //
            // WAIT_OBJECT_0 is the stop event; WAIT_FAILED or an unexpected
            // result also ends the worker.
            //
            break;
        }
    }

    //
    // Balance the reference taken by StartWorker before CreateThread.
    //
    pDevice->Release();

    return 0;
}

HRESULT CMyDevice::StartWorker(VOID)
{
    HRESULT hr = S_OK;
    DWORD error;

    if (m_hWorkerThread != NULL)
    {
        return S_OK;
    }

    m_hStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    if (m_hStopEvent == NULL)
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    AddRef();

    m_hWorkerThread = CreateThread(NULL,
                                   0,
                                   WorkerThreadProc,
                                   this,
                                   0,
                                   NULL);

    if (m_hWorkerThread == NULL)
    {
        error = GetLastError();
        Release();
        CloseHandle(m_hStopEvent);
        m_hStopEvent = NULL;
        return HRESULT_FROM_WIN32(error);
    }

    return hr;
}

VOID CMyDevice::StopWorker(VOID)
{
    if (m_hWorkerThread != NULL)
    {
        if (m_hStopEvent != NULL)
        {
            SetEvent(m_hStopEvent);
        }

        WaitForSingleObject(m_hWorkerThread, INFINITE);
        CloseHandle(m_hWorkerThread);
        m_hWorkerThread = NULL;
    }

    if (m_hStopEvent != NULL)
    {
        CloseHandle(m_hStopEvent);
        m_hStopEvent = NULL;
    }
}

HRESULT CMyDevice::GetPdoName(__out WCHAR **PdoName)
{
    HRESULT hr = S_OK;
    WCHAR *devInstId = NULL;
    ULONG devInstIdLen;
    HDEVINFO hDevInfoSet = INVALID_HANDLE_VALUE;
    SP_DEVINFO_DATA devInfoData;
    WCHAR *pdoName = NULL;
    DWORD pdoNameCb = 0;


    //
    // First let's get the device instance ID
    //
    devInstIdLen = 0;
    hr = m_FxDevice->RetrieveDeviceInstanceId(NULL, &devInstIdLen);
    if (SUCCEEDED(hr))
    {
        devInstId = (WCHAR*) new WCHAR[devInstIdLen];
        if (NULL == devInstId)
        {
            hr = E_OUTOFMEMORY;
        }
    }
    if (SUCCEEDED(hr))
    {
        hr = m_FxDevice->RetrieveDeviceInstanceId(devInstId, &devInstIdLen);
    }

    //
    // Now use the SetupDiXxx functions to get a handle to the device's
    // hardware key
    //
    if (SUCCEEDED(hr))
    {
        //
        // Create a new device information set
        //
        hDevInfoSet = SetupDiCreateDeviceInfoList(NULL, NULL);
        if (INVALID_HANDLE_VALUE == hDevInfoSet)
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
    }

    if (SUCCEEDED(hr))
    {
        //
        // Add our device to this device information set
        //
        ZeroMemory(&devInfoData, sizeof(devInfoData));
        devInfoData.cbSize = sizeof(devInfoData);
        if (!SetupDiOpenDeviceInfo(hDevInfoSet,
                                   devInstId,
                                   NULL,
                                   0,
                                   &devInfoData))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
    }

    if (SUCCEEDED(hr))
    {
        //
        // Get the length of the PDO name
        //
        if (!SetupDiGetDeviceRegistryProperty(hDevInfoSet,
                                              &devInfoData,
                                              SPDRP_PHYSICAL_DEVICE_OBJECT_NAME,
                                              NULL,
                                              (PBYTE)pdoName,
                                              0,
                                              &pdoNameCb))
        {
            //
            // The only reason for this call is to get the length of the
            // buffer. The only non acceptable reason for failure is, if we
            // asked for invalid data.
            //
            if (GetLastError() == ERROR_INVALID_DATA)
            {
                hr = HRESULT_FROM_WIN32(GetLastError());
            }
        }
    }

    //
    // Get the PDO name
    //
    if (SUCCEEDED(hr))
    {
        pdoName = (WCHAR *)new BYTE[pdoNameCb];

        if (pdoName == NULL)
        {
            hr = E_OUTOFMEMORY;
        }
    }

    if (SUCCEEDED(hr))
    {
        if (!SetupDiGetDeviceRegistryProperty(hDevInfoSet,
                                              &devInfoData,
                                              SPDRP_PHYSICAL_DEVICE_OBJECT_NAME,
                                              NULL,
                                              (PBYTE)pdoName,
                                              pdoNameCb,
                                              NULL))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
        }

    }

    if (SUCCEEDED(hr))
    {
        *PdoName = pdoName;
    }

    //
    // clean up to be done regardless of success or failure
    //
    if (NULL != devInstId)
    {
        delete[] devInstId;
    }

    if (INVALID_HANDLE_VALUE != hDevInfoSet)
    {
        SetupDiDestroyDeviceInfoList(hDevInfoSet);
    }

    //
    // clean up to be done in case of failure only
    //
    if (FAILED(hr))
    {
        if (NULL != pdoName)
        {
            delete[] pdoName;
            pdoName = NULL;
        }
    }

    return hr;
}
