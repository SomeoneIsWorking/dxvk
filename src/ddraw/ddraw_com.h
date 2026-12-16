#pragma once

#include <atomic>

#include "ddraw_include.h"

namespace dxvk {

  /**
   * \brief A COM object behind one or more interfaces
   *
   * Starts with one reference, which the creator owns. AddRef and Release
   * here serve every base interface; QueryInterface is the subclass's.
   */
  template<typename... Base>
  class DDrawComObject : public Base... {

  public:

    virtual ~DDrawComObject() { }

    ULONG STDMETHODCALLTYPE AddRef() {
      return ++m_refCount;
    }

    ULONG STDMETHODCALLTYPE Release() {
      ULONG refCount = --m_refCount;
      if (!refCount)
        delete this;
      return refCount;
    }

  private:

    std::atomic<ULONG> m_refCount = { 1u };

  };

}
