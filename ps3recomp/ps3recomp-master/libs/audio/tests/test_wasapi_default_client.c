/* Standalone test (Visual Studio developer prompt, from this directory):
 * cl /nologo /W4 /WX /TC test_wasapi_default_client.c
 * test_wasapi_default_client.exe
 * Uses mocked activation; no audio hardware or game assets required.
 */
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <assert.h>
#include <stdio.h>
#include <wchar.h>

static HRESULT WINAPI mock_activate(LPCWSTR, REFIID, PROPVARIANT*,
    IActivateAudioInterfaceCompletionHandler*, IActivateAudioInterfaceAsyncOperation**);
#define ActivateAudioInterfaceAsync mock_activate
#include "../wasapi_default_client.h"
#undef ActivateAudioInterfaceAsync

static HRESULT launch_result, get_result, activate_result, query_result;
static int defer_callback, client_refs, operation_refs, callback_refs;
static IActivateAudioInterfaceCompletionHandler* pending;
static IAudioClient client;
static IActivateAudioInterfaceAsyncOperation operation;

static ULONG STDMETHODCALLTYPE client_addref(IAudioClient* self)
{
    assert(self == &client);
    return (ULONG)++client_refs;
}
static ULONG STDMETHODCALLTYPE client_release(IAudioClient* self)
{
    assert(self == &client && client_refs > 0);
    return (ULONG)--client_refs;
}
static HRESULT STDMETHODCALLTYPE client_query(IAudioClient* self, REFIID iid, void** out)
{
    (void)iid;
    *out = NULL;
    if (FAILED(query_result)) return query_result;
    *out = self;
    client_addref(self);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE operation_query(IActivateAudioInterfaceAsyncOperation* self,
    REFIID iid, void** out)
{
    (void)self; (void)iid;
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE operation_addref(IActivateAudioInterfaceAsyncOperation* self)
{
    assert(self == &operation);
    return (ULONG)++operation_refs;
}
static ULONG STDMETHODCALLTYPE operation_release(IActivateAudioInterfaceAsyncOperation* self)
{
    assert(self == &operation && operation_refs > 0);
    return (ULONG)--operation_refs;
}
static HRESULT STDMETHODCALLTYPE operation_result(IActivateAudioInterfaceAsyncOperation* self,
    HRESULT* result, IUnknown** activated)
{
    assert(self == &operation);
    *result = activate_result;
    *activated = NULL;
    if (FAILED(get_result)) return get_result;
    if (SUCCEEDED(activate_result)) {
        client_addref(&client);
        *activated = (IUnknown*)&client;
    }
    return S_OK;
}

static void complete(void)
{
    assert(pending != NULL);
    assert(pending->lpVtbl->ActivateCompleted(pending, &operation) == S_OK);
    pending->lpVtbl->Release(pending);
    --callback_refs;
    pending = NULL;
}

static HRESULT WINAPI mock_activate(LPCWSTR path, REFIID iid, PROPVARIANT* params,
    IActivateAudioInterfaceCompletionHandler* handler, IActivateAudioInterfaceAsyncOperation** out)
{
    static const GUID agile = {0x94EA2B94,0xE9CC,0x49E0,{0xC0,0xFF,0xEE,0x64,0xCA,0x8F,0x5B,0x90}};
    void* agile_iface = NULL;
    (void)iid;
    assert(wcscmp(path, L"{E6327CAD-DCEC-4949-AE8A-991E976A79D2}") == 0);
    assert(params == NULL);
    assert(handler->lpVtbl->QueryInterface(handler, &agile, &agile_iface) == S_OK);
    ((IUnknown*)agile_iface)->lpVtbl->Release((IUnknown*)agile_iface);
    *out = NULL;
    if (FAILED(launch_result)) return launch_result;
    handler->lpVtbl->AddRef(handler);
    ++callback_refs;
    pending = handler;
    operation_addref(&operation);
    *out = &operation;
    if (!defer_callback) complete();
    return S_OK;
}

static void check_failure(HRESULT expected)
{
    IAudioClient* out = (IAudioClient*)(UINT_PTR)1;
    assert(wasapi_activate_default_client(&out, 0) == expected);
    assert(out == NULL);
    assert(client_refs == 0 && operation_refs == 0 && callback_refs == 0);
}

int main(void)
{
    static IAudioClientVtbl client_vtable = {client_query, client_addref, client_release};
    static IActivateAudioInterfaceAsyncOperationVtbl operation_vtable = {
        operation_query, operation_addref, operation_release, operation_result
    };
    IAudioClient* out = NULL;
    client.lpVtbl = &client_vtable;
    operation.lpVtbl = &operation_vtable;
    assert(wasapi_activate_default_client(NULL, 0) == E_POINTER);
    launch_result = E_FAIL;
    check_failure(E_FAIL);
    launch_result = S_OK; get_result = E_ACCESSDENIED;
    check_failure(E_ACCESSDENIED);
    get_result = S_OK; activate_result = E_NOTFOUND;
    check_failure(E_NOTFOUND);
    activate_result = S_OK; query_result = E_NOINTERFACE;
    check_failure(E_NOINTERFACE);
    query_result = S_OK;
    assert(wasapi_activate_default_client(&out, 0) == S_OK);
    assert(out == &client && client_refs == 1);
    out->lpVtbl->Release(out);
    assert(client_refs == 0 && operation_refs == 0 && callback_refs == 0);
    defer_callback = 1;
    assert(wasapi_activate_default_client(&out, 0) == HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    assert(out == NULL && callback_refs == 1);
    /* A callback after the caller times out must safely release its late client. */
    complete();
    assert(client_refs == 0 && operation_refs == 0 && callback_refs == 0);
    puts("WASAPI default routing activation: all checks passed.");
    return 0;
}
