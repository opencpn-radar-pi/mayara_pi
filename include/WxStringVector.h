/******************************************************************************
 * mayara_pi - a vector of wxString that is compiled into the plugin.
 *
 * Since wx 3.4, wxArrayString derives from std::vector<wxString>, and MSVC
 * then imports that whole specialization from wxbase34u.dll. The official
 * wx 3.4.0 binaries were built with an older MSVC standard library: the DLL
 * lacks members, such as _Unchecked_begin, that the current library calls
 * from templates like push_back, so a std::vector<wxString> of our own fails
 * to link on 64-bit Windows. A vector with its own allocator type is a
 * different specialization, which the compiler instantiates here instead.
 *
 * Use WxStringVector, not std::vector<wxString>, everywhere in the plugin.
 *****************************************************************************/
#ifndef MAYARA_WX_STRING_VECTOR_H_
#define MAYARA_WX_STRING_VECTOR_H_

#include <wx/string.h>

#include <memory>
#include <vector>

namespace mayara {

template <typename T>
struct LocalAllocator : std::allocator<T> {
  // Without this, the rebind inherited from std::allocator (before C++20)
  // would turn the allocator back into a plain std::allocator.
  template <typename U>
  struct rebind {
    using other = LocalAllocator<U>;
  };
  LocalAllocator() noexcept = default;
  template <typename U>
  LocalAllocator(const LocalAllocator<U>&) noexcept {}
};

}  // namespace mayara

using WxStringVector =
    std::vector<wxString, mayara::LocalAllocator<wxString>>;

#endif  // MAYARA_WX_STRING_VECTOR_H_
