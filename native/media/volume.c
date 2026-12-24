#define COBJMACROS
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>

static const CLSID DEVICES = { 0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const IID DEVICES_IID = { 0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const IID VOLUME_IID = { 0x5cdf2c82, 0x841e, 0x4546, { 0x97, 0x22, 0x0c, 0xf7, 0x40, 0x78, 0x22, 0x9a } };

float widget_volume(float by) {
    IMMDeviceEnumerator *devices = NULL;
    IMMDevice *speakers = NULL;
    IAudioEndpointVolume *volume = NULL;
    float level = -1.0f;
    BOOL entered = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED));
    if (SUCCEEDED(CoCreateInstance(&DEVICES, NULL, CLSCTX_ALL, &DEVICES_IID, (void **)&devices))
        && SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, eConsole, &speakers))
        && SUCCEEDED(IMMDevice_Activate(speakers, &VOLUME_IID, CLSCTX_ALL, NULL, (void **)&volume))
        && SUCCEEDED(IAudioEndpointVolume_GetMasterVolumeLevelScalar(volume, &level))) {
        float goal = min(max(level + by, 0.0f), 1.0f);
        if (by > 0.0f) IAudioEndpointVolume_SetMute(volume, FALSE, NULL);
        if (by != 0.0f && SUCCEEDED(IAudioEndpointVolume_SetMasterVolumeLevelScalar(volume, goal, NULL))) level = goal;
    }
    if (volume) IAudioEndpointVolume_Release(volume);
    if (speakers) IMMDevice_Release(speakers);
    if (devices) IMMDeviceEnumerator_Release(devices);
    if (entered) CoUninitialize();
    return level;
}
