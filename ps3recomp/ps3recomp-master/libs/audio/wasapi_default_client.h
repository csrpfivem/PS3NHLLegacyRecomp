/* Activate the virtual default render endpoint so Windows can route the stream
 * when the output device changes (Windows 10 1607+).
 * https://learn.microsoft.com/windows/win32/coreaudio/automatic-stream-routing
 * C COM implementation; call from a COM-initialized MTA thread.
 */
#ifndef PS3RECOMP_WASAPI_DEFAULT_CLIENT_H
#define PS3RECOMP_WASAPI_DEFAULT_CLIENT_H

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <stdlib.h>

typedef struct {
    IActivateAudioInterfaceCompletionHandler iface;
    LONG refs;
    HANDLE done;
    HRESULT result;
    IAudioClient* client;
} WasapiDefaultActivation;

static ULONG STDMETHODCALLTYPE wasapi_activation_addref(
    IActivateAudioInterfaceCompletionHandler* iface)
{
    return (ULONG)InterlockedIncrement(&((WasapiDefaultActivation*)iface)->refs);
}

static ULONG STDMETHODCALLTYPE wasapi_activation_release(
    IActivateAudioInterfaceCompletionHandler* iface)
{
    WasapiDefaultActivation* state = (WasapiDefaultActivation*)iface;
    ULONG refs = (ULONG)InterlockedDecrement(&state->refs);
    if (!refs) {
        if (state->client) state->client->lpVtbl->Release(state->client);
        CloseHandle(state->done);
        free(state);
    }
    return refs;
}

static HRESULT STDMETHODCALLTYPE wasapi_activation_query(
    IActivateAudioInterfaceCompletionHandler* iface, REFIID iid, void** out)
{
    static const GUID unknown = {0, 0, 0, {0xC0,0,0,0,0,0,0,0x46}};
    static const GUID agile = {0x94EA2B94,0xE9CC,0x49E0,{0xC0,0xFF,0xEE,0x64,0xCA,0x8F,0x5B,0x90}};
    static const GUID handler = {0x41D949AB,0x9862,0x444A,{0x80,0xF6,0xC2,0x61,0x33,0x4D,0xA5,0xEB}};
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(iid, &unknown) && !IsEqualIID(iid, &agile) &&
        !IsEqualIID(iid, &handler)) return E_NOINTERFACE;
    *out = iface;
    wasapi_activation_addref(iface);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE wasapi_activation_completed(
    IActivateAudioInterfaceCompletionHandler* iface,
    IActivateAudioInterfaceAsyncOperation* operation)
{
    static const GUID audio_client = {0x1CB9AD4C,0xDBFA,0x4C32,{0xB1,0x78,0xC2,0xF5,0x68,0xA7,0x03,0xB2}};
    WasapiDefaultActivation* state = (WasapiDefaultActivation*)iface;
    IUnknown* activated = NULL;
    HRESULT result = E_FAIL;
    HRESULT hr = operation->lpVtbl->GetActivateResult(operation, &result, &activated);
    state->result = FAILED(hr) ? hr : result;
    if (SUCCEEDED(state->result)) {
        state->result = activated ? activated->lpVtbl->QueryInterface(
            activated, &audio_client, (void**)&state->client) : E_POINTER;
    }
    if (activated) activated->lpVtbl->Release(activated);
    SetEvent(state->done);
    return S_OK;
}

static HRESULT wasapi_activate_default_client(IAudioClient** client, DWORD timeout_ms)
{
    static IActivateAudioInterfaceCompletionHandlerVtbl vtable = {
        wasapi_activation_query, wasapi_activation_addref,
        wasapi_activation_release, wasapi_activation_completed
    };
    static const GUID audio_client = {0x1CB9AD4C,0xDBFA,0x4C32,{0xB1,0x78,0xC2,0xF5,0x68,0xA7,0x03,0xB2}};
    /* String form of DEVINTERFACE_AUDIO_RENDER from mmdeviceapi.h. */
    static const WCHAR render[] = L"{E6327CAD-DCEC-4949-AE8A-991E976A79D2}";
    IActivateAudioInterfaceAsyncOperation* operation = NULL;
    WasapiDefaultActivation* state;
    HRESULT hr;
    DWORD wait_result;
    if (!client) return E_POINTER;
    *client = NULL;
    state = (WasapiDefaultActivation*)calloc(1, sizeof(*state));
    if (!state) return E_OUTOFMEMORY;
    state->iface.lpVtbl = &vtable;
    state->refs = 1;
    state->result = E_PENDING;
    state->done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!state->done) {
        hr = HRESULT_FROM_WIN32(GetLastError());
        free(state);
        return hr;
    }
    hr = ActivateAudioInterfaceAsync(render, &audio_client, NULL, &state->iface, &operation);
    if (SUCCEEDED(hr)) {
        wait_result = WaitForSingleObject(state->done, timeout_ms);
        if (wait_result == WAIT_OBJECT_0) {
            hr = state->result;
            if (SUCCEEDED(hr)) {
                *client = state->client;
                state->client = NULL;
            }
        } else {
            hr = HRESULT_FROM_WIN32(wait_result == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError());
        }
    }
    if (operation) operation->lpVtbl->Release(operation);
    /* Windows retains the callback during activation. On timeout it may finish
     * later; its reference keeps the event and any returned client alive. */
    wasapi_activation_release(&state->iface);
    return hr;
}

#endif /* PS3RECOMP_WASAPI_DEFAULT_CLIENT_H */
