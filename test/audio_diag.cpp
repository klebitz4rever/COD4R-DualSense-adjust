// Enumerate render audio endpoints and print DualSense mix format.
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <stdio.h>

#pragma comment(lib, "ole32.lib")

int wmain(void) {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* e = NULL;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
                                  IID_PPV_ARGS(&e));
    if (FAILED(hr)) { wprintf(L"CoCreateInstance failed 0x%08lX\n", (unsigned long)hr); return 1; }

    IMMDeviceCollection* coll = NULL;
    hr = e->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll);
    if (FAILED(hr)) { wprintf(L"Enum failed 0x%08lX\n", (unsigned long)hr); return 1; }

    UINT count = 0;
    coll->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        IMMDevice* d = NULL;
        if (FAILED(coll->Item(i, &d))) continue;
        IPropertyStore* ps = NULL;
        d->OpenPropertyStore(STGM_READ, &ps);
        PROPVARIANT pv;
        PropVariantInit(&pv);
        ps->GetValue(PKEY_Device_FriendlyName, &pv);
        wprintf(L"[%u] %ls\n", i, pv.pwszVal ? pv.pwszVal : L"?");
        PropVariantClear(&pv);

        IAudioClient* c = NULL;
        if (SUCCEEDED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&c))) {
            WAVEFORMATEX* f = NULL;
            if (SUCCEEDED(c->GetMixFormat(&f))) {
                wprintf(L"   mix: ch=%u rate=%u bits=%u tag=%u",
                        f->nChannels, f->nSamplesPerSec, f->wBitsPerSample, f->wFormatTag);
                if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22) {
                    WAVEFORMATEXTENSIBLE* w = (WAVEFORMATEXTENSIBLE*)f;
                    wprintf(L" mask=0x%08lX", (unsigned long)w->dwChannelMask);
                }
                wprintf(L"\n");
                CoTaskMemFree(f);
            }
            c->Release();
        }
        if (ps) ps->Release();
        d->Release();
    }
    coll->Release();
    e->Release();
    CoUninitialize();
    return 0;
}
