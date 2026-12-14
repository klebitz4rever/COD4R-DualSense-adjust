// Standalone DualSense audio-haptics test: feed 160Hz into Rear L/R for 3s.
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <math.h>
#include <stdio.h>

#pragma comment(lib, "ole32.lib")

int wmain(void) {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* e = NULL;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, IID_PPV_ARGS(&e)))) {
        wprintf(L"enum init failed\n"); return 1;
    }
    IMMDeviceCollection* coll = NULL;
    e->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll);
    IMMDevice* dev = NULL;
    UINT n = 0;
    coll->GetCount(&n);
    for (UINT i = 0; i < n && !dev; ++i) {
        IMMDevice* d = NULL;
        if (FAILED(coll->Item(i, &d))) continue;
        IPropertyStore* ps = NULL;
        d->OpenPropertyStore(STGM_READ, &ps);
        PROPVARIANT pv;
        PropVariantInit(&pv);
        bool match = false;
        if (ps) {
            ps->GetValue(PKEY_Device_FriendlyName, &pv);
            match = pv.pwszVal && wcsstr(pv.pwszVal, L"DualSense");
            ps->Release();
        }
        PropVariantClear(&pv);
        if (match) dev = d; else d->Release();
    }
    coll->Release();
    e->Release();
    if (!dev) { wprintf(L"no DualSense audio endpoint\n"); return 1; }

    IAudioClient* c = NULL;
    IAudioRenderClient* r = NULL;
    WAVEFORMATEX* mix = NULL;
    UINT32 frames = 0;
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&c)) ||
        FAILED(c->GetMixFormat(&mix)) || mix->nChannels != 4 ||
        FAILED(c->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, mix, NULL)) ||
        FAILED(c->GetService(IID_PPV_ARGS(&r))) ||
        FAILED(c->GetBufferSize(&frames))) {
        wprintf(L"audio init failed\n"); return 1;
    }
    wprintf(L"format ch=%u rate=%u frames=%u\n", mix->nChannels, mix->nSamplesPerSec, frames);
    c->Start();

    double phase = 0.0;
    double step = 2.0 * 3.141592653589793 * 160.0 / (double)mix->nSamplesPerSec;
    wprintf(L"audio vibrating 3s...\n");
    for (int t = 0; t < 300; ++t) {
        UINT32 pad = 0;
        if (FAILED(c->GetCurrentPadding(&pad))) break;
        UINT32 avail = frames - pad;
        if (avail > 0) {
            BYTE* b = NULL;
            if (SUCCEEDED(r->GetBuffer(avail, &b))) {
                float* p = (float*)b;
                for (UINT32 i = 0; i < avail; ++i) {
                    float s = (float)sin(phase) * 0.8f;
                    p[i * 4 + 0] = 0.0f;
                    p[i * 4 + 1] = 0.0f;
                    p[i * 4 + 2] = s;
                    p[i * 4 + 3] = s;
                    phase += step;
                    if (phase > 6.283185307179586) phase -= 6.283185307179586;
                }
                r->ReleaseBuffer(avail, 0);
            }
        }
        Sleep(10);
    }
    c->Stop();
    if (r) r->Release();
    if (mix) CoTaskMemFree(mix);
    c->Release();
    dev->Release();
    CoUninitialize();
    wprintf(L"done\n");
    return 0;
}
