#pragma once

#include "ddraw_com.h"
#include "ddraw_include.h"

namespace dxvk {

/*
 * A clipper: either a window, whose visible region clips, or a list of rectangles, both in screen
 * coordinates. A Blt to a primary surface goes only where its clipper lets it.
 */
class DDrawClipper final : public DDrawComObject<IDirectDrawClipper> {
public:
  explicit DDrawClipper(bool initialized);
  ~DDrawClipper();

  HWND
  window() const {
    return window_;
  }

  // The clip region in screen coordinates, owned by the caller; null without a window or list.
  HRGN region() const;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override;
  HRESULT STDMETHODCALLTYPE GetClipList(LPRECT lpRect, LPRGNDATA lpClipList, LPDWORD lpdwSize) override;
  HRESULT STDMETHODCALLTYPE GetHWnd(HWND *lphWnd) override;
  HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW lpDD, DWORD dwFlags) override;
  HRESULT STDMETHODCALLTYPE IsClipListChanged(WINBOOL *lpbChanged) override;
  HRESULT STDMETHODCALLTYPE SetClipList(LPRGNDATA lpClipList, DWORD dwFlags) override;
  HRESULT STDMETHODCALLTYPE SetHWnd(DWORD dwFlags, HWND hWnd) override;

private:
  HWND window_ = nullptr;
  HRGN list_ = nullptr;
  bool initialized_;
};

// Makes a clipper; `initialized` is false for one made through the class factory.
HRESULT DDrawCreateClipper(DWORD flags, IDirectDrawClipper **ppClipper, bool initialized);

} // namespace dxvk
