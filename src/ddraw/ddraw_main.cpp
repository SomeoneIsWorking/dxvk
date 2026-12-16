/*
 * ddraw.dll exports. Behaviour as observed in Wine's dlls/ddraw/main.c.
 */

#include <initguid.h>
#include "ddraw_clipper.h"
#include "ddraw_interface.h"
#include "ddraw_surface.h"
#include "../util/log/log.h"

namespace dxvk {
Logger Logger::s_instance("ddraw.log");

namespace {

constexpr char kDriverDescription[] = "Primary Display Driver";
constexpr char kDriverName[] = "display";

// CoCreateInstance's way in: CLSID_DirectDraw, CLSID_DirectDraw7 and CLSID_DirectDrawClipper.
class DDrawClassFactory final : public DDrawComObject<IClassFactory> {
public:
  explicit DDrawClassFactory(REFCLSID clsid) : clsid_(clsid) {}

  HRESULT STDMETHODCALLTYPE
  QueryInterface(REFIID riid, void **ppvObject) override {
    if (!ppvObject)
      return E_POINTER;
    *ppvObject = nullptr;
    if (riid != __uuidof(IUnknown) && riid != __uuidof(IClassFactory))
      return E_NOINTERFACE;
    AddRef();
    *ppvObject = static_cast<IClassFactory *>(this);
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE
  CreateInstance(IUnknown *pUnkOuter, REFIID riid, void **ppvObject) override {
    if (!ppvObject)
      return E_POINTER;
    *ppvObject = nullptr;
    if (pUnkOuter)
      return CLASS_E_NOAGGREGATION;
    if (clsid_ == CLSID_DirectDrawClipper) {
      Com<IDirectDrawClipper> clipper;
      HRESULT hr = DDrawCreateClipper(0, &clipper, false);
      return FAILED(hr) ? hr : clipper->QueryInterface(riid, ppvObject);
    }
    return DDrawCreate(riid, ppvObject, false);
  }

  HRESULT STDMETHODCALLTYPE
  LockServer(WINBOOL fLock) override {
    return S_OK;
  }

private:
  CLSID clsid_;
};

} // namespace
} // namespace dxvk

using namespace dxvk;

extern "C" {

HRESULT WINAPI
DirectDrawCreate(GUID *lpGUID, LPDIRECTDRAW *lplpDD, IUnknown *pUnkOuter) {
  if (pUnkOuter)
    return CLASS_E_NOAGGREGATION;
  return DDrawCreate(__uuidof(IDirectDraw), reinterpret_cast<void **>(lplpDD));
}

HRESULT WINAPI
DirectDrawCreateEx(GUID *lpGUID, LPVOID *lplpDD, REFIID iid, IUnknown *pUnkOuter) {
  if (pUnkOuter)
    return CLASS_E_NOAGGREGATION;
  if (iid != __uuidof(IDirectDraw7))
    return DDERR_INVALIDPARAMS;
  return DDrawCreate(iid, lplpDD);
}

HRESULT WINAPI
DirectDrawCreateClipper(DWORD dwFlags, LPDIRECTDRAWCLIPPER *lplpDDClipper, IUnknown *pUnkOuter) {
  if (pUnkOuter)
    return CLASS_E_NOAGGREGATION;
  return DDrawCreateClipper(dwFlags, lplpDDClipper, true);
}

HRESULT WINAPI
DirectDrawEnumerateExA(LPDDENUMCALLBACKEXA lpCallback, LPVOID lpContext, DWORD dwFlags) {
  if (!lpCallback)
    return DDERR_INVALIDPARAMS;
  // one device, the primary display, named the way Windows names it
  lpCallback(nullptr, const_cast<LPSTR>(kDriverDescription), const_cast<LPSTR>(kDriverName), lpContext, nullptr);
  return DD_OK;
}

HRESULT WINAPI
DirectDrawEnumerateA(LPDDENUMCALLBACKA lpCallback, LPVOID lpContext) {
  if (!lpCallback)
    return DDERR_INVALIDPARAMS;
  lpCallback(nullptr, const_cast<LPSTR>(kDriverDescription), const_cast<LPSTR>(kDriverName), lpContext);
  return DD_OK;
}

// Windows has no wide-character enumeration either.
HRESULT WINAPI
DirectDrawEnumerateExW(LPDDENUMCALLBACKEXW lpCallback, LPVOID lpContext, DWORD dwFlags) {
  return DDERR_UNSUPPORTED;
}

HRESULT WINAPI
DirectDrawEnumerateW(LPDDENUMCALLBACKW lpCallback, LPVOID lpContext) {
  return DDERR_UNSUPPORTED;
}

HRESULT WINAPI
GetSurfaceFromDC(HDC hdc, IDirectDrawSurface4 **ppSurface, HDC *phdcDevice) {
  return DDrawSurfaceFromDC(hdc, ppSurface);
}

HRESULT WINAPI
DllCanUnloadNow() {
  return S_FALSE;
}

HRESULT WINAPI
DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv) {
  if (!ppv)
    return E_POINTER;
  *ppv = nullptr;
  if (rclsid != CLSID_DirectDraw && rclsid != CLSID_DirectDraw7 && rclsid != CLSID_DirectDrawClipper)
    return CLASS_E_CLASSNOTAVAILABLE;
  Com<DDrawClassFactory> factory = new DDrawClassFactory(rclsid);
  factory->Release();
  return factory->QueryInterface(riid, ppv);
}

HRESULT WINAPI
DllRegisterServer() {
  return S_OK;
}

HRESULT WINAPI
DllUnregisterServer() {
  return S_OK;
}
}
